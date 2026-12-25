#!/usr/bin/env python3
"""Run whole test programs as one queue, the longest cases first, N at once.

    build-scripts/run-test-parts.py out/build/linux-full/tests/cata_test-mcp \\
        out/build/linux-full/tests/cata_test-mcp-messages

Each program loads the game data once. Then every case runs in a process of its own, forked from that
one, so it sees nothing that another case left behind, and a crash or a hang costs one case. The files
that need a compute device run together in processes of their own with software GPU compute, as a
device cannot be forked. All others run with CPU compute.

With --shared the cases of a program share processes, as when it runs alone. That shows which cases
need or disturb what others leave behind. The cases of one source file stay together and in order. Each
process takes the longest files that are left, up to a share of the time that is left, and only a file
longer than a fair share is cut.

At the end the script prints all failures and checks that every case ran. With --cases it runs and
checks only the cases that a file names. The durations of the last runs give the order. Each job but
the first holds a job of the GNU make job pool that MAKEFLAGS names, if any (--jobserver-auth=fifo:PATH),
so tests and compilers share the CPU.
"""

import argparse
import collections
import dataclasses
import json
import os
import pathlib
import re
import select
import shlex
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import time

# Files whose cases compare GPU compute with the CPU, or return early without a device.
GPU_FILES = {"vision_test", "shadowcasting_test", "zlevel_visibility_cache_test",
             "visibility_prefetch_test", "engine_client_world_test", "desktop_map_vision_test"}
TICKS = os.sysconf("SC_CLK_TCK")
IDLE_SHARE = 0.05  # of one CPU. A process that uses less than this for the time limit hangs, too.
CEILING = 6  # times the time limit, by the clock, for a process that uses more but never ends
START_SECONDS = 8.0  # loading the game data, for each process
SHORTEST_SECONDS = 120.0  # a shorter process would spend much of its time on that
UNKNOWN_SECONDS = 0.3
DURATION = re.compile(r"^(\d+\.\d+) s: (.*)$")
COUNT = re.compile(r"^(?:All tests passed \(.* in|test cases: +)(?: )?(\d+)(?: test cases?\)| \|)")
RULE = "-" * 79
STARTED = "started: "  # printed by tests/test_main.cpp before each case
ENDED = "ended: "  # and after it


@dataclasses.dataclass
class Unit:
    """Cases that stay in one process."""
    program: str
    compute: str
    cases: list
    seconds: float


@dataclasses.dataclass
class Run:
    """One process: the cases of one program and compute kind that it runs."""
    program: str
    compute: str
    cases: list
    expected: float = 0.0
    file: str = ""  # the source file of a case that runs alone, forked from a WarmProgram
    log: pathlib.Path = None
    pid: int = 0  # also the number of its process group
    began: float = 0.0
    seconds: float = 0.0
    cpu: float = 0.0
    status: int = 0
    hung: str = ""  # why the time limit ended the process
    killed: float = 0.0  # when it did


class JobPool:
    """The shared job tokens. One job needs none, as the first job of a build."""

    def __init__(self):
        found = re.findall(r"--jobserver-auth=fifo:(\S+)", os.environ.get("MAKEFLAGS", ""))
        self.fifo = None
        self.held = []
        self.free_job = True
        if found and os.path.exists(found[-1]) and stat.S_ISFIFO(os.stat(found[-1]).st_mode):
            self.fifo = os.open(found[-1], os.O_RDWR | os.O_NONBLOCK)

    def take(self):
        """True if a job may start. Does not wait."""
        if self.fifo is None:
            return True
        if self.free_job:
            self.free_job = False
            return True
        try:
            self.held.append(os.read(self.fifo, 1))
            return True
        except BlockingIOError:
            return False

    def give(self):
        """Ends one job. The tokens go back first, so the last job left is the one without."""
        if self.held:
            os.write(self.fifo, self.held.pop())
        else:
            self.free_job = True


def list_with(program, *options):
    """The text of a listing. Catch exits with the number of cases, so only a signal is an error."""
    done = subprocess.run([program, *options, "~[.]"], stdout=subprocess.PIPE, text=True, check=False)
    if done.returncode < 0:
        sys.exit(f"{program}: ended by signal {-done.returncode} while it listed its cases")
    return done.stdout


