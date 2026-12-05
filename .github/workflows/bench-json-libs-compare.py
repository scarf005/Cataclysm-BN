"""Prototype: checks that cata_test prints the same messages with every CATA_JSON_INDEX variant.

Usage: bench-json-libs-compare.py load|err|err-base <dir>
err-base compares the binaries from before the index (err-*-base.log) with variant off.
Times, per-run directory names and backtrace frames are dropped before comparing.
"""

import difflib
import re
import sys
from pathlib import Path

VARIANTS = ["off", "scan", "yyjson", "simdjson"]


def normalized(path: Path) -> list[str]:
    lines = []
    for line in path.read_text(errors="replace").splitlines():
        line = re.sub(r"^\d\d:\d\d:\d\d\.\d{3,4} ", "", line)
        line = re.sub(r"\b(load|err|json)-([a-z0-9-]+)/", "DIR/", line)
        line = re.sub(r"\d+(\.\d+)? ?(ms|s|seconds)\b", "T", line)
        line = re.sub(r"^(Starting the actual test|Ended test) at .*", r"\1 at T", line)
        # Source lines of the reporting function move between the binaries.
        line = re.sub(r"(/src/[\w/]+\.(cpp|h)):\d+", r"\1:N", line)
        if re.match(r"\s+0x[0-9a-f]+\s", line):
            continue
        lines.append(line)
    return lines


def same(reference: Path, other: Path) -> bool:
    a, b = normalized(reference), normalized(other)
    if a == b:
        return True
    print(f"messages differ: {reference} vs {other}")
    for line in list(difflib.unified_diff(a, b, lineterm="", n=0))[:20]:
        print("   ", line)
    return False


def main() -> int:
    kind, root = sys.argv[1], Path(sys.argv[2])
    if kind == "load":
        pairs = [(root / "load-off/load-1.log", log) for log in sorted(root.glob("load-*/load-*.log"))]
    else:
        others = ["base"] if kind == "err-base" else VARIANTS[1:]
        pairs = [(root / f"err-{m}-off.log", root / f"err-{m}-{v}.log")
                 for m in ("zz_json_err_member", "zz_json_err_type") for v in others]
    results = [same(a, b) for a, b in pairs]
    print(f"{sum(results)} of {len(results)} outputs match")
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
