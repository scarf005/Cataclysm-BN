#!/usr/bin/env bash
set -euo pipefail
bin=$1
out=$2
read -ra variants <<<"$3"
rounds=$4
export CATA_TEST_COMPUTE_ACCELERATION=cpu SDL_VIDEO_DRIVER=offscreen SDL_AUDIODRIVER=dummy
unset DISPLAY WAYLAND_DISPLAY SDL_VIDEODRIVER
mkdir -p "$out"
sample() {
    local dir="$out/$1-$2"
    mkdir -p "$dir"
    echo "Sample $1 $2"
    timeout 300 "$bin/$1-test" --rng-seed 1 --use-colour no -w NoTests \
        --user-dir="$dir/profile/" '[fov-profile]' > "$dir/test.log" 2>&1 || {
        tail -n 60 "$dir/test.log"
        return 1
    }
    rg 'FOV |All tests passed' "$dir/test.log"
    rg -q 'All tests passed.*in 1 test case' "$dir/test.log"
}
for side in "${variants[@]}"; do
    CATA_FOV_DUMP="$out/$side.bin" sample "$side" check
    test "$(stat -c %s "$out/$side.bin")" -eq $((48 * 21 * (180 * 180 * 8 + 1)))
    sha256sum "$out/$side.bin"
    cmp "$out/${variants[0]}.bin" "$out/$side.bin"
done
for ((round=0; round <= rounds; ++round)); do
    for ((idx=0; idx < ${#variants[@]}; ++idx)); do
        side=${variants[(idx + round) % ${#variants[@]}]}
        sample "$side" "$round"
    done
done
