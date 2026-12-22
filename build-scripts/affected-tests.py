#!/usr/bin/env python3
"""Name the tests that a change can reach, for a quick run before the whole suite.

A header reaches the test files that include it. A source file reaches the test files that use a function or variable
it defines, and with --depth N also those that get there through N - 1 other source files. When no test uses the
source file directly, the search goes on until it finds some. Data, scripts and build
files reach every test, so they are only reported. The whole suite stays the check before a merge.

Usage: build-scripts/affected-tests.py [--build DIR] [--base REV] [--depth N] [--run] [FILE...]
Build the tests first: the answer comes from the dependencies and symbols of the last build.
"""
import argparse
import collections
import concurrent.futures
import os
import pathlib
import re
import shlex
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TESTS = {"cata_test-mcp": "-mcp", "cata_test-mcp-messages": "-mcp-messages"}


def output(*command):
    return subprocess.run(command, cwd=ROOT, check=True, capture_output=True, text=True).stdout


def changed_files(base):
    """The files that differ from the point where this branch left BASE, also uncommitted and new ones."""
    start = output("git", "merge-base", base, "HEAD").strip()
    files = output("git", "diff", "--name-only", start).splitlines()
    return files + output("git", "ls-files", "--others", "--exclude-standard").splitlines()


def dependencies(build):
    """The files of this checkout that each object was built from."""
    objects, current = {}, None
    for line in output("ninja", "-C", str(build), "-t", "deps").splitlines():
        if line.startswith("    "):
            path = os.path.normpath(build / line.strip())
            if current is not None and path.startswith(f"{ROOT}/"):
                current.append(os.path.relpath(path, ROOT))
        elif match := re.match(r"(\S+\.o): #deps", line):
            current = objects.setdefault(match[1], [])
        else:
            current = None
    return objects


def symbols(build, objects):
    """The strong symbols that each object defines, and the ones it takes from elsewhere."""
    defined, used = collections.defaultdict(set), collections.defaultdict(set)

    def read(part):
        return output("nm", "--extern-only", "--format=posix", *(str(build / o) for o in part))

    names, parts = sorted(objects), os.cpu_count() or 1
    with concurrent.futures.ThreadPoolExecutor(parts) as pool:
        texts = list(pool.map(read, filter(None, (names[i::parts] for i in range(parts)))))
    for text in texts:
        current = None
        for line in text.splitlines():
            if line.endswith(".o:"):
                current = os.path.relpath(line[:-1], build)
            elif len(fields := line.split()) >= 2:
                if fields[1] in "TDBRS":
                    defined[current].add(fields[0])
                elif fields[1] == "U":
                    used[current].add(fields[0])
    return defined, used


def reach(objects, source, code, depth, read_symbols):
    """The test objects that the changed code reaches."""
    reached = {o for o, deps in objects.items() if o.startswith("tests/") and code.intersection(deps)}
    changed = [o for o in objects if source.get(o) in code and o not in reached]
    if not changed:
        return reached
    defined, used = read_symbols()
    for start in changed:
        wave, seen, level = {start}, {start}, 0
        # Code that no test uses directly, such as a Lua binding, is followed until some test gets there.
        while wave and (level < depth or not any(o.startswith("tests/") for o in seen)):
            names = set().union(*(defined[o] for o in wave))
            wave = {o for o in objects if o not in seen and used[o] & names}
            seen |= wave
            level += 1
        reached |= {o for o in seen if o.startswith("tests/")}
    return reached


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=pathlib.Path, default=ROOT / "out/build/linux-headless")
    parser.add_argument("--base", default="HEAD", help="compare with the merge base of this revision (default: HEAD)")
    parser.add_argument("--depth", type=int, default=1, help="how many source files a use may pass through")
    parser.add_argument("--run", action="store_true", help="run the tests instead of printing the commands")
    parser.add_argument("files", nargs="*", help="changed files (default: ask Git)")
    options = parser.parse_args()

    build = options.build.resolve()
    objects = dependencies(build)
    if not objects:
        sys.exit(f"{build} has no built objects")
    files = {os.path.relpath(os.path.abspath(f), ROOT) for f in options.files} or set(changed_files(options.base))
    # The first dependency of an object is its source file.
    source = {name: deps[0] for name, deps in objects.items() if deps}
    known = set().union(*objects.values())
    code = {f for f in files if f in known}
    ignored = {f for f in files if f.startswith(("docs/", ".github/")) or f.endswith(".md")}

    reached = reach(objects, source, code, options.depth, lambda: symbols(build, objects))

    status = 0
    for binary, own in TESTS.items():
        inputs = set(output("ninja", "-C", str(build), "-t", "inputs", f"tests/{binary}").splitlines())
        stems = sorted({pathlib.Path(source[o]).stem for o in reached & inputs if source.get(o, "").endswith("_test.cpp")})
        if not stems:
            continue
        command = [str(build / "tests" / binary), "--filenames-as-tags", ",".join(f"[#{s}]~[.]" for s in stems)]
        print(f"# {len(stems)} test files", flush=True)
        print(shlex.join(command), flush=True)
        if options.run:
            status |= subprocess.run(command, cwd=ROOT).returncode
    if rest := sorted(files - code - ignored):
        print(f"# {len(rest)} changed files can reach every test: {' '.join(rest[:10])}", file=sys.stderr)
    return min(status, 1)


if __name__ == "__main__":
    sys.exit(main())