def list_cases(program):
    """The visible cases of a program as (file, name), in the order of the program."""
    text = list_with(program, "--list-tests", "--filenames-as-tags")
    cases, name = [], ""
    for line in text.splitlines()[1:]:
        if line.startswith("      "):
            if line.lstrip().startswith("[") and name:
                tag = re.search(r"\[#([^\]]+)\]", line)
                cases.append((tag[1] if tag else "", name))
                name = ""
            elif name:
                name += " " + line.strip()  # Catch wraps long names
        elif line.startswith("  "):
            name = line.strip()
    names = [n for n in list_with(program, "--list-test-names-only").splitlines() if n.strip()]
    if not names:
        sys.exit(f"{program}: no cases listed")
    if len(names) != len(cases):
        sys.exit(f"{program}: {len(names)} names but {len(cases)} cases with a file tag")
    # The second list has the exact names; both have the same order.
    # It quotes a name that starts with a number sign.
    names = [n[1:-1] if n.startswith('"#') else n for n in names]
    twice = [n for n, count in collections.Counter(names).items() if count > 1]
    if twice:
        sys.exit(f"{program}: two cases are named {twice[0]}")
    return [(file, exact) for (file, _), exact in zip(cases, names)]


def select_cases(listed, path):
    """The listed cases that the file names, one exact name on each line."""
    names = [line.strip() for line in path.read_text().splitlines() if line.strip()]
    if not names:
        sys.exit(f"{path}: names no case")
    known = {name for cases in listed.values() for _, name in cases}
    unknown = [name for name in dict.fromkeys(names) if name not in known]
    if unknown:
        sys.exit("\n".join(f"{path}: no case is named {name}" for name in unknown))
    wanted = set(names)
    return {program: [case for case in cases if case[1] in wanted]
            for program, cases in listed.items()}


def pattern(name):
    """The name for a file of names: Catch ends a pattern at a comma or quote, even between quotes."""
    return '"' + re.sub(r'([\\,"])', r"\\\1", name) + '"'


def make_units(program, cases, known, limit):
    """One unit for each file; a file over the limit is cut between two cases."""
    files = collections.OrderedDict()
    for file, name in cases:
        files.setdefault(file, []).append(name)
    units = []
    for file, names in files.items():
        compute = "gpu_software" if file in GPU_FILES else "cpu"
        part, seconds = [], 0.0
        for name in names:
            cost = known.get(name, UNKNOWN_SECONDS)
            if part and seconds + cost > limit:
                units.append(Unit(program, compute, part, seconds))
                part, seconds = [], 0.0
            part.append(name)
            seconds += cost
        units.append(Unit(program, compute, part, seconds))
    return units


def split(units, parts):
    """Processes for a queue, the longest first. Each takes a share of the time that is left, so the
    first are long and the last short, and however many jobs are free, they end close together."""
    left = sum(unit.seconds for unit in units)
    waiting = sorted(units, key=lambda u: -u.seconds)
    # Catch runs the cases in the order of the program, whatever the order of the names file.
    order = {(u.program, name): i for i, u in enumerate(units) for name in u.cases}
    queue = []
    while waiting:
        want = max(SHORTEST_SECONDS, left / (2 * parts))
        key, cases, seconds, kept = None, [], 0.0, []
        for unit in waiting:
            own = (unit.program, unit.compute)
            if key in (None, own) and (not cases or seconds + unit.seconds <= want):
                key = own
                cases.extend(unit.cases)
                seconds += unit.seconds
            else:
                kept.append(unit)
        waiting, left = kept, left - seconds
        program, compute = key
        queue.append(Run(program, compute, sorted(cases, key=lambda n: order[program, n]),
                         expected=START_SECONDS + seconds))
    return queue


def make_queue(listed, known, args):
    """The processes for these cases, the longest first. A case that is new can be long."""
    units, queue = [], []
    total = sum(known.get(n, UNKNOWN_SECONDS) for cases in listed.values() for _, n in cases)
    limit = min(total / args.parts / 4, SHORTEST_SECONDS / 2)
    for program, cases in listed.items():
        alone = [(file, name) for file, name in cases if not args.shared and file not in GPU_FILES]
        units += make_units(program, [case for case in cases if case not in set(alone)], known, limit)
        queue += [Run(program, "cpu", [name], known.get(name, UNKNOWN_SECONDS), file)
                  for file, name in alone]
    queue += split(units, args.parts)
    return sorted(queue, key=lambda run: (bool(run.file) and run.cases[0] in known, -run.expected))


