#!/usr/bin/env python3
"""Make a save with drive.py, load it, then perf-record the game while it walks.

usage: prof.py GAMES_JSON OUT MOVES
Writes OUT/<name>-perf.data and OUT/<name>-walk.json for each game.
A game's "perf" list, if given, replaces the default perf record command (before -o and -p).
"""
import json
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import drive  # noqa: E402

games, out, moves = json.loads(Path(sys.argv[1]).read_text()), Path(sys.argv[2]).resolve(), int(sys.argv[3])
out.mkdir(parents=True, exist_ok=True)
drive.tmux("kill-server")
try:
    for g in games:
        p = out / "profiles" / g["name"]
        shutil.rmtree(p, ignore_errors=True)
        (p / "config").mkdir(parents=True)
        if g.get("tileset_stub"):
            (p / "gfx" / "stub").mkdir(parents=True)
            (p / "gfx" / "stub" / "tileset.txt").write_text("NAME: stub\nVIEW: stub\nJSON: tile_config.json\n")
        drive.new_game(g, out)
        s = drive.Session(g, out, "prof", "900s")
        s.wait(r"» .* \(1\)", 300)
        time.sleep(1)
        drive.keys(s.name, "Enter")
        s.wait(r"Load character from", 30)
        time.sleep(1)
        drive.keys(s.name, "Enter")
        s.wait(drive.MAP, 600)
        time.sleep(1)
        s.settle()
        pid = subprocess.run(["pgrep", "-f", rf"^\./cataclysm[-a-z]* --userdir {s.profile}/"],
                             capture_output=True, text=True).stdout.split()[0]
        cmd = g.get("perf") or ["perf", "record", "-F", "199", "--call-graph", "dwarf,16384"]
        perf = subprocess.Popen([*cmd, "-o", str(out / f"{g['name']}-perf.data"), "-p", pid])
        time.sleep(1)
        r = drive.walk(s, moves)
        perf.send_signal(signal.SIGINT)
        perf.wait(120)
        (out / f"{g['name']}-walk.json").write_text(json.dumps(r))
        s.note(json.dumps(r))
        s.stop()
finally:
    drive.tmux("kill-server")
