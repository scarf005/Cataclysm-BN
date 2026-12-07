"""Benchmark only, never merged: turn PROFILE lines of the save profile test into tables."""

import re
import statistics
import sys
from collections import defaultdict

rows = defaultdict(list)
for line in open(sys.argv[1]):
    fields = dict(re.findall(r"(\S+)=(-?[0-9.]+)", line))
    if int(fields["round"]) == 0:
        continue
    rows[int(fields["side"])].append({k: float(v) for k, v in fields.items()})


def med(side, key):
    return statistics.median(r.get(key, 0.0) for r in rows[side])


cols = [
    ("total", "total_ms"),
    ("overmaps", "phase.maps.overmaps_ms"),
    ("mapbuffer", "phase.maps.mapbuffer_ms"),
    ("map memory", "phase.player_data.map_memory_ms"),
    ("player data", "phase.player_data_ms"),
    ("master", "phase.master_ms"),
    ("commit", "phase.commit_ms"),
]
print("Median wall time (ms) of saves after the first, per explored square.\n")
print("| side | overmap writes | submap writes | " + " | ".join(c[0] for c in cols) + " |")
print("| --- " * (3 + len(cols)) + "|")
for side in sorted(rows):
    print(
        f"| {side} | {med(side, 'overmap.writes'):.0f} | {med(side, 'submap.writes'):.0f} | "
        + " | ".join(f"{med(side, key):.1f}" for _, key in cols)
        + " |"
    )

print("\nMedian thread time (ms, summed over threads) and bytes per group.\n")
print("| side | group | writes | serialize | compress | raw MB | stored MB |")
print("| --- | --- | --- | --- | --- | --- | --- |")
for side in sorted(rows):
    for group in ("overmap", "overmap_view", "submap", "map_memory", "other"):
        print(
            f"| {side} | {group} | {med(side, group + '.writes'):.0f} "
            f"| {med(side, group + '.serialize_ms'):.1f} | {med(side, group + '.compress_ms'):.1f} "
            f"| {med(side, group + '.raw') / 1e6:.2f} | {med(side, group + '.stored') / 1e6:.2f} |"
        )

print("\nMedian sqlite time (ms).\n")
print("| side | map lock wait | map insert | map commit | player insert | player commit |")
print("| --- | --- | --- | --- | --- | --- |")
db_keys = [
    "map_db.lock_wait_ms",
    "map_db.insert_ms",
    "map_db.commit_ms",
    "player_db.insert_ms",
    "player_db.commit_ms",
]
for side in sorted(rows):
    print(f"| {side} | " + " | ".join(f"{med(side, k):.1f}" for k in db_keys) + " |")
