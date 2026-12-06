"""summary.py <runner dir>...: Markdown tables of the CPU time for each key press.

Input: <runner dir>/<scene>/<binary>/<round>/cpu.txt from scene.sh. A run without cpu.txt failed. A run
under half of the median of its scene and binary lost key presses (for example to a prompt); both kinds
are dropped and counted. Paired values compare runs of the same runner, scene and round.
"""
import collections
import pathlib
import re
import statistics
import sys

BINS = ["base", "mid", "head"]
SCENES = ["town-pass", "town-walk", "town-zoom", "field-pass", "field-walk"]

runs = collections.defaultdict(dict)  # (metric, scene, bin) -> {(runner, round): ms}
expected = collections.Counter()
for runner in sys.argv[1:]:
    for run in sorted(pathlib.Path(runner).glob("*/*/*")):
        if not run.is_dir():
            continue
        scene, name, rnd = run.parts[-3:]
        expected[(scene, name)] += 1
        cpu = run / "cpu.txt"
        if not cpu.exists():
            continue
        fields = dict(re.findall(r"(\w+)=(-?[\d.]+)", cpu.read_text()))
        for metric in ("main_ms", "all_ms"):
            runs[(metric, scene, name)][(runner, rnd)] = float(fields[metric])

for scene in SCENES:
    for name in BINS:
        main = runs[("main_ms", scene, name)]
        if not main:
            continue
        low = statistics.median(main.values()) / 2
        for key in [k for k, v in main.items() if v < low]:
            for metric in ("main_ms", "all_ms"):
                del runs[(metric, scene, name)][key]


def paired(metric, scene, a, b):
    ra, rb = runs[(metric, scene, a)], runs[(metric, scene, b)]
    return [(ra[k], rb[k]) for k in sorted(set(ra) & set(rb))]


titles = {
    "main_ms": "CPU time of the main thread for each key press (ms)",
    "all_ms": "CPU time of all game threads for each key press (ms)",
}
for metric, title in titles.items():
    print(f"### {title}\n")
    print("| scene | base | mid | head | base / head | head - mid, paired | head faster than mid |")
    print("| --- | --- | --- | --- | --- | --- | --- |")
    for scene in SCENES:
        cells = []
        for name in BINS:
            v = list(runs[(metric, scene, name)].values())
            cells.append(f"{statistics.median(v):.2f} (n={len(v)}/{expected[(scene, name)]})" if v else "-")
        ratio = [a / b for a, b in paired(metric, scene, "base", "head")]
        diff = [b - a for a, b in paired(metric, scene, "mid", "head")]
        cells.append(f"{statistics.median(ratio):.2f}x [{min(ratio):.2f}..{max(ratio):.2f}]" if ratio else "-")
        cells.append(f"{statistics.median(diff):+.2f} [{min(diff):+.2f}..{max(diff):+.2f}]" if diff else "-")
        cells.append(f"{sum(d < 0 for d in diff)}/{len(diff)}" if diff else "-")
        print(f"| {scene} | " + " | ".join(cells) + " |")
    print()
print("base = upstream main 809c446d1c, mid = 3bec2973ee (12 commits), head = 98fc542e64 (18 commits: retained tile frame, sidebar, uniform submap caches).")
print("Cells: median (valid runs / all runs). Brackets: lowest and highest paired value.")
for runner in sys.argv[1:]:
    for name in ("cpu.txt", "backend.txt"):
        path = pathlib.Path(runner) / name
        if path.exists():
            print(f"\n{runner} {name}: " + " / ".join(path.read_text().split("\n")[:6]))
