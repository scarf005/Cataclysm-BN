"""Prototype: medians of the load traces of every CATA_JSON_INDEX variant (load-<variant>/trace-<round>.tsv).

Usage: bench-json-libs-summary.py <dir> <variant>...
"""

import statistics
import sys
from pathlib import Path

PHASES = ("lua_preload_done", "json_read_done", "finalize_done", "check_done")
OUTCOMES = ("hits", "not_found", "unindexed_memory", "unindexed_other")


def read_trace(path: Path) -> tuple[list[dict], dict]:
    scopes, marks = [], {}
    for line in path.read_text().splitlines():
        parts = line.split("\t")
        if len(parts) < 6:
            continue
        tid, _, start, wall, cpu, name = parts[:6]
        if name.startswith("MARK "):
            marks.setdefault(name[5:].split(" ")[0], {"start": int(start), "text": name})
            continue
        extra = {k: int(v) for k, v in (p.split("=") for p in parts[6:])}
        scopes.append({"tid": tid, "start": int(start), "wall": int(wall), "cpu": int(cpu), "name": name, **extra})
    return scopes, marks


def measure(path: Path) -> dict:
    scopes, marks = read_trace(path)
    span = lambda a, b: (marks[b]["start"] - marks[a]["start"]) / 1e6
    named = lambda n: [s for s in scopes if s["name"] == n]
    total = lambda n, k: sum(s.get(k, 0) for s in named(n))
    builds = named("json_index:build")
    counts = {p: {kv.split("=")[0]: int(kv.split("=")[1]) for kv in marks["json_index:" + p]["text"].split()[2:]}
              for p in PHASES}
    delta = lambda a, b: {k: counts[b][k] - counts[a][k] for k in OUTCOMES}
    loop = "mapgen:setup_worker_loop"
    return {
        "read": span("packs:lua_preload_done", "packs:json_read_done"),
        "wait": total("json_index:wait", "wall") / 1e6,
        "build_wall": (max(s["start"] + s["wall"] for s in builds) - min(s["start"] for s in builds)) / 1e6
        if builds else 0.0,
        "build_cpu": total("json_index:build", "cpu") / 1e6,
        "drop": total("json_index:drop", "wall") / 1e6,
        "finalize": total("finalize_loaded_data", "wall") / 1e6,
        "mapgen": total("mapgen:setup_json_mapgens_in_parallel", "wall") / 1e6,
        "loop_wall": total(loop, "wall") / 1e6,
        "loop_cpu": total(loop, "cpu") / 1e6,
        "loop_waits": total(loop, "waits"),
        "loop_preempts": total(loop, "preempts"),
        "loop_faults": total(loop, "minor_faults"),
        "total": total("load_and_finalize_packs", "wall") / 1e6,
        "read_counts": delta("lua_preload_done", "json_read_done"),
        "finalize_counts": delta("json_read_done", "finalize_done"),
        "check_counts": delta("finalize_done", "check_done"),
        "workers": counts["json_read_done"]["pool_workers"],
        "threads": counts["json_read_done"]["hardware_threads"],
    }


def main() -> None:
    root, variants = Path(sys.argv[1]), sys.argv[2:]
    runs = {v: [measure(root / f"load-{v}/trace-{r}.tsv") for r in range(1, 6)] for v in variants}
    med = lambda v, k: statistics.median(x[k] for x in runs[v])
    spread = lambda v, k: (max(x[k] for x in runs[v]) - min(x[k] for x in runs[v])) / max(med(v, k), 1e-9) * 100
    base = variants[0]
    print(f"hardware threads {runs[base][0]['threads']}, pool workers {runs[base][0]['workers']}, medians of 5 runs\n")
    print("| variant | JSON read (main) ms | max-min | vs off | wait for index ms | index build wall ms "
          "| index build worker CPU ms | finalize_loaded_data ms | total load ms | max-min | vs off |")
    print("| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |")
    for v in variants:
        print(f"| {v} | {med(v, 'read'):.0f} | {spread(v, 'read'):.1f}% | {med(v, 'read') - med(base, 'read'):+.0f} "
              f"| {med(v, 'wait'):.0f} | {med(v, 'build_wall'):.0f} | {med(v, 'build_cpu'):.0f} "
              f"| {med(v, 'finalize'):.0f} | {med(v, 'total'):.0f} | {spread(v, 'total'):.1f}% "
              f"| {med(v, 'total') - med(base, 'total'):+.0f} |")
    print("\nMapgen setup in finalization (summed over the threads that run it)\n")
    print("| variant | index drop ms | setup_json_mapgens_in_parallel ms | worker loops wall ms | CPU ms "
          "| voluntary switches | involuntary switches | minor faults |")
    print("| --- | --- | --- | --- | --- | --- | --- | --- |")
    for v in variants:
        print(f"| {v} | {med(v, 'drop'):.0f} | {med(v, 'mapgen'):.0f} | {med(v, 'loop_wall'):.0f} | {med(v, 'loop_cpu'):.0f} "
              f"| {med(v, 'loop_waits'):.0f} | {med(v, 'loop_preempts'):.0f} | {med(v, 'loop_faults'):.0f} |")
    print("\nJsonObject constructions (round 1; max-min of hits over the 5 rounds in the last column)\n")
    print("| variant | phase | hits | not in index | memory stream without index | other stream | hit rate "
          "| max-min of hits |")
    print("| --- | --- | --- | --- | --- | --- | --- | --- |")
    for v in variants:
        for phase in ("read_counts", "finalize_counts", "check_counts"):
            c = runs[v][0][phase]
            hits = [x[phase]["hits"] for x in runs[v]]
            print(f"| {v} | {phase.split('_')[0]} | {c['hits']} | {c['not_found']} | {c['unindexed_memory']} "
                  f"| {c['unindexed_other']} | {c['hits'] / max(sum(c.values()), 1) * 100:.1f}% "
                  f"| {max(hits) - min(hits)} |")


if __name__ == "__main__":
    main()
