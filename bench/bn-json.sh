#!/usr/bin/env bash
# Compares tools/format/json_formatter with the bn-json dprint plugin on data/**/*.json.
# 1. Checks that both write the same bytes, for the files as committed and for minified copies.
# 2. Times both on each input set, in interleaved rounds, and prints one RESULT line per run.
# Usage: bench/bn-json.sh <json_formatter> <plugin.wasm> <rounds...>
set -euo pipefail

jf=$(realpath "$1")
wasm=$(realpath "$2")
shift 2
rounds=("$@")
work=$(mktemp -d)
runner=${RUNNER_ID:-local}

# Input sets: "orig" is data as committed (already formatted), "min" is every file minified by jq.
while IFS= read -r -d '' f; do
    mkdir -p "$work/orig/${f%/*}" "$work/min/${f%/*}"
    cp "$f" "$work/orig/$f"
    jq -c . "$f" > "$work/min/$f"
done < <(find data -name '*.json' -not -path 'data/names/*' -print0)
echo "files=$(find "$work/orig" -name '*.json' | wc -l)"

n=0
# Copies an input set to a new directory and prints its path.
fresh() {
    n=$((n + 1))
    cp -r "$work/$1" "$work/run$n"
    printf '{ "includes": ["data/**/*.json"], "plugins": ["%s"] }\n' "$wasm" > "$work/run$n/dprint.json"
    echo "$work/run$n"
}

# The loop of build-scripts/format-json.sh: one process per file. Exit 1 means the file was rewritten.
jf_seq() {
    local f rc
    while IFS= read -r -d '' f; do
        rc=0
        "$jf" "$f" > /dev/null || rc=$?
        if ((rc > 1)); then
            echo "json_formatter failed on $f" >&2
            return 1
        fi
    done < <(find data -name '*.json' -print0)
}
jf_par() { find data -name '*.json' -print0 | xargs -0 -n 1 -P "$(nproc)" "$jf" > /dev/null || true; }
dprint_all() { dprint fmt --incremental=false > /dev/null; }
dprint_1t() { DPRINT_MAX_THREADS=1 dprint fmt --incremental=false > /dev/null; }

# Prints "real user sys" in seconds for one run of $2 inside directory $1.
measure() {
    local TIMEFORMAT='%3R %3U %3S'
    { time { (cd "$1" && "$2") 2>&3; }; } 3>&2 2>&1
}

for set in orig min; do
    a=$(fresh "$set")
    b=$(fresh "$set")
    (cd "$a" && jf_seq)
    (cd "$b" && dprint_all)
    if ! diff -r -x dprint.json "$a/data" "$b/data" > "$work/diff-$set.txt"; then
        echo "MISMATCH set=$set files=$(grep -c '^diff ' "$work/diff-$set.txt")"
        head -50 "$work/diff-$set.txt"
        exit 1
    fi
    echo "IDENTICAL set=$set"
done

# The first dprint run compiles the plugin; time that once with an empty cache.
export DPRINT_CACHE_DIR="$work/dprint-cache"
echo "RESULT runner=$runner round=0 set=orig variant=dprint_cold $(measure "$(fresh orig)" dprint_all)"

variants=(jf_seq jf_par dprint_all dprint_1t)
for r in "${rounds[@]}"; do
    for set in orig min; do
        # Rotate the order each round so that drift on the runner spreads over all variants.
        for i in "${!variants[@]}"; do
            v=${variants[$(((i + r) % ${#variants[@]}))]}
            echo "RESULT runner=$runner round=$r set=$set variant=$v $(measure "$(fresh "$set")" "$v")"
        done
    done
done
