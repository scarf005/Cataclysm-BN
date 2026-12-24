#!/usr/bin/env python3
"""Find names that Lua gets twice, where the second one silently replaces the first.

1. Two C++ files bind the same member of a type or a library.
2. A Lua method on an engine type has the name of a binding, also of one on a base type.
3. Two Lua files define the same method on an engine type.

The bound names of 2 come from lua_annotations.lua, which the build of the game writes.
"""

import collections
import pathlib
import re
import subprocess
import sys

TYPE = r"[\w:]+"
REGISTRATION = re.compile(
    rf"""^\s*\#define\ UT_CLASS\ (?P<define>{TYPE})
      | new_usertype<\s*(?P<new_type>{TYPE})
      | usertype<\s*(?P<type>{TYPE})\s*>\s*(?:&|>\s*\()
      | begin_lib\(\s*\w+,\s*(?P<library>"\w+"|\w+)
      | (?P<gapi>userlib\s*&)
      | set_fx\(\s*(?P<target>\w+),\s*"(?P<member>\w+)"
      | SET_FX(?:_T|_N_T|_N)?\(\s*(?P<function>\w+)(?:,\s*"(?P<function_name>\w+)")?
      | SET_MEMB(?:_RO|_N_RO|_N)?\(\s*(?P<field>\w+)(?:,\s*"(?P<field_name>\w+)")?""",
    re.MULTILINE | re.VERBOSE,
)
LUA_METHOD = re.compile(
    r"^\s*function ([A-Z]\w*)[:.](\w+)\(|^\s*([A-Z]\w*)\.(\w+)\s*=\s*function", re.MULTILINE
)


def tracked(*patterns: str) -> list[pathlib.Path]:
    names = subprocess.run(
        ["git", "ls-files", "--", *patterns], capture_output=True, text=True, check=True
    ).stdout
    return [pathlib.Path(name) for name in names.splitlines() if pathlib.Path(name).exists()]


def place(path: pathlib.Path, text: str, offset: int) -> str:
    return f"{path}:{text.count(chr(10), 0, offset) + 1}"


def bindings(path: pathlib.Path) -> list[tuple[tuple[str, str], str]]:
    """The owner and the name of each member that a file binds, with its place."""
    text = path.read_text()
    owner = library = f"unknown in {path}"
    found = []
    for match in REGISTRATION.finditer(text):
        at = place(path, text, match.start())
        part = match.groupdict()
        if named := part["define"] or part["type"] or part["new_type"]:
            if named != "UT_CLASS":
                owner = named.split("::")[-1]
        elif part["library"]:
            literal = part["library"].startswith('"')
            library = f"library {part['library']}" if literal else f"library at {at}"
        elif part["gapi"]:
            library = 'library "gapi"'
        else:
            member = next(
                part[key]
                for key in ("member", "function_name", "function", "field_name", "field")
                if part[key]
            )
            in_library = (part["target"] or "").startswith("lib")
            found.append(((library if in_library else owner, member), at))
    return found


def annotated(text: str) -> tuple[dict[str, list[str]], set[tuple[str, str]]]:
    """The base types of each type, and the members that C++ gives to it."""
    bases: dict[str, list[str]] = {}
    members = {
        (match[1], match[2]) for match in re.finditer(r"(?m)^function (\w+)[.:](\w+)\(", text)
    }
    for match in re.finditer(r"(?m)^---@class (\w+)([^\n]*)\n((?:---[^\n]*\n)*)", text):
        bases[match[1]] = re.findall(r"\w+", match[2].partition(":")[2])
        members |= {(match[1], name) for name in re.findall(r"(?m)^---@field (\w+)", match[3])}
    return bases, members


def ancestry(name: str, bases: dict[str, list[str]]) -> list[str]:
    line = [name]
    for known in line:
        line += [base for base in bases.get(known, []) if base not in line]
    return line


def main() -> int:
    annotations = pathlib.Path("lua_annotations.lua")
    if not annotations.exists():
        print("lua_annotations.lua is missing: it has the names that C++ gives to Lua.", file=sys.stderr)
        print("Build the game, or run its program with: --lua-types lua_annotations.lua", file=sys.stderr)
        return 1
    clashes = []

    bound = collections.defaultdict(list)
    for path in tracked("src/*.cpp", "src/**/*.cpp"):
        if "catalua" in str(path):
            for key, at in bindings(path):
                bound[key].append(at)
    clashes += [
        f"{owner}: C++ binds `{name}` twice: {', '.join(places)}"
        for (owner, name), places in bound.items()
        if len(places) > 1
    ]

    bases, members = annotated(annotations.read_text())
    methods: dict[tuple[str, str], str] = {}
    for path in tracked("data/*.lua", "data/**/*.lua"):
        text = path.read_text()
        for match in LUA_METHOD.finditer(text):
            owner, name = match[1] or match[3], match[2] or match[4]
            if owner not in bases:
                continue
            at = place(path, text, match.start())
            clashes += [
                f"{owner}: `{name}` at {at} replaces the binding of {base}"
                for base in ancestry(owner, bases)
                if (base, name) in members
            ]
            if first := methods.get((owner, name)):
                clashes.append(f"{owner}: `{name}` is defined twice: {first}, {at}")
            methods.setdefault((owner, name), at)

    print("\n".join(clashes) or f"{len(bound)} bindings and {len(methods)} Lua methods, no clash")
    return 1 if clashes else 0


if __name__ == "__main__":
    sys.exit(main())