def start(run, args, folder, label):
    """Starts a process for these cases, or for no cases one that forks a process for each request."""
    run.log = folder / f"{label}.log"
    command = [run.program, f"--user-dir={folder / label}/", "--rng-seed", str(args.seed),
               "--gpu-backend=software", "-w", "NoTests", "--durations", "yes"]
    if run.cases:
        names = folder / f"{label}.names"
        names.write_text("".join(f"{pattern(name)}\n" for name in run.cases))
        command += ["-f", str(names)]
    else:
        command.append("--fork-cases")
    env = {k: v for k, v in os.environ.items()
           if k not in ("DISPLAY", "WAYLAND_DISPLAY", "SDL_VIDEODRIVER", "EXP_SERVER")}
    if args.server:
        command = [args.server, "--calculate-for", *command]
        # A case that starts the test program again starts its own server with it.
        env["EXP_SERVER"] = args.server
    env["SDL_VIDEO_DRIVER"] = "offscreen"
    env["SDL_AUDIODRIVER"] = "dummy"
    env["CATA_TEST_COMPUTE_ACCELERATION"] = run.compute
    env["CATA_TEST_SHOW_STARTS"] = "1"
    for name, sub in (("HOME", ""), ("XDG_CONFIG_HOME", "config"), ("XDG_DATA_HOME", "data"),
                      ("XDG_CACHE_HOME", "cache"), ("XDG_STATE_HOME", "state")):
        path = folder / "home" / sub
        path.mkdir(parents=True, exist_ok=True)
        env[name] = str(path)
    pipes = (subprocess.DEVNULL, None) if run.cases else (subprocess.PIPE, subprocess.PIPE)
    run.began = time.monotonic()
    with open(run.log, "wb") as out:
        process = subprocess.Popen(command, bufsize=0, stdin=pipes[0], stdout=pipes[1] or out, stderr=out, env=env,
                                   start_new_session=True)
    run.pid = process.pid
    return process


def wait(run, options=0):
    """Whether the process has ended. Then the run has its status and times, with all processes below it."""
    done, status, usage = os.wait4(run.pid, options)
    if done:
        run.status = os.waitstatus_to_exitcode(status)
        run.seconds = time.monotonic() - run.began
        run.cpu = usage.ru_utime + usage.ru_stime
    return bool(done)


def signal_group(run, sign):
    try:
        os.killpg(run.pid, sign)
    except ProcessLookupError:
        pass


def kill_session(run):
    """Ends all processes below this one, also a case that it forked and did not name yet."""
    signal_group(run, signal.SIGKILL)
    for entry in pathlib.Path("/proc").glob("[0-9]*"):
        try:
            if os.getsid(int(entry.name)) == run.pid:
                os.kill(int(entry.name), signal.SIGKILL)
        except (ProcessLookupError, PermissionError):
            pass


