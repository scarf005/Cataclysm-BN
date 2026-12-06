"""Benchmark only: load times of the tiles game with and without the tileset base phase ahead.

Reads <dir>/<variant>/<round>/trace.tsv and stdout.log of every load directory given, one per runner.
Prints, per runner and variant, the median and min-max over the rounds in ms, and the median of the paired
differences ahead minus no-ahead of the same round. Exits with 1 when a proof check fails.

Usage: bench-tileset-load-ahead-summary.py <load dir>...
"""

import re
import statistics
import sys
from pathlib import Path

VARIANTS = ("ahead", "no-ahead")
SPANS = {
    "lua": ("packs:start", "packs:lua_preload_done"),
    "json": ("packs:lua_preload_done", "packs:json_read_done"),
    "finalize": ("packs:json_read_done", "packs:finalize_done"),
    "check": ("packs:lua_finalize_done", "packs:check_done"),
    "total": ("packs:start", "packs:lua_main_done"),
}
SCOPES = {
    "load_base": "tileset:load_base",
    "finish_load": "tileset:finish_load",
    "load_for_active_world": "tileset_loading::load_for_active_world",
    "mapgen_weights": "finalize: Mapgen weights",
}


def read_run(path: Path) -> dict:
    marks, scopes = {}, {}
    for line in (path / "trace.tsv").read_text().splitlines():
        parts = line.split("\t")
        if len(parts) != 6:
            continue
        tid, _, start, wall, _, name = parts
        if name.startswith("MARK "):
            marks.setdefault(name[5:], {"tid": tid, "start": int(start)})
        else:
            scopes.setdefault(name, {"tid": tid, "start": int(start), "wall": int(wall)})
    stdout = (path / "stdout.log").read_text(errors="replace")
    bench = dict(re.findall(r"(\w+)=(\S+)", " ".join(l for l in stdout.splitlines() if l.startswith("bench: "))))
    main_tid = marks["packs:start"]["tid"]
    run = {k: (marks[b]["start"] - marks[a]["start"]) / 1e6 for k, (a, b) in SPANS.items()}
    run |= {k: scopes[n]["wall"] / 1e6 if n in scopes else float("nan") for k, n in SCOPES.items()}
    world = scopes.get(SCOPES["load_for_active_world"])
    finish = scopes.get(SCOPES["finish_load"])
    # Time in load_for_active_world before finish_load starts: the wait for the base phase, or the base phase itself.
    run["before_finish_load"] = (finish["start"] - world["start"]) / 1e6 if world and finish else float("nan")
    base = scopes.get(SCOPES["load_base"])
    run["base_on_worker"] = bool(base) and base["tid"] != main_tid
    run["ahead_started"] = "tileset:ahead_started" in marks
    run["renderer"] = bench.get("renderer", "?")
    run["use_tiles"] = bench.get("use_tiles", "?")
    run["workers"] = bench.get("pool_workers", "?")
    run["tileset"] = bench.get("tileset", "?")
    run["proof"] = (f"main tid {main_tid}, tileset:load_base tid {base['tid'] if base else 'missing'}, "
                    f"renderer={run['renderer']} use_tiles={run['use_tiles']} tileset={run['tileset']}")
    return run


def rounds(variant_dir: Path) -> list[Path]:
    return sorted((p for p in variant_dir.iterdir() if p.is_dir()), key=lambda p: int(p.name))


def summarize(load_dir: Path) -> bool:
    runs = {v: [read_run(p) for p in rounds(load_dir / v)] for v in VARIANTS}
    cpu = (load_dir / "cpu.txt").read_text().strip() if (load_dir / "cpu.txt").exists() else "?"
    print(f"### {load_dir.name}\n\n```\n{cpu}\n```\n")
    ok = True
    for v in VARIANTS:
        first = runs[v][0]
        print(f"- {v}: renderer={first['renderer']}, use_tiles={first['use_tiles']}, pool workers={first['workers']}, "
              f"tileset={first['tileset']}; round 1: {first['proof']}")
        for i, r in enumerate(runs[v], 1):
            want_worker = v == "ahead"
            if r["use_tiles"] != "1" or r["base_on_worker"] != want_worker or r["ahead_started"] != want_worker:
                print(f"  - PROOF FAILED round {i}: {r['proof']}, ahead_started={r['ahead_started']}")
                ok = False
    keys = [*SPANS, *SCOPES, "before_finish_load"]
    print(f"\nms over {len(runs['ahead'])} rounds: median [min-max]; diff = median of ahead minus no-ahead per round\n")
    print("| measure | ahead | no-ahead | diff |")
    print("| --- | --- | --- | --- |")
    cell = lambda xs: f"{statistics.median(xs):.0f} [{min(xs):.0f}-{max(xs):.0f}]"
    for k in keys:
        a, n = [r[k] for r in runs["ahead"]], [r[k] for r in runs["no-ahead"]]
        diffs = [x - y for x, y in zip(a, n)]
        print(f"| {k} | {cell(a)} | {cell(n)} | {statistics.median(diffs):+.0f} [{min(diffs):+.0f} to {max(diffs):+.0f}] |")
    print()
    return ok


def main() -> None:
    ok = all([summarize(Path(d)) for d in sys.argv[1:]])
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
