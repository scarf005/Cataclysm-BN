"""Prints the median times of the small JSON parse benchmark (tests/bench_json_test.cpp) of base and head.

Each argument is the output folder of one load job, with the files parse-base.txt and parse-head.txt. Each line of
them is "<case> <ns per parse>", one line per case and round.
"""

import statistics
import sys
from pathlib import Path

print("| runner | case | rounds | base ns | head ns | speedup |")
print("| ------ | ---- | ------ | ------- | ------- | ------- |")
for folder in sys.argv[1:]:
    times = {}
    for side in ("base", "head"):
        for line in (Path(folder) / f"parse-{side}.txt").read_text().splitlines():
            case, ns = line.split()
            times.setdefault(case, {}).setdefault(side, []).append(float(ns))
    for case, sides in times.items():
        base = statistics.median(sides["base"])
        head = statistics.median(sides["head"])
        rounds = min(len(sides["base"]), len(sides["head"]))
        print(f"| {Path(folder).name} | {case} | {rounds} | {base:.0f} | {head:.0f} | {base / head:.2f}x |")