class WarmProgram:
    """A test program that has loaded the game data and forks a process for each case."""

    def __init__(self, program, args, folder):
        self.run = Run(program, "cpu", [])
        self.process = start(self.run, args, folder, f"warm-{pathlib.Path(program).name}")
        self.output = self.process.stdout.fileno()
        os.set_blocking(self.output, False)
        self.text = b""
        self.is_ready = self.has_ended = False
        self.phase, self.since = "loads the game data", self.run.began  # until it is ready
        self.cases = {}  # number: a run that did not end yet

    def jobs(self):
        return len(self.cases) if self.is_ready or self.has_ended else 1

    def fork(self, number, run, folder):
        run.log = folder / f"{number:04}-{run.file}.log"
        run.began = time.monotonic()
        self.cases[number] = run
        try:
            self.process.stdin.write(f"{number}\t{run.log}\t{pattern(run.cases[0])}\n".encode())
        except BrokenPipeError:
            pass  # The program is dying. The end of its output fails its cases.

    def read(self):
        """The runs that have ended since the last call."""
        try:
            data = os.read(self.output, 65536)
        except BlockingIOError:
            return []
        if not data:
            return self.end()
        *lines, self.text = (self.text + data).split(b"\n")
        ended = []
        for line in lines:
            match line.decode(errors="replace").split():
                case ["fork:", "loaded"]:
                    self.phase, self.since = "clears the state before the first case", time.monotonic()
                case ["fork:", "ready"]:
                    self.is_ready = True
                case ["fork:", "started", number, pid]:
                    self.cases[int(number)].pid = int(pid)
                case ["fork:", "ended", number, status, cpu]:
                    run = self.cases.pop(int(number))
                    run.status = os.waitstatus_to_exitcode(int(status))
                    run.seconds = time.monotonic() - run.began
                    run.cpu = float(cpu)
                    ended.append(run)
        return ended

    def end(self):
        """The runs that did not end before the program. They fail."""
        self.has_ended = True
        kill_session(self.run)
        ended, self.cases = list(self.cases.values()), {}
        for run in ended:
            run.status = run.status or 1
        return ended

    def check(self, limit):
        """The runs that fail because the program itself did nothing for the time limit."""
        steps = [(self.since, self.phase)] if not self.is_ready else []
        for run in self.cases.values():
            if not run.pid:
                steps.append((run.began, f"forks a process for: {run.cases[0]}"))
            elif run.hung:
                steps.append((run.killed, f"waits for the end of: {run.cases[0]}"))
        since, phase = min(steps, default=(time.monotonic(), ""))
        if time.monotonic() - since < limit:
            return []
        self.fail(phase, limit)
        return self.end()

    def fail(self, phase, limit):
        self.run.hung = (f"The program that forks the cases hangs while it {phase}. "
                         f"Nothing happened for {limit:.0f} s\n{backtrace(self.run)}")

    def stop(self, limit):
        """Ends the program, which ends its cases first."""
        self.process.stdin.close()
        asked = time.monotonic()
        while not wait(self.run, os.WNOHANG):
            if time.monotonic() - asked > limit:
                self.fail("ends", limit)
                kill_session(self.run)
                wait(self.run)
                break
            time.sleep(0.05)
        self.process.returncode = self.run.status
        self.process.stdout.close()


def backtrace(run):
    """What the newest process of the test program in this group does, or why that is not known."""
    if not shutil.which("gdb"):
        return "gdb is not installed: no backtrace"
    for entry in sorted(pathlib.Path("/proc").glob("[0-9]*"), key=lambda path: -int(path.name)):
        try:
            pid = int(entry.name)
            if os.getpgid(pid) != run.pid or not os.path.samefile(entry / "exe", run.program):
                continue
        except OSError:
            continue
        command = ["gdb", "-batch", "-nx", "-p", str(pid), "-ex", "thread apply all backtrace 40"]
        try:
            text = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  stdin=subprocess.DEVNULL, timeout=120, check=False).stdout
        except subprocess.TimeoutExpired:
            return "gdb gave no backtrace in 120 s"
        trace = run.log.with_suffix(".backtrace")
        trace.write_bytes(text)
        # gdb prints the main thread last.
        frames = text.decode(errors="replace").rsplit("\nThread ", 1)[-1].splitlines()
        frames = [line[:160] for line in frames if line.startswith("#")][:20]
        return "\n".join(frames + [f"All threads: {trace}"])
    return "the test program is gone: no backtrace"


def last_started(run):
    """The name of the case that this process runs or ran last, or nothing before the first."""
    started = [line.removeprefix(STARTED) for line in run.log.read_text(errors="replace").splitlines()
               if line.startswith(STARTED)] if run.log.exists() else []
    return started[-1] if started else ""


def cpu_of_groups():
    """The CPU seconds of the processes in each process group, with the children that they waited for."""
    used = collections.Counter()
    for entry in pathlib.Path("/proc").glob("[0-9]*"):
        try:
            # The name of the program is in brackets and can have spaces.
            fields = (entry / "stat").read_text(errors="replace").rpartition(")")[2].split()
        except OSError:
            continue  # It has ended.
        used[int(fields[2])] += sum(map(int, fields[11:15])) / TICKS
    return used


@dataclasses.dataclass
class Progress:
    """What a process group has done since its last case or section ended."""
    size: int = 0  # of its log
    count: int = 0  # cases and sections that ended
    cpu: float = 0.0  # seconds used at the last look
    spent: float = 0.0  # CPU seconds since the last end
    rested: float = 0.0  # those since it was last known to work
    worked: float = 0.0  # when that was
    ended: float = 0.0  # when the last case or section did


