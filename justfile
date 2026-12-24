set shell := ["bash", "-eu", "-o", "pipefail", "-c"]

# The options of the shipped engine, so that both share ccache.
preset := if os() == "macos" { "osx-arm-headless" } else { "linux-headless" }

default:
    @just --list

# Build the headless engine, or its tests with --tests: just build [--tests] [--no-sound] [--count].
[positional-arguments]
build *args:
    #!/usr/bin/env bash
    set -euo pipefail
    sound=ON tests=false count=false preset={{preset}}
    for arg in "$@"; do
        case $arg in
            mcp) ;;
            --tests) tests=true ;;
            --no-sound) sound=OFF ;;
            # Say how many steps the build has, and do not start it.
            --count) count=true ;;
            # For just run and just test: reuse the sound setting of the last build to avoid a full rebuild.
            --keep-sound) sound=keep ;;
            *) echo "usage: just build [--tests] [--no-sound] [--count]" >&2; exit 2 ;;
        esac
    done
    targets=cataclysm-bn-mcp
    if $tests; then targets="cata_test-mcp cata_test-mcp-messages"; fi
    dir=out/build/$preset
    # Drop ccache masquerade dirs so clang resolves to one path in every shell. The preset's ccache launcher still
    # wraps the compiler.
    PATH=$(tr : '\n' <<<"$PATH" | sed '\#/ccache$#d' | paste -sd: -)
    cache=$dir/CMakeCache.txt
    if [[ $sound == keep ]]; then
        cached=$( (sed -n 's/^SOUND:BOOL=//p' "$cache" 2>/dev/null || true) | tr a-z A-Z)
        [[ $cached =~ ^(OFF|FALSE|NO|N|0)$ ]] && sound=OFF || sound=ON
    fi
    configure() { cmake --preset "$preset" -B "$dir" -DSOUND="$sound" > /dev/null; }
    configure
    # When the compiler path changes, CMake deletes the cache and configures without the preset values.
    [[ -f $cache && $(< "$cache") == *MCP:BOOL=ON* ]] || configure
    # A small build that shares the job pool of the machine with a large one gets one job. Give it four of its own.
    # CMake checks its globs in every build, so count the steps without the rules that write build.ninja.
    sed '/^build .*build\.ninja/,/^$/d' "$dir/build.ninja" > "$dir/plan.ninja"
    steps=$(ninja -C "$dir" -f plan.ninja -n $targets | sed -n '$s,^\[[0-9]*/\([0-9]*\)\].*,\1,p' || true)
    if $count; then echo "${steps:-0} steps"; exit; fi
    jobs=()
    if [[ ${MAKEFLAGS:-} == *jobserver* && ${steps:-0} -le 60 ]]; then unset MAKEFLAGS; jobs=(-j 4); fi
    cmake --build "$dir" "${jobs[@]}" --target $targets
    echo "binaries: $dir/$($tests && echo tests || echo src)"

# Build and run this checkout's headless engine: just run [game args...].
[positional-arguments]
run *args:
    #!/usr/bin/env bash
    set -euo pipefail
    [[ ${1:-} != mcp ]] || shift
    {{ quote(just_executable()) }} build --keep-sound
    dir=out/build/{{preset}}
    exec "$dir/src/cataclysm-bn-mcp" "$@"

# Build and run this checkout's tests off-screen: just test [Catch2 args...].
[positional-arguments]
test *args:
    #!/usr/bin/env bash
    set -euo pipefail
    [[ ${1:-} != mcp ]] || shift
    {{ quote(just_executable()) }} build --tests --keep-sound
    dir=out/build/{{preset}}
    # Use the GPU when the PC has one, else the CPU. Set CATA_TEST_COMPUTE_ACCELERATION to choose a backend.
    export CATA_TEST_COMPUTE_ACCELERATION=${CATA_TEST_COMPUTE_ACCELERATION:-auto}
    exec env -u SDL_VIDEODRIVER SDL_VIDEO_DRIVER=offscreen "$dir/tests/cata_test-mcp" -w NoTests "$@"

# Format the staged files, every file (--all) or the given files.
fmt *ARGS:
    build-scripts/fmt.sh {{ARGS}}

fmt-return *PATHS:
    build-scripts/format-trailing-return.sh {{PATHS}}

# Use `auto` for declarations whose type the initializer already names.
fmt-auto *PATHS:
    TIDY_CHECK=modernize-use-auto build-scripts/format-trailing-return.sh {{PATHS}}

# Serve the docs site at http://localhost:3000 and rebuild on change. Needs mdbook.
docs:
    build-scripts/fetch-highlight-js.sh
    mdbook serve docs

lint: lint-json lint-dialogue lint-includes

lint-json:
    build-scripts/lint-json.sh

lint-dialogue:
    tools/dialogue_validator.py data/json/npcs/* data/json/npcs/*/* data/json/npcs/*/*/*

# Fail when more source files reach a costly header than recorded: just lint-includes [--why HEADER|--update].
lint-includes *args:
    tools/include_cost.py {{ args }}

hooks-setup:
    prek install

# Download loading screen images into data/.
loading-screens:
    build-scripts/fetch-loading-screens.sh

# Turn an asciinema recording into a PR capture: just term-capture render|frames|encode ...
[positional-arguments, no-cd]
term-capture *args:
    uv run {{ quote(justfile_directory() / "scripts/term_capture.py") }} "$@"

# Download the latest .po files from Transifex (needs `tx` and TX_TOKEN): just pull-po [LANG,...].
pull-po *LANGS:
    tx pull --force {{ if LANGS == '' { '--all' } else { '--languages ' + replace(LANGS, ' ', ',') } }}

check: lint
