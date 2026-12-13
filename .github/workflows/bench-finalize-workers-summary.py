"""Benchmark only: the game data load of the branch head against its measurement base.

Reads <dir>/<side>/<round>/trace.tsv and stdout.log of every load directory given, one per runner, for the sides
base and head. Prints, per runner, the median and min-max over the rounds of each side, and the median and range
of the paired differences head - base of the same round, for the load phases, the main thread CPU time of the
finalize phase, the peak RSS and the wall time of each finalize step. Exits with 1 when a round is missing.

Usage: bench-finalize-workers-summary.py <load dir>...
"""

import math
import re
import statistics
import sys
from pathlib import Path

SIDES = ["base", "head"]
SPANS = {
    "json": ("packs:lua_preload_done", "packs:json_read_done"),
    "finalize": ("packs:json_read_done", "packs:finalize_done"),
    "check": ("packs:lua_finalize_done", "packs:check_done"),
    "total": ("packs:start", "packs:lua_main_done"),
}


def read_run(path: Path) -> dict | None:
    trace = path / "trace.tsv"
    if not trace.exists():
        return None
    marks, steps = {}, {}
    for line in trace.read_text().splitlines():
        parts = line.split("\t")
        if len(parts) != 6:
            continue
        tid, _, start, wall, cpu, name = parts
        if name.startswith("MARK "):
            marks.setdefault(name[5:], {"tid": tid, "start": int(start), "cpu": int(cpu)})
        elif name.startswith("finalize: "):
            steps[name] = steps.get(name, 0) + int(wall) / 1e6
    if "packs:lua_main_done" not in marks:
        return None
    stdout = (path / "stdout.log").read_text(errors="replace")
    bench = dict(re.findall(r"(\w+)=(\S+)", " ".join(l for l in stdout.splitlines() if l.startswith("bench: "))))
    run = {k: (marks[b]["start"] - marks[a]["start"]) / 1e6 for k, (a, b) in SPANS.items()}
    a, b = marks["packs:json_read_done"], marks["packs:finalize_done"]
    run["finalize main cpu"] = (b["cpu"] - a["cpu"]) / 1e6
    run["maxrss_mb"] = int(bench.get("maxrss_kb", "0")) / 1024 or math.nan
    run["steps"] = steps
    run["proof"] = f"renderer={bench.get('renderer', '?')} pool_workers={bench.get('pool_workers', '?')}"
    return run


def rounds(side_dir: Path) -> list[Path]:
    if not side_dir.is_dir():
        return []
    return sorted((p for p in side_dir.iterdir() if p.is_dir()), key=lambda p: int(p.name))


def cell(xs: list[float]) -> str:
    xs = [x for x in xs if not math.isnan(x)]
    if not xs:
        return "-"
    return f"{statistics.median(xs):.1f} [{min(xs):.1f}-{max(xs):.1f}]"


def summarize(load_dir: Path) -> bool:
    cpu = (load_dir / "cpu.txt").read_text().strip() if (load_dir / "cpu.txt").exists() else "?"
    print(f"### {load_dir.name}\n\n```\n{cpu}\n```\n")
    runs = {s: [read_run(p) for p in rounds(load_dir / s)] for s in SIDES}
    if not all(runs.values()) or any(r is None for rs in runs.values() for r in rs):
        done = {s: sum(r is not None for r in rs) for s, rs in runs.items()}
        print(f"incomplete, complete rounds {done}\n")
        return False
    for s in SIDES:
        print(f"- {s} round 1: {runs[s][0]['proof']}")
    for r in [*runs["base"], *runs["head"]]:
        r |= {k: v for k, v in r["steps"].items()}
    # The finalize steps of at least 2 ms in a side, longest first.
    median = {k: max(statistics.median(r.get(k, 0) for r in runs[s]) for s in SIDES)
              for k in {k for r in runs["base"] + runs["head"] for k in r["steps"]}}
    steps = sorted((k for k, m in median.items() if m >= 2), key=lambda k: -median[k])
    print(f"\nms (MB) over {len(runs['base'])} rounds: median [min-max]; head - base = median [range] of the paired "
          "differences of the same round\n")
    print("| measure | base | head | head - base |")
    print("| --- | --- | --- | --- |")
    for k in [*SPANS, "finalize main cpu", "maxrss_mb", *steps]:
        cols = {s: [r.get(k, math.nan) for r in runs[s]] for s in SIDES}
        d = [h - b for b, h in zip(cols["base"], cols["head"]) if not (math.isnan(b) or math.isnan(h))]
        diff = f"{statistics.median(d):+.1f} [{min(d):+.1f} to {max(d):+.1f}]" if d else "-"
        print(f"| {k} | {cell(cols['base'])} | {cell(cols['head'])} | {diff} |")
    print()
    return True


def main() -> None:
    ok = all([summarize(Path(d)) for d in sys.argv[1:]])
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
