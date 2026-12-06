"""Benchmark only: the game data load of the tiles game with JSON read as text (text) and as a yyjson DOM
without the stage 3 steps (dom-s2), with step a (dom-a) and with steps a and b (dom-ab).

Reads <dir>/<variant>/<round>/trace.tsv and stdout.log of every load directory given, one per runner.
Prints, per runner, the median and min-max over the rounds, and the median and range of the paired
differences of each variant minus the variant before it in the same round. Exits with 1 when a round is
missing or a proof check (mode and stage 3 steps from the trace) fails.

Usage: bench-json-dom-summary.py <load dir>...
"""

import math
import re
import statistics
import sys
from pathlib import Path

# Variant: (JsonIn mode, stage 3 steps that the trace must show; None for text mode, which uses none).
VARIANTS = {"text": ("text", None), "dom-s2": ("dom", "0"), "dom-a": ("dom", "a"), "dom-ab": ("dom", "ab")}
STEP_LETTERS = (("a", "lookup"), ("b", "object"))
SPANS = {
    "lua": ("packs:start", "packs:lua_preload_done"),
    "json": ("packs:lua_preload_done", "packs:json_read_done"),
    "finalize": ("packs:json_read_done", "packs:finalize_done"),
    "check": ("packs:lua_finalize_done", "packs:check_done"),
    "total": ("packs:start", "packs:lua_main_done"),
}
SCOPES = {"mapgen_weights": "finalize: Mapgen weights"}
STATS = ("worker_parse_ms", "worker_read_ms", "main_parse_ms", "main_read_ms", "wait_ms", "files",
         "worker_files", "ready_files", "waited_files", "main_files", "fallback_files")


def read_run(path: Path) -> dict | None:
    trace = path / "trace.tsv"
    if not trace.exists():
        return None
    marks, scopes, stats, fallbacks, types, stage3 = {}, {}, {}, [], {}, {}
    for line in trace.read_text().splitlines():
        parts = line.split("\t")
        if len(parts) == 4 and parts[0] == "ACC" and parts[3].startswith("type:"):
            types[parts[3][5:]] = (int(parts[2]) / 1e6, int(parts[1]))
            continue
        if len(parts) != 6:
            continue
        tid, _, start, wall, cpu, name = parts
        if name.startswith("MARK "):
            name = name[5:]
            if name.startswith("json_dom:stats "):
                stats = {k: float(v) for k, v in re.findall(r"(\w+)=(\S+)", name)}
            elif name.startswith("json_dom:stage3 "):
                stage3 = dict(re.findall(r"(\w+)=(\d)", name))
            elif name.startswith("json_dom:fallback "):
                fallbacks.append(name[len("json_dom:fallback "):])
            marks.setdefault(name, {"tid": tid, "start": int(start), "cpu": int(cpu)})
        else:
            scopes.setdefault(name, {"tid": tid, "wall": int(wall)})
    if "packs:lua_main_done" not in marks:
        return None
    stdout = (path / "stdout.log").read_text(errors="replace")
    bench = dict(re.findall(r"(\w+)=(\S+)", " ".join(l for l in stdout.splitlines() if l.startswith("bench: "))))
    run = {k: (marks[b]["start"] - marks[a]["start"]) / 1e6 for k, (a, b) in SPANS.items()}
    run["json_main_cpu"] = (marks["packs:json_read_done"]["cpu"] - marks["packs:lua_preload_done"]["cpu"]) / 1e6
    run |= {k: scopes[n]["wall"] / 1e6 if n in scopes else math.nan for k, n in SCOPES.items()}
    run["maxrss_mb"] = int(bench.get("maxrss_kb", "0")) / 1024 or math.nan
    run |= {k: stats.get(k, math.nan) for k in STATS}
    run["mode"] = "dom" if "json_dom:mode dom" in marks else "text" if "json_dom:mode text" in marks else "?"
    run["steps"] = "".join(c for c, k in STEP_LETTERS if stage3.get(k) == "1") or "0"
    run["fallbacks"] = fallbacks
    run["types"] = types
    run["types_total"] = sum(ms for ms, _ in types.values())
    run["proof"] = f"mode={run['mode']} stage3={run['steps']} renderer={bench.get('renderer', '?')} pool_workers={bench.get('pool_workers', '?')}"
    return run


