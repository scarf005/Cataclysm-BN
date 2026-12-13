"""Summarize elapsed milliseconds per verified movement after warm-up."""

import math
from pathlib import Path
from statistics import median
import sys

root = Path(sys.argv[1])
count = int(sys.argv[2])
names = sys.argv[3:]
scenes = dict(
    open=(80, 0), street=(80, 0), underground=(80, 0), straight=(60, 5), border=(30, 30)
)


def sample(name, i):
    result = {}
    for line in (root / f"{name}-{i}/test.log").read_text().splitlines():
        if not line.startswith("FOV "):
            continue
        _, scene, steps, shifts, calls, layers, *raw = line.split()
        values = list(map(float, raw))
        if (int(steps), int(shifts)) != scenes[scene] or int(calls) < int(steps):
            raise ValueError(line)
        if (
            len(values) != 5
            or scene in result
            or not all(math.isfinite(x) and x >= 0 for x in values)
        ):
            raise ValueError(line)
        result[scene] = values + [int(layers) / int(steps)]
    if result.keys() != scenes.keys():
        raise ValueError(result)
    return result


assert count > 0 and len(names) >= 2
data = {name: [sample(name, i) for i in range(1, count + 1)] for name in names}
print(f"Median of {count} rounds in ms/step. Fill includes 2D casts.")
print("| Scene | Stage | " + " | ".join(names) + " | Speedup | Time saved | Wins |")
print("|---|---|" + "---:|" * (len(names) + 3))
for scene in scenes:
    for j, stage in enumerate(
        ["Walking", "Sight", "3D cast", "Fill", "2D casts", "2D calls/step"]
    ):
        groups = [[s[scene][j] for s in samples] for samples in data.values()]
        times = list(map(median, groups))
        a, b = times[0], times[-1]
        wins = sum(x > y for x, y in zip(groups[0], groups[-1]))
        ratio = f"{a / b:.3f}x" if b else "n/a"
        saved = f"{100 * (1 - b / a):+.1f}%" if a else "n/a"
        print(
            f"| {scene} | {stage} | "
            + " | ".join(f"{x:.5f}" for x in times)
            + f" | {ratio} | {saved} | {wins}/{count} |"
        )
