#!/usr/bin/env bash
# Run the same hidden Catch2 fixture on all binaries. Reject partial and empty results.
set -euo pipefail
base=$1
head=$2
out=$3
intermediate=${4:-}
mkdir -p "$out"
export CATA_TEST_COMPUTE_ACCELERATION=cpu SDL_VIDEO_DRIVER=offscreen SDL_AUDIODRIVER=dummy
unset DISPLAY WAYLAND_DISPLAY SDL_VIDEODRIVER
for r in 0 1 2 3 4 5 6; do
    order=(base head)
    if (( r % 2 )); then order=(head base); fi
    if [[ -n $intermediate ]]; then
        case $r in
            0|1) order=(base intermediate head);;
            2) order=(head intermediate base);;
            3) order=(intermediate base head);;
            4) order=(head base intermediate);;
            5) order=(base head intermediate);;
            6) order=(intermediate head base);;
        esac
    fi
    for side in "${order[@]}"; do
        dest="$out/$side-$r"
        mkdir -p "$dest"
        echo "round=$r side=$side"
        /usr/bin/time -f '%M' -o "$dest/rss" timeout 240 "${!side}" --rng-seed 1 --use-colour no -w NoTests \
            --user-dir="$dest/profile/" '[five-timing]' >"$dest/test.log" 2>&1 || {
            tail -n 50 "$dest/test.log"
            exit 1
        }
        rg 'FIVE |All tests passed' "$dest/test.log"
        rg -q 'All tests passed.*in 1 test case' "$dest/test.log"
    done
done
python3 - "$out" "$intermediate" <<'PY'
from statistics import median
from pathlib import Path
import sys,math
def read(name, n):
    d=Path(sys.argv[1])/f"{name}-{n}"
    rows=[s.split() for s in (d/"test.log").read_text().splitlines() if s.startswith("FIVE ")]
    times={label:float(time) for _,label,time,count in rows if int(count)>0}
    expected={"load","mapgen","steady","moving_light","sparse_lamps","inside","straight","border","shift"}
    if set(times)!=expected or len(rows)!=len(times): raise SystemExit(f"bad timings {d}: {rows}")
    times["peak_MiB"]=float((d/"rss").read_text())/1024
    if not all(v>0 and math.isfinite(v) for v in times.values()): raise SystemExit("invalid timing")
    return times
def compare(first,second):
    data={name:[read(name,r) for r in range(1,7)] for name in (first,second)}
    print(f"| Metric (ms unless stated) | {first} median | {second} median | Reduction | Ratio | Paired wins |")
    print("|---|---:|---:|---:|---:|---:|")
    for metric in data[first][0]:
        x,y=([r[metric] for r in sides] for sides in data.values())
        a,b=median(x),median(y)
        print(f"| {metric} | {a:.5f} | {b:.5f} | {100*(1-b/a):+.1f}% | {a/b:.3f} | {sum(i>j for i,j in zip(x,y))}/6 |")
    print()
compare("base","head")
if sys.argv[2]:
    compare("base","intermediate")
    compare("intermediate","head")
PY
