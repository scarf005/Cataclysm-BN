"""Benchmark only: the ThreadSanitizer reports of the game data load.

Reads the TSAN logs <dir>/<variant>/tsan.* (TSAN_OPTIONS log_path) of each variant given. Groups the reports by
their SUMMARY line, prints how often each one occurs per variant and the full first report of each. A report
involves the work on pool workers when a stack of it has a frame of the code that runs there. Exits with 1 when
such a report occurs or a log of a variant is missing.

Usage: bench-finalize-workers-tsan.py <dir> <variant>...
"""

import re
import sys
from collections import Counter
from pathlib import Path

MOVED = ("vehicle_prototype::finalize", "recipe_dictionary::finalize", "recipe::finalize",
         "Item_factory::finalize", "parse_json_dom", "json_dom_prefetch", "tileset_loader::load_base",
         "tileset_loading::start_ahead")


def reports(variant_dir: Path) -> list[tuple[str, str]]:
    found = []
    for log in sorted(variant_dir.glob("tsan.*")):
        text = log.read_text(errors="replace")
        for block in re.findall(r"WARNING: ThreadSanitizer:.*?\nSUMMARY: ThreadSanitizer: [^\n]*", text, re.S):
            summary = re.sub(r"0x[0-9a-f]+", "ADDR", block.splitlines()[-1])
            found.append((summary, block))
    return found


def main() -> int:
    root = Path(sys.argv[1])
    ok = True
    first = {}
    counts = {}
    for variant in sys.argv[2:]:
        if not any((root / variant).glob("tsan.*")) and not (root / variant / "ran").exists():
            print(f"{variant}: no run")
            ok = False
        found = reports(root / variant)
        counts[variant] = Counter(s for s, _ in found)
        for s, block in found:
            first.setdefault(s, block)
        print(f"{variant}: {len(found)} reports, {len(counts[variant])} distinct")
    print()
    for s in sorted(first):
        moved = [m for m in MOVED if m in first[s]]
        if moved:
            ok = False
        per = " ".join(f"{v}={counts[v][s]}" for v in counts)
        print(f"{'MOVED ' + ','.join(moved) if moved else 'other'}: {per}: {s}")
    for s in sorted(first):
        print(f"\n===== {s}\n{first[s]}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
