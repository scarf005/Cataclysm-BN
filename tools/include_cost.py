#!/usr/bin/env python3
"""Fail when more source files reach a costly header than tools/include_cost.txt allows.

A change of a header compiles every source file again that includes it, directly or through other headers.
Reads only the #include lines, so it needs no build.

usage: tools/include_cost.py            check the limits
       tools/include_cost.py --update   record the present counts (review the diff: a number that grew needs a reason)
       tools/include_cost.py --why src/mutation.h   show the headers that bring a header in, with their counts
"""

import argparse
import re
import sys
from collections import defaultdict
from os.path import normpath
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LIMITS = ROOT / "tools/include_cost.txt"
# A new test file or source file may use a header without a change of the limits.
SLACK = 1.05
INCLUDE = re.compile(r'^\s*#\s*include\s+["<]([^">]+)[">]', re.MULTILINE)
THIRD_PARTY = ("src/lua/", "src/sol/", "src/third-party/", "tests/catch/")


def read_includes() -> dict[str, set[str]]:
    """Map each file to the project files it includes."""
    files = {
        path.relative_to(ROOT).as_posix(): path
        for folder in ("src", "tests")
        for path in (ROOT / folder).rglob("*")
        if path.suffix in (".h", ".hpp", ".cpp")
    }
    files = {name: path for name, path in files.items() if not name.startswith(THIRD_PARTY)}
    graph = {}
    for name, path in files.items():
        found = set()
        for include in INCLUDE.findall(path.read_text(encoding="utf-8-sig")):
            beside = normpath(f"{Path(name).parent}/{include}")
            for candidate in (beside, f"src/{include}", f"tests/{include}"):
                if candidate in files:
                    found.add(candidate)
                    break
        graph[name] = found
    return graph


def count_sources(graph: dict[str, set[str]]) -> dict[str, int]:
    """Count the source files that reach each header."""
    counts = defaultdict(int)
    for source in graph:
        if not source.endswith(".cpp"):
            continue
        seen, todo = {source}, [source]
        while todo:
            for include in graph[todo.pop()] - seen:
                seen.add(include)
                todo.append(include)
        for header in seen - {source}:
            counts[header] += 1
    return counts


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--update", action="store_true")
    parser.add_argument("--why", metavar="HEADER")
    args = parser.parse_args()
    graph = read_includes()
    counts = count_sources(graph)
    if args.why:
        if args.why not in graph:
            parser.error(f"no such file: {args.why}")
        print(f"{counts[args.why]:5} source files reach {args.why}")
        users = [name for name, includes in graph.items() if args.why in includes]
        for name in sorted((name for name in users if not name.endswith(".cpp")), key=lambda name: -counts[name]):
            print(f"{counts[name]:5} through {name}")
        print(f"{sum(name.endswith('.cpp') for name in users):5} include it directly")
        return 0
    limits = dict(reversed(line.split()) for line in LIMITS.read_text().splitlines() if line)
    if args.update:
        LIMITS.write_text("".join(f"{counts[name]:4} {name}\n" for name in limits))
        return 0
    failed = False
    for name, limit in limits.items():
        if name not in graph:
            print(f"{name}: in {LIMITS.name}, but the file is gone")
            failed = True
        elif counts[name] > int(limit) * SLACK:
            print(f"{name}: {counts[name]} source files reach it, limit {limit}; see --why {name}")
            failed = True
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
