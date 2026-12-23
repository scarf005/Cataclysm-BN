#!/usr/bin/env python3
"""Check that changed C++ files include every standard header they use.

The build of the headless engine puts the standard headers in front of each source (build-scripts/SharedPch.cmake), so
a missing include stays hidden there and breaks the builds that do not. This compiles without the precompiled header,
only for errors: the changed sources, and for a changed header one source that includes it, or all with --all.

Usage: build-scripts/check-includes.py [--build DIR] [--base REV] [--all] [--jobs N] [FILE...]
"""
import argparse
import concurrent.futures
import importlib.util
import json
import os
import pathlib
import re
import shlex
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location("affected_tests", ROOT / "build-scripts/affected-tests.py")
affected = importlib.util.module_from_spec(spec)
spec.loader.exec_module(affected)


def check(entry):
    """The errors of one source without the precompiled header."""
    command = shlex.split(entry["command"])
    if "-include-pch" in command:
        at = command.index("-include-pch")
        del command[at:at + 2]
    at = command.index("-o")
    del command[at:at + 2]
    # The commands of CMake name the compiler after the launcher.
    compiler = next(i for i, word in enumerate(command) if re.search(r"(clang|gcc|[cg]\+\+)$", word))
    done = subprocess.run([*command[compiler:], "-fsyntax-only", "-w"], cwd=entry["directory"], capture_output=True,
                          text=True)
    return done.returncode, done.stderr


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=pathlib.Path, default=ROOT / "out/build/linux-headless")
    parser.add_argument("--base", default="HEAD", help="compare with the merge base of this revision (default: HEAD)")
    parser.add_argument("--all", action="store_true", help="check every source that includes a changed header")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("files", nargs="*", help="changed files (default: ask Git)")
    options = parser.parse_args()

    build = options.build.resolve()
    files = {os.path.relpath(os.path.abspath(f), ROOT) for f in options.files} or \
        set(affected.changed_files(options.base))
    commands = {}
    for entry in json.loads((build / "compile_commands.json").read_text()):
        if entry["file"].endswith(".cpp"):
            commands.setdefault(os.path.relpath(entry["file"], ROOT), entry)
    chosen = files & commands.keys()
    headers = {f for f in files if f.endswith((".h", ".hpp"))}
    unchecked = {f for f in files - chosen if re.match(r"(src|tests)/.*\.(cpp|h|hpp)$", f)}
    for deps in sorted(affected.dependencies(build).values(), key=len):
        if deps and deps[0] in commands and (found := headers.intersection(deps)):
            chosen.add(deps[0])
            unchecked -= found
            if not options.all:
                headers -= found

    failed = 0
    with concurrent.futures.ThreadPoolExecutor(options.jobs) as pool:
        for name, (code, errors) in zip(sorted(chosen), pool.map(check, (commands[f] for f in sorted(chosen)))):
            if code:
                failed += 1
                print(f"== {name}\n{errors}", flush=True)
    print(f"{len(chosen)} sources checked, {failed} with errors")
    if unchecked:
        print(f"not checked, as {build.name} does not build them: {' '.join(sorted(unchecked))}", file=sys.stderr)
        if not chosen:
            return 2
    return min(failed, 1)


if __name__ == "__main__":
    sys.exit(main())