def rounds(variant_dir: Path) -> list[Path]:
    if not variant_dir.is_dir():
        return []
    return sorted((p for p in variant_dir.iterdir() if p.is_dir()), key=lambda p: int(p.name))


def cell(xs: list[float]) -> str:
    xs = [x for x in xs if not math.isnan(x)]
    if not xs:
        return "-"
    return f"{statistics.median(xs):.1f} [{min(xs):.1f}-{max(xs):.1f}]"


def summarize(load_dir: Path) -> bool:
    cpu = (load_dir / "cpu.txt").read_text().strip() if (load_dir / "cpu.txt").exists() else "?"
    print(f"### {load_dir.name}\n\n```\n{cpu}\n```\n")
    runs = {v: [read_run(p) for p in rounds(load_dir / v)] for v in VARIANTS}
    if not all(runs.values()) or any(r is None for rs in runs.values() for r in rs):
        done = {v: sum(r is not None for r in rs) for v, rs in runs.items()}
        print(f"incomplete, complete rounds {done}\n")
        return False
    ok = True
    for v, (mode, steps) in VARIANTS.items():
        print(f"- {v} round 1: {runs[v][0]['proof']}")
        for i, r in enumerate(runs[v], 1):
            if r["mode"] != mode or (steps is not None and r["steps"] != steps):
                print(f"  - PROOF FAILED round {i}: {r['proof']}")
                ok = False
    fallbacks = runs["dom-ab"][0]["fallbacks"]
    print(f"- dom-ab round 1: {len(fallbacks)} files read by the text parser")
    for f in fallbacks:
        print(f"  - {f}")
    keys = [*SPANS, "json_main_cpu", "types_total", *SCOPES, "maxrss_mb", *STATS]
    names = list(VARIANTS)
    n = len(runs["text"])
    pairs = list(zip(names[1:], names))
    print(f"\nms (MB, count) over {n} rounds: median [min-max]; a - b = median [range] of the paired differences "
          "of the same round\n")
    print("| measure | " + " | ".join(names) + " | " + " | ".join(f"{a} - {b}" for a, b in pairs) + " |")
    print("|" + " --- |" * (1 + len(names) + len(pairs)))
    for k in keys:
        cols = {v: [r[k] for r in runs[v]] for v in names}
        diffs = []
        for a, b in pairs:
            d = [x - y for x, y in zip(cols[a], cols[b]) if not (math.isnan(x) or math.isnan(y))]
            diffs.append(f"{statistics.median(d):+.1f} [{min(d):+.1f} to {max(d):+.1f}]" if d else "-")
        print(f"| {k} | " + " | ".join(cell(cols[v]) for v in names) + " | " + " | ".join(diffs) + " |")
    print()
    # Loader time per JSON type (DynamicDataLoader::load_object), the 25 largest in text mode.
    types = {t for v in VARIANTS for r in runs[v] for t in r["types"]}
    med = lambda v, t: statistics.median(r["types"].get(t, (0.0, 0))[0] for r in runs[v])
    top = sorted(types, key=lambda t: -med("text", t))[:25]
    print("| type (objects) | " + " | ".join(f"{v} ms" for v in names) + " |")
    print("|" + " --- |" * (len(names) + 1))
    for t in top:
        count = runs["text"][0]["types"].get(t, (0.0, 0))[1]
        print(f"| {t} ({count}) | " + " | ".join(f"{med(v, t):.1f}" for v in names) + " |")
    print()
    return ok


def main() -> None:
    ok = all([summarize(Path(d)) for d in sys.argv[1:]])
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