class Watch:
    """Notices that no case or section of a process ends any more.

    The limit is for the CPU time of the case and of all programs that work for it, such as its
    exp-server. So a busy computer or a CPU quota cannot make a slow case look like one that hangs. A
    process that waits for ever uses no CPU. It ends when it has rested for the limit by the clock. One
    that asks again and again uses a little, so the clock ends it, too, but much later.
    """

    def __init__(self, limit):
        self.limit = limit
        self.seen = {}  # log: Progress
        self.used, self.looked = {}, 0.0

    def look(self):
        """Reads the CPU times again if they are old."""
        if time.monotonic() - self.looked > min(5, self.limit / 8):
            self.used, self.looked = cpu_of_groups(), time.monotonic()

    def check(self, run):
        """Text about the case that hangs, else nothing."""
        self.look()
        now = self.looked
        it = self.seen.setdefault(run.log, Progress(worked=run.began, ended=run.began))
        # The time of a process whose parent does not wait for it is lost at its end.
        used, it.cpu = max(0.0, self.used.get(run.pid, 0.0) - it.cpu), self.used.get(run.pid, 0.0)
        it.spent += used
        it.rested += used
        if it.rested >= self.limit * IDLE_SHARE:
            it.rested, it.worked = 0.0, now
        if run.log.exists() and run.log.stat().st_size != it.size:
            lines = run.log.read_text(errors="replace").splitlines()
            it.size, before = run.log.stat().st_size, it.count
            it.count = sum(1 for line in lines if DURATION.match(line))
            if it.count != before:
                it.spent, it.rested, it.worked, it.ended = 0.0, 0.0, now, now
        if it.spent >= self.limit:
            what = f"in {it.spent:.0f} s of CPU time"
        elif now - it.worked >= self.limit:
            what = f"for {now - it.worked:.0f} s, with only {it.rested:.1f} s of CPU time"
        elif now - it.ended >= self.limit * CEILING:
            what = f"for {now - it.ended:.0f} s by the clock, in {it.spent:.0f} s of CPU time"
        else:
            return ""
        name = last_started(run)
        where = f"in: {name}" if name else "before the first case"
        return (f"No case or section ended {what}. The process hangs {where}\n"
                + backtrace(run))

    def long_cases(self, runs):
        """The cases that have run for longer than the limit by the clock, with their seconds."""
        # A process with many cases does not tell when one began, but the last one ended just before.
        since = [(run.began if run.file or run.log not in self.seen else self.seen[run.log].ended, run)
                 for run in runs]
        return [f"{last_started(run) or 'the game data'} ({time.monotonic() - began:.0f} s)"
                for began, run in since if time.monotonic() - began >= self.limit]


