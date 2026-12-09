#!/usr/bin/env python3
"""Summarize uprobe events from `perf script` on stdin.

usage: perf script -i DATA | probes.py BINARY KEYS [EVENT=MANGLED_SYMBOL ...]
Prints each event's count, count per key, and the value histogram of each argument.
A `ret` argument (return address) becomes the calling function; that needs the probed symbol of its event,
because the probe address minus that symbol's address is where the binary was loaded.
"""
import bisect
import collections
import re
import subprocess
import sys

binary, keys = sys.argv[1], int(sys.argv[2])
probed = dict(a.split("=", 1) for a in sys.argv[3:])


def nm(*flags):
    out = subprocess.run(["nm", *flags, "--defined-only", binary], capture_output=True, text=True).stdout
    return [(int(a, 16), t, n) for a, t, n in (l.split(" ", 2) for l in out.splitlines() if l.count(" ") >= 2)]


addr_of = {n: a for a, _, n in nm()}
funcs = sorted((a, n) for a, t, n in nm("-C") if t in "tTwW")
starts = [a for a, _ in funcs]


def caller(off):
    i = bisect.bisect_right(starts, off) - 1
    return funcs[i][1][:150] if i >= 0 else hex(off)


line = re.compile(r":\s+(\S+:\S+):\s+\(([0-9a-f]+)\)(.*)$")
count = collections.Counter()
values = collections.defaultdict(collections.Counter)
for l in sys.stdin:
    m = line.search(l)
    if not m:
        continue
    ev, ip, rest = m.group(1), int(m.group(2), 16), m.group(3)
    count[ev] += 1
    for k, v in re.findall(r"(\w+)=(\S+)", rest):
        if k == "ret" and ev in probed:
            v = caller(int(v, 16) - (ip - addr_of[probed[ev]]))
        values[(ev, k)][v] += 1

for ev, n in sorted(count.items()):
    print(f"{ev}: {n} calls, {n / keys:.2f} per key")
    for (e, k), c in sorted(values.items()):
        if e == ev:
            for v, cv in c.most_common(25):
                print(f"    {k}={v}: {cv} ({cv / keys:.2f} per key)")
