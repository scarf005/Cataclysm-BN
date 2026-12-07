"""Benchmark only, never merged: compare save time before and after parallel overmap saves."""

import re
import statistics
import sys
from collections import defaultdict

rows = defaultdict(list)
for line in open(sys.argv[1]):
    side_name = line.split()[0]
    fields = {k: float(v) for k, v in re.findall(r"(\S+)=(-?[0-9.]+)", line)}
    if fields["round"] == 0:
        continue
    rows[(side_name, int(fields["side"]))].append(fields)

sides = sorted({side for _, side in rows})
for title, key in [("total save", "total_ms"), ("overmap step", "phase.maps.overmaps_ms")]:
    print(f"\nMedian {title} time (ms) of saves after the first.\n")
    print("| explored square | overmaps | before | after | speedup |")
    print("| --- | --- | --- | --- | --- |")
    for side in sides:
        b = statistics.median(r[key] for r in rows[("before", side)])
        a = statistics.median(r[key] for r in rows[("after", side)])
        n = statistics.median(r["overmap.writes"] for r in rows[("after", side)])
        print(f"| {side}x{side} | {n:.0f} | {b:.1f} | {a:.1f} | {b / a:.2f}x ({(a - b) / b * 100:+.0f}%) |")
