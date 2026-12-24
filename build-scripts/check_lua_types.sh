#!/usr/bin/env bash
# Type-check the Lua of the game and its mods, as CI does.
set -euo pipefail

if ! command -v emmylua_check > /dev/null; then
    echo "emmylua_check is missing. Install it with: cargo install emmylua_check" >&2
    exit 1
fi
if [[ ! -f lua_annotations.lua ]]; then
    echo "lua_annotations.lua is missing: it has the types of the functions that C++ gives to Lua." >&2
    echo "Build the game, or run its program with: --lua-types lua_annotations.lua" >&2
    exit 1
fi
if ! output="$(NO_COLOR=1 emmylua_check . 2>&1 | sed "s/\x1b\[[0-9;]*m//g")"; then
    # Each error, and the lines of code under it. Warnings and hints do not fail the check.
    awk -v RS= -v ORS='\n\n' '/(^|\n)error: / { print; getline; print }' <<< "$output"
    echo "If a new binding is reported as unknown, build the game to refresh lua_annotations.lua." >&2
    exit 1
fi
