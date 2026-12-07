"""Benchmark only: checks that cata_test prints the same data errors in the base and the head.

Usage: bench-finalize-workers-errors.py <dir> <mod>...
Compares <dir>/err-<mod>-head.log with <dir>/err-<mod>-base.log for each mod, in any line order. Times, per-run
directory names, source line numbers, function signatures and backtrace frames are dropped before comparing.
"""

import difflib
import re
import sys
from pathlib import Path


def normalized(path: Path) -> list[str]:
    lines = []
    for line in path.read_text(errors="replace").splitlines():
        line = re.sub(r"^\d\d:\d\d:\d\d\.\d{3,4} ", "", line)
        line = re.sub(r"\berr-(base|head)/", "DIR/", line)
        line = re.sub(r"(\.(cpp|h)):\d+ \[[^]]*\]", r"\1", line)
        line = re.sub(r"\d+(\.\d+)? ?(ms|s|seconds)\b", "T", line)
        line = re.sub(r"^(Starting the actual test|Ended test) at .*", r"\1 at T", line)
        if re.match(r"\s+0x[0-9a-f]+\s", line) or "Randomness seeded" in line:
            continue
        lines.append(line)
    return lines


def main() -> int:
    root = Path(sys.argv[1])
    ok = True
    for mod in sys.argv[2:]:
        base = normalized(root / f"err-{mod}-base.log")
        head = normalized(root / f"err-{mod}-head.log")
        if base == head:
            print(f"{mod}: same output ({len(base)} lines)")
            continue
        # Accept the same lines in another order: the order of the errors from steps on pool workers
        # changes between runs.
        if sorted(base) == sorted(head):
            print(f"{mod}: same lines in another order ({len(base)} lines)")
            continue
        ok = False
        print(f"{mod}: output differs, base vs head")
        for line in list(difflib.unified_diff(base, head, lineterm="", n=1))[:40]:
            print("   ", line)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