def run_queue(queue, args, folder):
    """Runs the queue, at most args.parts at once and as far as jobs allow. Returns the warm programs."""
    pool, watch = JobPool(), Watch(args.time_limit)
    waiting = list(enumerate(queue, 1))
    active = {}  # process id: (number, run, process) of the runs that are not forked
    warm = {}
    began = told = time.monotonic()
    done = 0

    def jobs():
        return len(active) + sum(it.jobs() for it in warm.values())

    def start_one():
        """Starts the first run that can start, or a program that it needs. False if there is none."""
        for i, (number, run) in enumerate(waiting):
            program = warm.get(run.program) if run.file else None
            if program and not program.is_ready:
                continue
            if not pool.take():
                return False
            if program:
                program.fork(number, run, folder)
            elif run.file:
                warm[run.program] = WarmProgram(run.program, args, folder)
                return True
            else:
                name = pathlib.Path(run.program).name
                process = start(run, args, folder, f"part{number}-{name}-{run.compute}")
                active[run.pid] = (number, run, process)
            del waiting[i]
            return True
        return False

    # The end of a process writes to this pipe, so one poll waits for processes and for jobs.
    ended, wakeup = os.pipe()
    os.set_blocking(ended, False)
    os.set_blocking(wakeup, False)
    signal.signal(signal.SIGCHLD, lambda *_: None)
    signal.set_wakeup_fd(wakeup)
    # An interrupted script returns its jobs too.
    for sign in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(sign, lambda *_: sys.exit("terminated"))
    try:
        while waiting or active or any(it.cases for it in warm.values()):
            while waiting and jobs() < args.parts and start_one():
                pass
            sources = [ended, *(it.output for it in warm.values() if not it.has_ended)]
            # A free token wakes the script only when it can use one.
            if waiting and jobs() < args.parts and pool.fifo is not None:
                sources.append(pool.fifo)
            select.select(sources, [], [], min(10, args.time_limit / 4))
            try:
                os.read(ended, 4096)
            except BlockingIOError:
                pass

            finished = []
            for pid, (number, run, process) in list(active.items()):
                if wait(run, os.WNOHANG):
                    process.returncode = run.status
                    del active[pid]
                    finished.append(run)
                    print(f"part {number}: {len(run.cases)} cases, {run.compute}, {run.seconds:.0f} s, "
                          f"{run.cpu:.0f} s CPU, exit {run.status}", flush=True)
            for program, it in warm.items():
                if it.has_ended:
                    continue
                was_loading = not it.is_ready
                finished += it.read() or it.check(args.time_limit)
                if was_loading and (it.is_ready or it.has_ended):
                    pool.give()
                if it.has_ended:
                    waiting = [(number, run) for number, run in waiting if not run.file or run.program != program]
            for run in finished:
                pool.give()
                done += 1
                if run.file and run.status == 0:
                    shutil.rmtree(run.log.with_suffix(""), ignore_errors=True)
                elif run.file:
                    print(f"FAILED (exit {run.status}, {run.seconds:.0f} s, {run.cpu:.0f} s CPU): {run.cases[0]}",
                          flush=True)
            forked = [run for it in warm.values() for run in it.cases.values() if run.pid]
            running = [run for _, run, _ in active.values()] + forked
            for run in running:
                if not run.hung:
                    run.hung = watch.check(run)
                    run.killed = time.monotonic()
                if run.hung:
                    signal_group(run, signal.SIGKILL)
            if time.monotonic() - told > min(60, args.time_limit / 2):
                told = time.monotonic()
                slow = "; ".join(watch.long_cases(running))
                print(f"{done} of {len(queue)} processes ended after {told - began:.0f} s"
                      + (f". Still running: {slow}" if slow else ""), flush=True)
    finally:
        signal.set_wakeup_fd(-1)
        is_done = not waiting and not active and not any(it.cases for it in warm.values())
        for it in warm.values():
            it.stop(args.time_limit if is_done else 5)
        for _, run, _ in active.values():
            signal_group(run, signal.SIGTERM)
        for _, run, _ in active.values():
            for _ in range(50):
                if wait(run, os.WNOHANG):
                    break
                time.sleep(0.1)
            else:
                signal_group(run, signal.SIGKILL)
                wait(run)
        while pool.held:
            pool.give()
    return [it.run for it in warm.values()]


