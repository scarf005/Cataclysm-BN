#!/usr/bin/env python3
"""Checks the queue of run-test-parts.py with a small program that behaves like the test programs."""

import fcntl
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile
import time
import unittest
import unittest.mock

SCRIPT = pathlib.Path(__file__).with_name("run-test-parts.py")
# Each case is named by what it does. The file of a case is the word before the colon.
PROGRAM = r'''#!/usr/bin/env python3
import fcntl, os, signal, sys, time

CASES = [line.split(": ") for line in open(__file__ + ".cases").read().splitlines()]


def work(seconds, share=0.25):
    """Uses CPU time, but no more than this share of a CPU, as under a CPU quota. Catches up if it got less."""
    began, before = time.monotonic(), time.process_time()
    while (used := time.process_time() - before) < seconds:
        if used > (time.monotonic() - began) * share:
            time.sleep(0.02)


def ask_server(serve):
    """Waits for the answer of a process that calculates it, and for ever if that ends without one."""
    answer, reply = os.pipe()
    if os.fork() == 0:
        serve()
        os.write(reply, b"1")
        os._exit(0)
    os.read(answer, 1)


def run(name, parent=0):
    print(f"started: {name}", flush=True)
    failed = name.startswith("fails")
    if name.startswith("crashes"):
        os.kill(os.getpid(), signal.SIGSEGV)
    if name.startswith("hangs"):
        time.sleep(60)
    if name.startswith("spins"):
        work(60)
    if name.startswith("asks again and again"):
        work(60, share=0.1)
    if name.startswith("is slow"):
        work(1.2)
    if name.startswith("asks a slow server"):
        ask_server(lambda: work(1.2))
    if name.startswith("asks a server that spins"):
        ask_server(lambda: work(60))
    if name.startswith("asks a dead server"):
        ask_server(lambda: os._exit(1))
    if name.startswith("ends the program"):
        os.kill(parent, signal.SIGKILL)
        time.sleep(60)
    if name.startswith("waits"):
        began = time.time()
        time.sleep(0.2)
        print("at", began, time.time())
    if failed:
        print("-" * 79, name, "-" * 79, "a.cpp:1: FAILED:", "." * 79, sep="\n")
        print(f"Failed test case: {name} (assertion failed)")
    print(f"ended: {name} (1 assertions)\n0.100 s: {name}", flush=True)
    return failed


def total(count, failed):
    print("=" * 79)
    print(f"test cases: {count} | {failed} failed" if failed
          else f"All tests passed ({count} assertions in {count} test case{'s' * (count > 1)})", flush=True)
    os._exit(failed)


def unquoted(text):
    return text.strip()[1:-1].replace("\\", "")


if "--list-test-names-only" in sys.argv:
    print("\n".join(name for _, name in CASES))
elif "--list-tests" in sys.argv:
    print("All available test cases:")
    for file, name in CASES:
        print(f"  {name}\n      [#{file}]")
elif "--fork-cases" in sys.argv:
    fault = CASES[0][1]
    if fault == "breaks the data":
        sys.exit("Terminated: bad data")
    if fault == "stops in the data":
        time.sleep(60)
    print("fork: loaded", flush=True)
    if fault == "stops in the state":
        time.sleep(60)
    if fault == "breaks before the first fork":
        os.close(0)
    print("fork: ready", flush=True)
    if fault == "breaks before the first fork":
        time.sleep(0.5)
        sys.exit("Terminated: bad map job")
    children = {}
    signal.set_wakeup_fd(-1)
    signal.signal(signal.SIGCHLD, lambda *_: None)
    os.set_blocking(0, False)
    text = b""
    while True:
        pid, status = os.waitpid(-1, os.WNOHANG) if children else (0, 0)
        if pid:
            print(f"fork: ended {children.pop(pid)} {status} 0.5", flush=True)
        try:
            data = os.read(0, 4096)
        except BlockingIOError:
            time.sleep(0.01)
            continue
        if not data:
            if fault == "stops at the end":
                time.sleep(60)
            break
        *lines, text = (text + data).split(b"\n")
        for line in lines:
            number, log, pattern = line.decode().split("\t")
            parent, pid = os.getpid(), os.fork()
            if pid == 0:
                os.setpgid(0, 0)
                out = os.open(log, os.O_CREAT | os.O_WRONLY)
                os.dup2(out, 1)
                os.dup2(out, 2)
                lock = open(log + ".lock", "w")
                fcntl.flock(lock, fcntl.LOCK_EX)
                if fault == "stops in the fork":
                    time.sleep(60)
                total(1, run(unquoted(pattern), parent))
            children[pid] = number
            if fault == "stops in the fork":
                time.sleep(60)
            print(f"fork: started {number} {pid}", flush=True)
            if fault == "stops after a fork":
                time.sleep(60)
    for pid in children:
        os.kill(pid, signal.SIGKILL)
else:
    names = {unquoted(line) for line in open(sys.argv[sys.argv.index("-f") + 1])}
    chosen = [name for _, name in CASES if name in names]
    total(len(chosen), sum(run(name) for name in chosen))
'''


class QueueTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = pathlib.Path(temp.name)
        self.program = self.folder / "tests"
        self.program.write_text(PROGRAM)
        self.program.chmod(0o755)
        self.durations = self.folder / "durations.json"
        self.runs = 0

    def run_script(self, *cases, options=(), seconds=None):
        pathlib.Path(f"{self.program}.cases").write_text("\n".join(cases))
        self.durations.write_text(json.dumps(seconds or {}))
        self.runs += 1
        self.out = self.folder / f"out{self.runs}"
        env = {name: value for name, value in os.environ.items() if name not in ("EXP_SERVER", "MAKEFLAGS")}
        env["MAKEFLAGS"] = os.environ.get("JOBS", "")
        self.began = time.time()
        done = subprocess.run(
            [sys.executable, SCRIPT, self.program, "--durations", self.durations, "--out", self.out,
             "--time-limit", "2", *options], env=env, stdout=subprocess.PIPE, text=True, timeout=60)
        self.output = done.stdout
        return done.returncode

    def logs(self):
        """The case of each process that the queue started, in this order."""
        return [re.search("^started: (.*)", path.read_text(), re.M)[1]
                for path in sorted(self.out.glob("[0-9]*.log"))]

    def test_each_case_runs_once_in_its_own_process(self):
        self.assertEqual(self.run_script("a_test: one, \"two\"", "a_test: three", "b_test: four"), 0, self.output)
        self.assertEqual(len(self.logs()), 3)
        self.assertIn("3 of 3 cases", self.output)

    def test_the_longest_case_starts_first_and_a_new_one_before_it(self):
        self.run_script("a_test: short", "a_test: long", "b_test: middle", "b_test: new", options=["-n", "1"],
                        seconds={"short": 0.1, "long": 9.0, "middle": 3.0})
        self.assertEqual(self.logs(), ["new", "long", "middle", "short"])

    def test_a_failure_a_crash_and_a_hang_cost_one_case_each(self):
        self.assertEqual(self.run_script("a_test: fails", "a_test: crashes", "a_test: hangs", "a_test: passes",
                                         "b_test: passes, too"), 1)
        self.assertIn("3 of 5 cases", self.output)  # The failed one ended, too.
        self.assertRegex(self.output, r"FAILED \(exit 1, .*: fails")
        self.assertRegex(self.output, r"FAILED \(exit -11, .*: crashes")
        self.assertRegex(self.output, r"The process hangs in: hangs")
        self.assertRegex(self.output, r"tests: ran 0 times: crashes")
        self.assertRegex(self.output, r"tests: ran 0 times: hangs")
        self.assertNotIn("ran 0 times: passes", self.output)

    def test_the_limit_counts_the_cpu_time_of_a_case_and_of_its_server(self):
        for option in ([], ["--shared"]):
            with self.subTest(option):
                self.assertEqual(self.run_script("a_test: is slow", "b_test: asks a slow server", options=option), 0,
                                 self.output)
                self.assertGreater(max(path.stat().st_mtime for path in self.out.glob("*.log")) - self.began, 4)

    def test_a_case_that_works_or_waits_for_ever_is_ended(self):
        for case, reason in (("spins", r"in [2-9] s of CPU time"),
                             ("asks a server that spins", r"in [2-9] s of CPU time"),
                             ("hangs", r"for \d+ s, with only 0\.\d s of CPU time"),
                             ("asks a dead server", r"for \d+ s, with only 0\.\d s of CPU time")):
            with self.subTest(case):
                self.assertEqual(self.run_script(f"a_test: {case}", "a_test: passes"), 1)
                self.assertRegex(self.output, rf"No case or section ended {reason}\. The process hangs in: {case}")
                self.assertRegex(self.output, rf"FAILED \(exit -9, .* CPU\): {case}")
                self.assertIn("1 of 2 cases", self.output)
                self.assert_no_process_is_left()

    def test_a_case_that_always_works_a_little_is_ended_by_the_clock(self):
        self.assertEqual(self.run_script("a_test: asks again and again", "a_test: passes"), 1)
        self.assertRegex(self.output, r"No case or section ended for \d+ s by the clock, in \d+ s of CPU time\. "
                                      r"The process hangs in: asks again and again")
        self.assertIn("1 of 2 cases", self.output)
        self.assert_no_process_is_left()

    def test_the_minute_line_names_a_case_that_runs_for_longer_than_the_limit(self):
        for option in ([], ["--shared"]):
            with self.subTest(option):
                self.assertEqual(self.run_script("a_test: passes", "a_test: is slow", options=option), 0, self.output)
                lines = re.findall("^.* processes ended after .*$", self.output, re.M)
                self.assertRegex("\n".join(lines), r"(?m) s\. Still running: is slow \(\d+ s\)$")
                self.assertNotIn("passes", "".join(lines))

    def test_the_end_of_the_program_that_forks_fails_all_cases_that_are_left(self):
        self.assertEqual(self.run_script("a_test: ends the program", "a_test: passes", options=["-n", "1"],
                                         seconds={"passes": 1.0}), 1)
        self.assertRegex(self.output, r"warm-tests.log \(exit -9\)")
        self.assertIn("ran 0 times: ends the program", self.output)
        self.assertIn("ran 0 times: passes", self.output)

    def test_a_program_that_cannot_load_the_data_fails_all_its_cases(self):
        self.assertEqual(self.run_script("a_test: breaks the data", "a_test: passes", "vision_test: one"), 1)
        self.assertIn("Terminated: bad data", self.output)
        self.assertIn("1 of 3 cases", self.output)

    def test_a_hang_of_the_program_that_forks_ends_with_its_phase(self):
        for case, phase, ran in (("stops in the data", "loads the game data", 1),
                                 ("stops in the state", "clears the state before the first case", 1),
                                 ("stops in the fork", "forks a process for: stops in the fork", 1),
                                 ("stops after a fork", "waits for the end of: stops after a fork", 2),
                                 ("stops at the end", "ends", 3)):
            with self.subTest(case):
                cases = [f"a_test: {case}", "a_test: passes", "vision_test: one"]
                self.assertEqual(self.run_script(*cases, options=["-n", "1"], seconds={"passes": 0.1}), 1)
                self.assertRegex(self.output, rf"(?m)^The program that forks the cases hangs while it {phase}\.")
                self.assertRegex(self.output, r"warm-tests.log \(exit -9\)")
                self.assertIn(f"{ran} of 3 cases", self.output)
                self.assert_no_process_is_left()

    def assert_no_process_is_left(self):
        for path in self.out.glob("*.lock"):
            with open(path) as lock:
                for _ in range(50):
                    try:
                        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                        break
                    except BlockingIOError:
                        time.sleep(0.1)
                else:
                    self.fail(f"the process of {path.stem} still runs")

    def test_the_end_of_the_program_before_a_fork_is_reported(self):
        self.assertEqual(self.run_script("a_test: breaks before the first fork", "a_test: passes",
                                         "vision_test: one"), 1)
        self.assertIn("Terminated: bad map job", self.output)
        self.assertIn("1 of 3 cases", self.output)

    def test_the_shared_jobs_limit_the_processes_and_come_back(self):
        fifo = self.folder / "jobs"
        os.mkfifo(fifo)
        jobs = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)
        self.addCleanup(os.close, jobs)
        os.write(jobs, b"+")
        cases = [f"a_test: waits {i}" for i in range(6)] + ["vision_test: one"]
        with unittest.mock.patch.dict(os.environ, {"JOBS": f"-j --jobserver-auth=fifo:{fifo}"}):
            self.assertEqual(self.run_script(*cases, options=["-n", "9"]), 0, self.output)
        self.assertEqual(os.read(jobs, 9), b"+")
        times = [tuple(map(float, re.search("^at (.*) (.*)", path.read_text(), re.M).groups()))
                 for path in self.out.glob("[0-9]*.log")]
        self.assertEqual(max(sum(1 for start, end in times if start <= at < end) for at, _ in times), 2)

    def test_files_that_need_a_device_share_a_process(self):
        self.assertEqual(self.run_script("vision_test: one", "vision_test: two", "a_test: three"), 0)
        self.assertEqual(self.logs(), ["three"])
        self.assertRegex(self.output, r"part \d+: 2 cases, gpu_software")

    def test_shared_processes_keep_the_cases_of_a_file_in_order(self):
        self.assertEqual(self.run_script("a_test: one", "a_test: two", "b_test: three", options=["--shared"]), 0)
        self.assertEqual(self.logs(), [])
        log = "".join(path.read_text() for path in self.out.glob("part*.log"))
        self.assertLess(log.index("started: one"), log.index("started: two"))
        self.assertIn("3 of 3 cases", self.output)

    def test_named_cases_only(self):
        names = self.folder / "names"
        names.write_text("two\n")
        self.assertEqual(self.run_script("a_test: one", "a_test: two", options=["--cases", names]), 0)
        self.assertEqual(self.logs(), ["two"])
        self.assertIn("1 of 1 cases", self.output)


if __name__ == "__main__":
    unittest.main()
