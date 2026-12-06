"""Prototype: checks that cata_test prints the same data errors with JSON read as a DOM and as text.

Usage: bench-json-dom-compare.py <dir> <mod>...
Compares every <dir>/err-<mod>-<variant>.log (dom, dom-s2, ...) with <dir>/err-<mod>-text.log for each mod.
Times, per-run directory names and backtrace frames are dropped before comparing.
"""

import difflib
import re
import sys
from pathlib import Path


def normalized(path: Path) -> list[str]:
    lines = []
    for line in path.read_text(errors="replace").splitlines():
        line = re.sub(r"^\d\d:\d\d:\d\d\.\d{3,4} ", "", line)
        line = re.sub(r"\berr-[\w-]+/", "DIR/", line)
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
        text = normalized(root / f"err-{mod}-text.log")
        variants = sorted(p for p in root.glob(f"err-{mod}-*.log") if p.name != f"err-{mod}-text.log")
        if not variants:
            print(f"{mod}: no DOM logs")
            ok = False
        for path in variants:
            variant = path.name[len(f"err-{mod}-"):-len(".log")]
            dom = normalized(path)
            if text == dom:
                print(f"{mod} {variant}: same output as text ({len(text)} lines)")
                continue
            ok = False
            print(f"{mod} {variant}: output differs, text vs {variant}")
            for line in list(difflib.unified_diff(text, dom, lineterm="", n=1))[:40]:
                print("   ", line)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
