from pathlib import Path
from statistics import median
import csv
import json
import sys

root = Path(__file__).parent
with (root / "durations.csv").open("w", newline="") as output:
    out = csv.writer(output, lineterminator="\n")
    out.writerow(["route", "round", "build", "steps", "time_s", "game_seconds", "x", "y", "z"])
    print("|route|main (s)|head (s)|speedup|")
    print("| --- | ---: | ---: | ---: |")
    for scene in ["inside", "border", "loop"]:
        medians = []
        positions = set()
        for build in sys.argv[1:]:
            samples = []
            for i in range(1, 6):
                tag = f"{build}-{scene}-{i}"
                folder = root / tag
                start, stop = json.loads((folder / "window.json").read_text())
                raw = next(folder.glob("save/*/*.sav")).read_text().split("\n", 1)[1]
                state = json.loads(raw)
                elapsed = state["turn"] - state["game_start"]
                pos = state["player"]["abs_pos"]
                positions.add(tuple(pos))
                assert elapsed == 309 and state["player"]["moves"] == 100, (tag, elapsed)
                assert state["reality_bubble_size"] == 6
                log = (folder / "config/debug.log").read_text()
                assert "cpu_compute" in log and "bench_shift: moved" in log and "ERROR" not in log, tag
                assert "exit (" in (root / (tag + ".log")).read_text()
                samples.append(stop - start)
                out.writerow([scene, i, build, 300, stop-start, elapsed, *pos])
            medians.append(median(samples))
        assert len(positions) == 1, positions
        a, b = medians
        print(f"|{scene}|{a:.3f}|{b:.3f}|{a/b:.2f}x|")
