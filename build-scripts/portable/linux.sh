#!/usr/bin/env bash
# Build the native test binaries and packages in the same workspace.
set -euo pipefail
tests=${1:?expected ON or OFF}
cmake --preset ci -DCATA_FORMAT_TARGETS=OFF -DUSE_PREFIX_DATA_DIR=OFF -DRELEASE=ON \
    -DTESTS="$tests" -DLUA_DOCS_ON_BUILD=OFF -DCMAKE_CXX_SCAN_FOR_MODULES=OFF \
    -DCMAKE_JOB_POOLS=link=1 -DCMAKE_JOB_POOL_LINK=link
targets=(cataclysm-bn-tiles cataclysm-bn translations)
if [[ $tests == ON ]]; then
    targets+=(cata_test cata_test-tiles)
fi
cmake --build build --parallel 4 --target "${targets[@]}"
mkdir -p out/artifacts lang/mo
cmake --install build --prefix out/linux >/dev/null
env -u DISPLAY -u WAYLAND_DISPLAY out/linux/cataclysm-bn-tiles --version
tar czf out/artifacts/linux-x64.tar.gz -C out linux
if [[ $tests == ON ]]; then
    export LP_NUM_THREADS=2
    for bin in build/tests/cata_test build/tests/cata_test-tiles; do
        env -u DISPLAY -u WAYLAND_DISPLAY xvfb-run -a build-scripts/run-linux-test-shards.ts \
            --mode file-tags --jobs 4 --non-slow-shards 16 --shard-group 1/1 "$bin" -- \
            --min-duration 20 --rng-seed time --error-format=github-action --gpu-backend=software
    done
    build-scripts/get_all_mods.py build-scripts/mod_test_blacklist | while read -r mods; do
        build/tests/cata_test '~*' --user-dir=all_modded --mods="$mods"
    done
fi