def read_log(run):
    """(durations of the finished cases, number of cases Catch counted, text of the failures)"""
    lines = run.log.read_text(errors="replace").splitlines()
    names = set(run.cases)
    counted, failed = 0, set()
    durations, failures, blocks, title, block = {}, [], [], [], []
    for line in lines:
        found = DURATION.match(line)
        if found and found[2].strip() in names:
            name = found[2].strip()
            durations[name] = durations.get(name, 0.0) + float(found[1])
        if line == RULE or line.startswith("====="):
            # Catch prints the names of the case and its sections between two rules, then the failure.
            blocks.append((title, block))
            title, block = block, []
        elif not found and not line.startswith((STARTED, ENDED)):
            block.append(line)
        if COUNT.match(line):
            counted = int(COUNT.match(line)[1])
        if line.startswith(("Terminated:", "Treating result as failure")):
            failures.append(line)
        if line.startswith("Failed test case:"):
            failed.update(name for name in names if line.startswith(f"Failed test case: {name} ("))
    blocks.append((title, block))
    # A case tagged [!shouldfail] or [!mayfail] prints a failure too, but does not fail.
    passed = durations.keys() - failed
    short = {re.sub(r"\s+", "", name): name for name in names}
    for title, block in blocks:
        if not any("FAILED:" in entry for entry in block):
            continue
        text = re.sub(r"\s+", "", "".join(title))  # Catch wraps long names
        name = short.get(max((n for n in short if text.startswith(n)), key=len, default=""))
        if name not in passed:
            failures.append("\n".join(title + block))
            failed.discard(name)
    failures += [f"Failed test case: {name}" for name in sorted(failed)]
    return durations, counted, failures


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("program", nargs="+", help="test programs")
    parser.add_argument("-n", "--parts", type=int, default=4, help="processes at once")
    parser.add_argument("--shared", action="store_true",
                        help="let the cases of a program share processes instead of one for each")
    parser.add_argument("--cases", type=pathlib.Path,
                        help="run only the cases that this file names, one exact name on each line, "
                             "as --list-test-names-only prints them")
    parser.add_argument("--server", default=os.environ.get("EXP_SERVER"),
                        help="exp-server that calculates for the tests (default: EXP_SERVER)")
    parser.add_argument("--seed", type=int, default=424242)
    parser.add_argument("--time-limit", type=float, default=600,
                        help="CPU seconds without the end of a case or section after which a process is "
                             "killed, and seconds by the clock for one that uses almost no CPU")
    parser.add_argument("--out", type=pathlib.Path,
                        help="new folder for logs and worlds, kept afterwards")
    parser.add_argument("--durations", type=pathlib.Path,
                        default=pathlib.Path(os.environ.get("XDG_CACHE_HOME") or
                                             pathlib.Path.home() / ".cache")
                        / "cata-test-durations.json",
                        help="file with the seconds of each case, updated by each run")
    parser.add_argument("--dry-run", action="store_true", help="print the queue only")
    args = parser.parse_args()
    if args.server:
        args.server = os.path.abspath(args.server)

    try:
        known = json.loads(args.durations.read_text())
    except (OSError, ValueError):
        known = {}
    listed = {os.path.abspath(p): list_cases(os.path.abspath(p)) for p in args.program}
    if args.cases:
        listed = select_cases(listed, args.cases)
    queue = make_queue(listed, known, args)
    alone = [run for run in queue if run.file]
    print(f"{len(alone)} cases in a process each and {len(queue) - len(alone)} processes for others, "
          f"about {sum(run.expected for run in queue):.0f} s in all, {args.parts} at once", flush=True)
    if args.dry_run:
        for run in queue:
            what = run.cases[0] if run.file else f"{len(run.cases)} cases, {run.compute}"
            print(f"{run.expected:.1f} s: {what}")
        return 0

    if args.out:
        args.out.mkdir(parents=True)
        folder = args.out.resolve()
    else:
        folder = pathlib.Path(tempfile.mkdtemp(prefix="cata-test-parts."))
    began = time.monotonic()
    warm = run_queue(queue, args, folder)
    wall = time.monotonic() - began

    bad, seen = [], collections.Counter()
    for run in [*warm, *queue]:
        if run.log is None or not run.log.exists():
            continue  # It never ran, as the program that forks it has ended.
        durations, counted, failures = read_log(run)
        known.update({name: round(seconds, 3) for name, seconds in durations.items()})
        seen.update((run.program, name) for name in durations)
        missing = [name for name in run.cases if name not in durations]
        if run.hung:
            failures.insert(0, run.hung)
        if missing:
            failures.append(f"{len(missing)} cases did not finish, the first is: {missing[0]}")
        elif counted != len(run.cases):
            failures.append(f"Catch ran {counted} cases instead of {len(run.cases)}")
        if run.status or failures:
            again = shlex.join([os.path.relpath(run.program), "--rng-seed", str(args.seed)])
            bad.append("\n".join([f"=== {run.log} (exit {run.status})", *failures,
                                  f'Run one case again: {again} "NAME"']))
    wanted = collections.Counter((p, name) for p, cases in listed.items() for _, name in cases)
    for program, name in ((wanted - seen) + (seen - wanted)):
        bad.append(f"{pathlib.Path(program).name}: ran {seen[program, name]} times: {name}")
    args.durations.parent.mkdir(parents=True, exist_ok=True)
    fresh = args.durations.with_suffix(f".{os.getpid()}")
    fresh.write_text(json.dumps(known, indent=0, sort_keys=True))
    fresh.replace(args.durations)

    # The time of a program includes that of the processes it forked.
    cpu = sum(run.cpu for run in [*warm, *queue] if not run.file)
    print(f"\n{len(seen)} of {len(wanted)} cases in {wall:.0f} s, {cpu:.0f} s CPU")
    if bad:
        print("\n" + "\n\n".join(bad))
        print(f"\nFAILED. Logs: {folder}")
        return 1
    print("All cases passed.")
    if not args.out:
        shutil.rmtree(folder)
    return 0


if __name__ == "__main__":
    sys.exit(main())
