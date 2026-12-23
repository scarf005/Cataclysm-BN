#!/usr/bin/env python3
"""Name the tests that a change can reach, for a quick run before the whole suite.

A header reaches the test files that include it, or else those that its source files reach. A source file reaches the
test files that use a function or variable it defines, and with --depth N also those that get there through N - 1 other
source files. When no test file uses it directly, the search goes on until it finds some. Data, scripts and build files
reach every test, so they are only reported. The whole suite stays the check before a merge.

Usage: build-scripts/affected-tests.py [--build DIR] [--base REV] [--depth N] [--run] [FILE...]
Build the tests first: the answer comes from the dependencies and symbols of the last build.
Exit status 2 means that the selection is not enough: an incomplete build, a file the build does not know, code that
reaches no test here, or a change that can reach every test. Only a change of documents selects nothing and ends with 0.
"""
import argparse
import collections
import concurrent.futures
import functools
import os
import pathlib
import re
import shlex
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TESTS = ("cata_test-mcp", "cata_test-mcp-messages")


def output(*command):
    return subprocess.run(command, cwd=ROOT, check=True, capture_output=True, text=True).stdout


def changed_files(base):
    """The files that differ from the point where this branch left BASE, also uncommitted and new ones."""
    start = output("git", "merge-base", base, "HEAD").strip()
    files = output("git", "diff", "--name-only", start).splitlines()
    files += output("git", "ls-files", "--others", "--exclude-standard").splitlines()
    # What used deleted code had to change too. Deleted data still counts.
    return [f for f in files if (ROOT / f).exists() or not re.match(r"(src|tests)/.*\.(cpp|h|hpp)$", f)]


def dependencies(build):
    """The source of each object, followed by the other files of this checkout that it was built from."""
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
    # The helpers of a precompiled header (build-scripts/SharedPch.cmake) are no code of a program.
    objects = {o: deps for o, deps in objects.items() if deps and not re.search(r"-(pch|text)\.dir/", o)}
    for name, deps in objects.items():
        # A precompiled header comes before the source, so take the source from the name of the object.
        own = name.partition(".dir/")[2].removesuffix(".o")
        path = next((d for d in deps if d.endswith((".c", ".cpp")) and f"/{d}".endswith("/" + own.split("__/")[-1])), None)
        if path is None:
            sys.exit(f"cannot tell the source of {name}")
        deps.remove(path)
        deps.insert(0, path)
    return objects


def symbols(build, objects):
    """The symbols that each object defines, and the ones it takes from elsewhere."""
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
                # An explicit template instance is weak.
                if fields[1] in "TDBRSWV":
                    defined[current].add(fields[0])
                elif fields[1] == "U":
                    used[current].add(fields[0])
    return defined, used


def reach(objects, path, depth, read_symbols):
    """The objects of the test files that a changed file reaches."""
    users = {o for o, deps in objects.items() if path in deps}
    tests = {o for o in objects if o.endswith("_test.cpp.o")}
    if users & tests:
        return users & tests
    defined, used = read_symbols()
    wave, seen, level = users, set(users), 0
    # Code that no test uses directly, such as a Lua binding, is followed until some test gets there.
    while wave and (level < depth or not seen & tests):
        names = set().union(*(defined[o] for o in wave))
        wave = {o for o in objects if o not in seen and used[o] & names}
        seen |= wave
        level += 1
    return seen & tests


def count_cases(binary, *tests):
    """The number of visible cases, all or those of the given filter. Listing starts no game."""
    # Catch2 returns the number of cases as the exit status.
    listed = subprocess.run([binary, "--list-test-names-only", "--filenames-as-tags", *(tests or ["~[.]"])], cwd=ROOT,
                            capture_output=True, text=True)
    if not listed.stdout.strip() and listed.stderr.strip():
        sys.exit(f"{binary} cannot list its cases: {listed.stderr.strip()}")
    return sum(1 for line in listed.stdout.splitlines() if line.strip())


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
    source = {name: deps[0] for name, deps in objects.items()}
    known = set().union(*objects.values())
    code = {f for f in files if f in known}
    ignored = {f for f in files if f.startswith(("docs/", ".github/")) or f.endswith(".md")}
    unknown = {f for f in files - code - ignored if re.match(r"(src|tests)/.*\.(cpp|h|hpp)$", f)}
    inputs = {b: {i for i in output("ninja", "-C", str(build), "-t", "inputs", f"tests/{b}").splitlines()
                  if i.endswith(".cpp.o") and not re.search(r"-(pch|text)\.dir/", i)} for b in TESTS}
    if missing := sorted(set().union(*inputs.values()) - objects.keys()):
        sys.exit(incomplete(f"{len(missing)} objects of the tests are not built, such as {missing[0]}"))
    if unknown:
        sys.exit(incomplete(f"the build does not use {', '.join(sorted(unknown)[:10])}"))

    read_symbols = functools.cache(lambda: symbols(build, objects))
    found = {f: reach(objects, f, options.depth, read_symbols) for f in sorted(code)}
    reached = set().union(*found.values())

    status = selected = 0
    for binary in TESTS:
        tests = {source[o] for o in inputs[binary] if source[o].endswith("_test.cpp")}
        chosen = {source[o] for o in reached & inputs[binary]} & tests
        if not chosen:
            print(f"# {binary}: 0 of {len(tests)} test files")
            continue
        program = str(build / "tests" / binary)
        if not os.access(program, os.X_OK):
            sys.exit(incomplete(f"{program} is not built"))
        tags = ",".join(f"[#{s}]~[.]" for s in sorted({pathlib.Path(c).stem for c in chosen}))
        cases = count_cases(program, tags)
        print(f"# {binary}: {len(chosen)} of {len(tests)} test files, {cases} of {count_cases(program)} cases")
        if not cases:
            sys.exit(incomplete(f"{program} has no case of {', '.join(sorted(chosen)[:10])}"))
        selected += cases
        command = [program, "--filenames-as-tags", tags]
        print(shlex.join(command), flush=True)
        if options.run:
            status |= subprocess.run(command, cwd=ROOT).returncode != 0
    if lost := [f for f, tests in found.items() if not tests]:
        print(f"no test reaches {' '.join(lost[:10])}, so run the whole suite", file=sys.stderr)
        status = status or 2
    if rest := sorted(files - code - ignored):
        print(f"{len(rest)} changed files can reach every test, so run the whole suite: {' '.join(rest[:10])}",
              file=sys.stderr)
        return status or 2
    if not selected and not lost:
        print(f"# no code changed: {', '.join(sorted(files)[:10]) or 'no file'}")
    return int(status)


def incomplete(reason):
    print(f"cannot select tests: {reason}. Build them first: just build mcp --tests", file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main())
