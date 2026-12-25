#!/usr/bin/env python3
"""Run whole test programs as a queue of processes, N at once, sized by the durations of the last runs.

    build-scripts/run-test-parts.py out/build/linux-full/tests/cata_test-mcp \\
        out/build/linux-full/tests/cata_test-mcp-messages

The cases of one source file stay together and in order, as they may share an expensive state. Only
a file that is longer than a fair share is cut. Each process takes the longest files that are left, up
to a share of the time that is left, so the run stays short when fewer than N jobs are free. The files that need a compute device run with
software GPU compute, all others with CPU compute. At the end the script prints the failures of all
parts and checks that every case ran. With --cases it runs and checks only the cases that a file
names. Each part but the first holds a job of the GNU make job pool that MAKEFLAGS names, if any
(--jobserver-auth=fifo:PATH), so tests and compilers share the CPU.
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
START_SECONDS = 8.0  # loading the game data, for each process
SHORTEST_SECONDS = 120.0  # a shorter process would spend much of its time on that
UNKNOWN_SECONDS = 0.3
DURATION = re.compile(r"^(\d+\.\d+) s: (.*)$")
COUNT = re.compile(r"^(?:All tests passed \(.* in|test cases: +)(?: )?(\d+)(?: test cases?\)| \|)")
RULE = "-" * 79
STARTED = "started: "  # printed by tests/test_main.cpp before each case


@dataclasses.dataclass
class Unit:
    """Cases that stay in one process."""
    program: str
    compute: str
    cases: list
    seconds: float


@dataclasses.dataclass
class Run:
    """One process: the units of one program and compute kind that a part got."""
    program: str
    compute: str
    cases: list
    log: pathlib.Path = None
    seconds: float = 0.0
    cpu: float = 0.0
    status: int = 0
    hung: str = ""  # why the time limit ended the process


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
    queue, loads = [], []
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
        queue.append([Run(program, compute, sorted(cases, key=lambda n: order[program, n]))])
        loads.append(START_SECONDS + seconds)
    return queue, loads


def start(run, args, folder, label):
    names = folder / f"{label}.names"
    names.write_text("".join(f"{pattern(name)}\n" for name in run.cases))
    run.log = folder / f"{label}.log"
    command = [run.program, f"--user-dir={folder / label}/", "--rng-seed", str(args.seed),
               "--gpu-backend=software", "-w", "NoTests", "--durations", "yes", "-f", str(names)]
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
    with open(run.log, "wb") as out:
        return subprocess.Popen(command, stdout=out, stderr=subprocess.STDOUT, env=env,
                                stdin=subprocess.DEVNULL, start_new_session=True)


def stop(processes):
    """Ends the processes with all their children."""
    for sign, seconds in ((signal.SIGTERM, 5), (signal.SIGKILL, None)):
        for process in processes:
            try:
                os.killpg(process.pid, sign)
            except ProcessLookupError:
                pass
        for process in processes:
            try:
                process.wait(seconds)
            except subprocess.TimeoutExpired:
                pass


def backtrace(run, process):
    """What the test program below the server does now, or why that is not known."""
    if not shutil.which("gdb"):
        return "gdb is not installed: no backtrace"
    for entry in pathlib.Path("/proc").glob("[0-9]*"):
        try:
            pid = int(entry.name)
            if os.getsid(pid) != process.pid or not os.path.samefile(entry / "exe", run.program):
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


class Watch:
    """Notices that no case or section of a process has ended for the time limit."""

    def __init__(self, limit):
        self.limit = limit
        self.sizes, self.ended, self.since = {}, {}, {}

    def check(self, run, process):
        """Text about the case that hangs, else nothing."""
        now = time.monotonic()
        key = process.pid
        self.since.setdefault(key, now)
        size = run.log.stat().st_size
        if size != self.sizes.get(key):
            self.sizes[key] = size
            ended = sum(1 for line in run.log.read_text(errors="replace").splitlines()
                        if DURATION.match(line))
            if ended != self.ended.get(key):
                self.ended[key], self.since[key] = ended, now
        if now - self.since[key] < self.limit:
            return ""
        started = [line.removeprefix(STARTED) for line in
                   run.log.read_text(errors="replace").splitlines() if line.startswith(STARTED)]
        where = f"in: {started[-1]}" if started else "before the first case"
        return (f"No case or section ended for {self.limit:.0f} s. The process hangs {where}\n"
                + backtrace(run, process))


def run_parts(parts, args, folder):
    """Runs the queue, at most args.parts at once and as far as jobs allow."""
    pool = JobPool()
    waiting = [(i, list(part)) for i, part in enumerate(parts) if part]
    active = {}  # process id: (part number, its processes still to run, run, process, start time)

    def next_of(i, runs):
        run = runs.pop(0)
        label = f"part{i + 1}-{pathlib.Path(run.program).name}-{run.compute}"
        process = start(run, args, folder, label)
        active[process.pid] = (i, runs, run, process, time.monotonic())

    # The end of a process writes to this pipe, so one poll waits for processes and for jobs.
    watch = Watch(args.time_limit)
    ended, wakeup = os.pipe()
    os.set_blocking(ended, False)
    os.set_blocking(wakeup, False)
    signal.signal(signal.SIGCHLD, lambda *_: None)
    signal.set_wakeup_fd(wakeup)
    # An interrupted script returns its jobs too.
    for sign in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(sign, lambda *_: sys.exit("terminated"))
    try:
        while waiting or active:
            while waiting and len(active) < args.parts and pool.take():
                next_of(*waiting.pop(0))
            # A free token wakes the script only when it can use one.
            wanted = waiting and len(active) < args.parts and pool.fifo is not None
            select.select([ended, pool.fifo] if wanted else [ended], [], [],
                          min(10, args.time_limit / 4))
            try:
                os.read(ended, 4096)
            except BlockingIOError:
                pass
            for pid, (i, runs, run, process, began) in list(active.items()):
                done, status, usage = os.wait4(pid, os.WNOHANG)
                if not done:
                    run.hung = run.hung or watch.check(run, process)
                    if not run.hung:
                        continue
                    os.killpg(pid, signal.SIGKILL)
                    _, status, usage = os.wait4(pid, 0)
                run.status = process.returncode = os.waitstatus_to_exitcode(status)
                del active[pid]
                run.seconds = time.monotonic() - began
                run.cpu = usage.ru_utime + usage.ru_stime
                print(f"part {i + 1}: {len(run.cases)} cases, {run.compute}, {run.seconds:.0f} s, "
                      f"{run.cpu:.0f} s CPU, exit {run.status}", flush=True)
                if runs:
                    next_of(i, runs)
                else:
                    pool.give()
    finally:
        signal.set_wakeup_fd(-1)
        stop([entry[3] for entry in active.values()])
        while pool.held:
            pool.give()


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
        elif not found and not line.startswith(STARTED):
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
    parser.add_argument("-n", "--parts", type=int, default=4)
    parser.add_argument("--cases", type=pathlib.Path,
                        help="run only the cases that this file names, one exact name on each line, "
                             "as --list-test-names-only prints them")
    parser.add_argument("--server", default=os.environ.get("EXP_SERVER"),
                        help="exp-server that calculates for the tests (default: EXP_SERVER)")
    parser.add_argument("--seed", type=int, default=424242)
    parser.add_argument("--time-limit", type=float, default=600,
                        help="seconds without the end of a case or section after which a process fails")
    parser.add_argument("--out", type=pathlib.Path,
                        help="new folder for logs and worlds, kept afterwards")
    parser.add_argument("--durations", type=pathlib.Path,
                        default=pathlib.Path(os.environ.get("XDG_CACHE_HOME") or
                                             pathlib.Path.home() / ".cache")
                        / "cata-test-durations.json",
                        help="file with the seconds of each case, updated by each run")
    parser.add_argument("--dry-run", action="store_true", help="print the parts only")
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
    total = sum(known.get(n, UNKNOWN_SECONDS) for cases in listed.values() for _, n in cases)
    limit = min(total / args.parts / 4, SHORTEST_SECONDS / 2)
    units = [u for p, cases in listed.items() for u in make_units(p, cases, known, limit)]
    parts, loads = split(units, args.parts)
    for i, (part, load) in enumerate(zip(parts, loads)):
        print(f"part {i + 1}: about {load:.0f} s, "
              + ", ".join(f"{len(r.cases)} {pathlib.Path(r.program).name} {r.compute}" for r in part))
    if args.dry_run:
        return 0

    if args.out:
        args.out.mkdir(parents=True)
        folder = args.out.resolve()
    else:
        folder = pathlib.Path(tempfile.mkdtemp(prefix="cata-test-parts."))
    began = time.monotonic()
    run_parts(parts, args, folder)
    wall = time.monotonic() - began

    bad, seen = [], collections.Counter()
    for run in (run for part in parts for run in part):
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

    cpu = sum(run.cpu for part in parts for run in part)
    print(f"\n{len(seen)} of {len(wanted)} cases in {wall:.0f} s, {cpu:.0f} s CPU")
    if bad:
        print("\n" + "\n\n".join(bad))
        print(f"\nFAILED. Logs: {folder}")
        return 1
    print("All parts passed.")
    if not args.out:
        shutil.rmtree(folder)
    return 0


if __name__ == "__main__":
    sys.exit(main())
