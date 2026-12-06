#!/usr/bin/env bash
# scene.sh <scene> <game dir> <out dir>
# Load the save of <scene> in <game dir>/cataclysm-bn-tiles on the X display $DISPLAY, send $KEYS key
# presses (one each $GAP_MS), and write the CPU time for each key press to <out dir>/cpu.txt.
# Run it from the repository root (the game reads ./data and ./gfx).
# Environment: KEYS (80), GAP_MS (150, town-zoom 300), OPTS ("NAME=value,NAME=value", options of the profile),
# SHOT (1 = keep the screenshot).
set -euo pipefail
here=$(dirname "$(readlink -f "$0")")
scene=$1 game=$(readlink -f "$2") out=$3
keys=${KEYS:-80}
pre="" gap=150
case $scene in
    town-pass) profile=town key=period ;;
    town-walk) profile=town key=l ;;
    town-zoom) profile=town key=period pre="Z Z" gap=300 ;;
    field-pass) profile=field key=period ;;
    field-walk) profile=field key=l ;;
    *) echo "unknown scene $scene"; exit 2 ;;
esac
gap=${GAP_MS:-$gap}
mkdir -p "$out"
out=$(readlink -f "$out")
tar --zstd -xf "$here/$profile.tar.zst" -C "$out"
u=$out/profile
if [ -n "${OPTS:-}" ]; then
    python3 - "$u/config/options.json" "$OPTS" <<'PY'
import json, sys
path, opts = sys.argv[1], dict(kv.split("=", 1) for kv in sys.argv[2].split(","))
data = json.load(open(path))
for o in data:
    if o.get("name") in opts:
        o["value"] = opts.pop(o["name"])
assert not opts, opts
json.dump(data, open(path, "w"))
PY
fi

SDL_AUDIODRIVER=dummy SDL_VIDEO_DRIVER=x11 LD_LIBRARY_PATH=$game/lib "$game/cataclysm-bn-tiles" \
    --userdir "$u/" --configdir "$u/config/" --world "$(ls "$u/save")" > "$out/game.log" 2>&1 &
pid=$!
trap 'kill -KILL "$pid" 2>/dev/null || true' EXIT

# CPU time in ns: main thread, and all threads of the game.
main_ns() { awk '{print $1}' "/proc/$pid/task/$pid/schedstat"; }
all_ns() { cat /proc/"$pid"/task/*/schedstat 2>/dev/null | awk '{s += $1} END {print s}'; }
# CPU use of the main thread during the next 0.5 s, in percent of one core.
main_pct() {
    local a b
    a=$(main_ns)
    sleep 0.5
    b=$(main_ns)
    echo $(((b - a) / 5000000))
}

# Loaded: for 3 s the main thread stays under 60% of one core and all threads together under 150%
# (loading keeps the main thread or the worker threads busy).
calm=0
for _ in $(seq 600); do
    kill -0 "$pid" 2>/dev/null || { echo "game exited while loading"; tail -n 30 "$out/game.log"; exit 1; }
    all_a=$(all_ns)
    if [ "$(main_pct)" -lt 60 ] && [ $((($(all_ns) - all_a) / 5000000)) -lt 150 ]; then
        calm=$((calm + 1))
    else
        calm=0
    fi
    [ "$calm" -ge 6 ] && break
done
[ "$calm" -ge 6 ] || { echo "game did not settle"; exit 1; }
if [ -n "$pre" ]; then
    # shellcheck disable=SC2086
    xdotool key --delay 500 $pre
    sleep 2
fi

idle_main0=$(main_ns) idle_all0=$(all_ns)
sleep 3
idle_main=$(($(main_ns) - idle_main0)) idle_all=$(($(all_ns) - idle_all0))
idle_pct=$((idle_main / 30000000))

main0=$(main_ns) all0=$(all_ns) t0=$(date +%s%N)
# shellcheck disable=SC2046
xdotool key --delay "$gap" $(printf "$key %.0s" $(seq "$keys"))
# Drain: wait for the main thread to return to its idle CPU use (keys still in the queue keep it busy).
drain=0
for _ in $(seq 60); do
    [ "$(main_pct)" -le $((idle_pct + 15)) ] && break
    drain=$((drain + 1))
done
main1=$(main_ns) all1=$(all_ns) t1=$(date +%s%N)

# main_ms: CPU time of the main thread for each key, without the CPU time of the idle redraws.
# all_ms: the same for all threads of the game.
python3 - "$keys" "$idle_main" "$idle_all" "$((t1 - t0))" "$((main1 - main0))" "$((all1 - all0))" "$drain" <<'PY' | tee "$out/cpu.txt"
import sys

keys, idle_main, idle_all, wall, main, all_, drain = (float(x) for x in sys.argv[1:])
r = idle_main / 3e9
main_ms = (main - r * wall) / (1 - r) / keys / 1e6
busy_wall = (main - r * wall) / (1 - r)
all_ms = (all_ - idle_all / 3e9 * (wall - busy_wall)) / keys / 1e6
print(f"main_ms={main_ms:.2f} all_ms={all_ms:.2f} raw_main_ms={main / keys / 1e6:.2f} "
      f"idle_main_ms_per_s={r * 1000:.0f} idle_all_ms_per_s={idle_all / 3e6:.0f} wall_ms={wall / 1e6:.0f} drain={drain:.0f}")
PY
# A screenshot of the map view is a large PNG; a small one shows a menu or a prompt, not the game.
import -window root "$out/after.png"
shot_bytes=$(stat -c %s "$out/after.png")
[ -n "${SHOT:-}" ] || mv "$out/after.png" "$u/after.png"
if [ "$shot_bytes" -lt 100000 ]; then
    echo "not in the game: screenshot of $shot_bytes bytes"
    mv "$out/cpu.txt" "$out/cpu-invalid.txt"
    exit 1
fi
kill -KILL "$pid" 2>/dev/null || true
trap - EXIT
cp "$u/config/debug.log" "$out/debug.log" 2>/dev/null || true
# The options of the profile after the run: the game resets a value that it does not accept.
python3 - "$u/config/options.json" <<'PY' > "$out/backend.txt"
import json, sys
names = ("RENDERER", "COMPUTE_ACCELERATION", "USE_LANG", "TILES")
print(" ".join(f"{o['name']}={o['value']}" for o in json.load(open(sys.argv[1])) if o.get("name") in names))
PY
