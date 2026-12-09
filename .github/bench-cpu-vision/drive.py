#!/usr/bin/env python3
"""Time startup, new game, save, save load and walking of a curses Cataclysm build in tmux.

usage: drive.py GAME_JSON OUT_DIR [--runs N] [--moves N]
GAME_JSON: [{"name": "bn", "cwd": "/path", "cmd": "env LD_LIBRARY_PATH=lib ./cataclysm-bn", "tileset_stub": false}, ...]
Load runs alternate between games so drift on the runner hits both alike.
"""
import argparse
import json
import re
import shlex
import shutil
import signal
import statistics
import subprocess
import time
from pathlib import Path

W, H = 100, 32
SOCK = "bench"
POLL = 0.02


def tmux(*args: str) -> str:
    return subprocess.run(["tmux", "-u", "-L", SOCK, *args], capture_output=True, text=True).stdout


def pane(s: str) -> str:
    return tmux("capture-pane", "-p", "-t", s)


def keys(s: str, *k: str) -> None:
    tmux("send-keys", "-t", s, *k)


class Session:
    def __init__(self, game: dict, out: Path, tag: str, limit: str):
        out = out.resolve()  # the game runs from its own directory
        self.g, self.name, self.log = game, f"{game['name']}-{tag}", out / "drive.log"
        self.debugmsgs = 0
        self.profile = out / "profiles" / game["name"]
        rec = f"timeout --foreground -k 10s {limit} {game['cmd']} --userdir {self.profile}/ --configdir {self.profile}/config/"
        cast = out / f"{self.name}.cast"
        tmux("kill-session", "-t", self.name)
        self.t0 = time.monotonic()
        tmux("new-session", "-d", "-s", self.name, "-x", str(W), "-y", str(H), "-c", game["cwd"],
             f"asciinema rec -q -i 1000 --overwrite -c {shlex.quote(rec)} {cast}; sleep 2")
        self.note(f"started, profile {self.profile}")

    def note(self, msg: str) -> None:
        line = f"[{time.strftime('%H:%M:%S')}] {self.name}: {msg}"
        print(line, flush=True)
        with self.log.open("a") as f:
            f.write(line + "\n")

    def screen(self) -> str:
        """Capture the pane, dismissing (and counting) a debugmsg popup if one is up."""
        screen = pane(self.name)
        if "Press space bar to continue" in screen:
            m = re.search(r"DEBUG *: *(.*)", screen)
            self.note(f"debugmsg: {m[1] if m else '?'}")
            self.debugmsgs += 1
            keys(self.name, "I")
        return screen

    def wait(self, regex: str, cap: float) -> float:
        """Block until REGEX shows on screen; return the monotonic time it was first seen."""
        end = time.monotonic() + cap
        while time.monotonic() < end:
            if re.search(regex, self.screen()):
                return time.monotonic()
            time.sleep(POLL)
        (self.log.parent / f"{self.name}-timeout.txt").write_text(pane(self.name))
        raise TimeoutError(f"{self.name}: /{regex}/ not seen in {cap} s")

    def settle(self) -> None:
        """Dismiss debugmsg popups until none has shown for 2 s."""
        last = time.monotonic()
        while time.monotonic() - last < 2:
            if "Press space bar to continue" in self.screen():
                last = time.monotonic()
            time.sleep(0.2)

    def press_until(self, key: str, regex: str, tries: int, per: float = 5) -> None:
        for _ in range(tries):
            keys(self.name, key)
            try:
                self.wait(regex, per)
                return
            except TimeoutError:
                pass
        raise TimeoutError(f"{self.name}: {key} never led to /{regex}/")

    def stop(self) -> None:
        subprocess.run(["pkill", "-KILL", "-f", rf"^\./cataclysm[-a-z]* --userdir {self.profile}/"])
        time.sleep(3)
        tmux("kill-session", "-t", self.name)


MENU, MAP = r"\[New Game\]", r"Safe *:"
TIME = re.compile(r"Time *: *(\d+):(\d\d):(\d\d) *([AP]M)")


def clock(screen: str) -> int | None:
    m = TIME.search(screen)
    if not m:
        return None
    h, mi, se, ap = int(m[1]) % 12, int(m[2]), int(m[3]), m[4]
    return (h + (12 if ap == "PM" else 0)) * 3600 + mi * 60 + se


def new_game(g: dict, out: Path) -> dict:
    s = Session(g, out, "new", "900s")
    r = {"startup_s": s.wait(MENU, 300) - s.t0}
    time.sleep(1)
    keys(s.name, "Down", "Down")  # Preset Character -> Play Now! (Default Scenario)
    time.sleep(0.5)
    keys(s.name, "Enter")
    s.wait(r"World Mods|Create World", 120)
    time.sleep(1)
    if "Create World" not in pane(s.name):
        s.press_until("Tab", r"<.Finalize World.>", 4)
    s.press_until("f" if "Create World" in pane(s.name) else "Tab", r"finished", 3)
    keys(s.name, "Y")
    t = time.monotonic()
    r["world_create_to_chargen_s"] = s.wait(r"OVERVIEW|SUMMARY", 600) - t
    time.sleep(1)
    pick_evacuee(s)
    for _ in range(12):  # tab to the end; confirm the unspent points and finish prompts
        screen = s.screen()
        if "finished" in screen:
            break
        keys(s.name, "Y" if "Remaining points" in screen else "Tab")
        time.sleep(1)
    keys(s.name, "Y")
    t = time.monotonic()
    r["chargen_to_map_s"] = s.wait(MAP, 600) - t
    time.sleep(1)
    s.settle()
    keys(s.name, "S")
    s.wait(r"Save and quit", 30)
    keys(s.name, "Y")
    t = time.monotonic()
    r["save_and_quit_s"] = s.wait(MENU, 300) - t
    r["debugmsgs"] = s.debugmsgs
    s.note(json.dumps(r))
    time.sleep(2)
    s.stop()
    return r


def pick_evacuee(s: Session) -> None:
    """Quick start picks a random scenario in both games; switch to Evacuee (evac shelter) so both start alike."""
    if "OVERVIEW" in pane(s.name):  # BN: scenario tab has a filter
        s.press_until("BTab", r"<.SCENARIO.>", 8)
        keys(s.name, "/")
        time.sleep(0.5)
        tmux("send-keys", "-t", s.name, "-l", "Evacuee")
        keys(s.name, "Enter")
        s.wait(r"Scenario Evacuee cost", 5)
        keys(s.name, "Enter")
    else:  # DDA: step the wrapping list up one entry at a time
        s.press_until("BTab", r"ALL +FORGIVING", 8)
        s.press_until("Up", r"STANDARD +Scenario: Evacuee\b", 150, per=0.3)
        keys(s.name, "Enter")
        s.wait(r"\| +Scenario: Evacuee +Profession", 5)
    time.sleep(1)


STEP = {"h": (0, -1), "j": (1, 0), "k": (-1, 0), "l": (0, 1)}
BACK = {"h": "l", "l": "h", "j": "k", "k": "j"}


def neighbors(s: str) -> dict[str, str]:
    """Map each step key to the glyph next to the player (the @ closest to the map view center)."""
    rows = pane(s).splitlines()
    mapw = W - 43  # sidebar width in both games at this size
    cy, cx = H // 2, mapw // 2
    at = [(abs(y - cy) + abs(x - cx), y, x) for y, row in enumerate(rows) for x, ch in enumerate(row[:mapw]) if ch == "@"]
    if not at:
        return {}
    _, y, x = min(at)
    get = lambda dy, dx: rows[y + dy][x + dx] if 0 <= y + dy < len(rows) and 0 <= x + dx < len(rows[y + dy]) else " "
    return {k: get(*d) for k, d in STEP.items()}


def pick_axis(s: Session) -> str:
    """Return a step key whose tile is walkable floor, opening a closed door first when the player is shut in."""
    for _ in range(4):
        nb = neighbors(s.name)
        free = [k for k, ch in nb.items() if ch in ".,:;'\"_"]
        if free:
            return free[0]
        doors = [k for k, ch in nb.items() if ch == "+"]
        s.note(f"no free tile next to the player ({nb}); opening {doors[:1]}")
        keys(s.name, doors[0] if doors else "l")
        time.sleep(1)
    return "l"


def walk(s: Session, moves: int) -> dict:
    keys(s.name, "!")  # safe mode off, or spotting a monster blocks movement
    s.wait(r"Safe *: *Off", 10)
    time.sleep(1)
    a = s.g.get("walk_axis") or pick_axis(s)  # walk_axis: fixed first step, such as l
    b = BACK[a]
    c0 = clock(s.screen())
    t0 = time.monotonic()
    seq = [a if i % 2 == 0 else b for i in range(moves)]
    for i in range(0, moves, 50):
        keys(s.name, *seq[i:i + 50])
    last_change, prev, quiet = time.monotonic(), clock(s.screen()), 0.0
    while quiet < 5:
        time.sleep(POLL)
        cur = clock(s.screen())
        now = time.monotonic()
        if cur != prev:
            last_change, prev = now, cur
        quiet = now - last_change
    turns = (prev - c0) if (prev is not None and c0 is not None) else None
    wall = last_change - t0
    return {"walk_keys": moves, "walk_axis": a + b, "walk_turns": turns, "walk_s": wall,
            "walk_ms_per_key": wall * 1000 / moves if turns else None, "walk_ms_per_turn": wall * 1000 / turns if turns else None}


def load_run(g: dict, out: Path, i: int, moves: int) -> dict:
    s = Session(g, out, f"load{i}", "900s")
    r = {"startup_s": s.wait(r"» .* \(1\)", 300) - s.t0}  # with a save, the menu opens on Load
    time.sleep(1)
    keys(s.name, "Enter")
    s.wait(r"Load character from", 30)
    time.sleep(1)
    keys(s.name, "Enter")
    t = time.monotonic()
    r["load_save_s"] = s.wait(MAP, 600) - t
    time.sleep(1)
    s.settle()
    r["debugmsgs_after_load"] = s.debugmsgs
    stat = prof = None
    pid = subprocess.run(["pgrep", "-f", rf"^\./cataclysm[-a-z]* --userdir {s.profile}/"],
                         capture_output=True, text=True).stdout.split()[0]
    if "probe" in g:  # count a uprobe event (such as base:base_shift) while walking
        csv = out.resolve() / f"{s.name}-probe.csv"
        stat = subprocess.Popen(["sudo", "perf", "stat", "-x,", "-e", g["probe"], "-o", str(csv), "-p", pid])
        time.sleep(1)
    if "perf" in g:  # a profiler command that takes -o FILE -p PID and stops on SIGINT
        prof = subprocess.Popen([*g["perf"], "-o", str(out.resolve() / f"{s.name}-perf.data"), "-p", pid])
        time.sleep(2)
    r |= walk(s, moves)
    if prof:
        prof.send_signal(signal.SIGINT)
        prof.wait(300)
    if stat:
        stat.send_signal(signal.SIGINT)
        stat.wait(60)
        rows = [l.split(",") for l in csv.read_text().splitlines() if g["probe"] in l]
        r["probe_count"] = int(rows[0][0]) if rows and rows[0][0].isdigit() else None
    r["debugmsgs"] = s.debugmsgs
    s.note(json.dumps(r))
    time.sleep(2)
    s.stop()  # quit without saving so every run loads the same save
    return r


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("games", type=Path)
    ap.add_argument("out", type=Path)
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--moves", type=int, default=300)
    a = ap.parse_args()
    games = json.loads(a.games.read_text())
    a.out.mkdir(parents=True, exist_ok=True)
    tmux("kill-server")
    try:
        run(games, a)
    finally:
        tmux("kill-server")
        subprocess.run(["pkill", "-KILL", "-f", rf"^\./cataclysm[-a-z]* --userdir {a.out}/"])


def run(games: list, a: argparse.Namespace) -> None:
    res = {}
    for g in games:
        p = a.out / "profiles" / g["name"]
        shutil.rmtree(p, ignore_errors=True)
        (p / "config").mkdir(parents=True)
        if g.get("tileset_stub"):  # DDA terminal-only build ships no gfx and asserts a tileset exists
            (p / "gfx" / "stub").mkdir(parents=True)
            (p / "gfx" / "stub" / "tileset.txt").write_text("NAME: stub\nVIEW: stub\nJSON: tile_config.json\n")
        if "preload" in g:  # BN startup settings, such as compute_acceleration
            (p / "config" / "preload.json").write_text(json.dumps(g["preload"]))
        if "user_mod" in g:  # a mod directory to copy into the profile and enable in the world
            shutil.copytree(g["user_mod"], p / "mods" / Path(g["user_mod"]).name)
        if "options" in g:  # BN rewrites preload.json from these at startup
            (p / "config" / "options.json").write_text(json.dumps([{"name": k, "value": v} for k, v in g["options"].items()]))
        if "save_from" in g:  # same world and character as another entry, to isolate a setting
            shutil.copytree(a.out / "profiles" / g["save_from"] / "save", p / "save")
            res[g["name"]] = {"version": g.get("version"), "new": None, "load": []}
        else:
            res[g["name"]] = {"version": g.get("version"), "new": new_game(g, a.out), "load": []}
        if "user_mod" in g:
            for f in (p / "save").glob("*/mods.json"):
                f.write_text(json.dumps(json.loads(f.read_text()) + [Path(g["user_mod"]).name]))
    for i in range(a.runs):
        for g in games:
            res[g["name"]]["load"].append(load_run(g, a.out, i, a.moves))
    for r in res.values():
        r["median"] = {k: statistics.median(x[k] for x in r["load"] if x[k] is not None)
                       for k in ("startup_s", "load_save_s", "walk_ms_per_key", "walk_ms_per_turn")
                       if any(x[k] is not None for x in r["load"])}
    (a.out / "results.json").write_text(json.dumps(res, indent=2))
    rows = ["| game | nightly | world create to chargen (s) | chargen to map (s) | startup (s) | save load (s) "
            "| walk (ms/key) | walk (ms/turn) | debugmsgs (load runs) |", "|---|---|" + "---:|" * 7]
    for name, r in res.items():
        m, n = r["median"], r["new"] or {}
        f = lambda v, d=2: "n/a" if v is None else f"{v:.{d}f}"
        rows.append(f"| {name} | {r['version']} | {f(n.get('world_create_to_chargen_s'))} | {f(n.get('chargen_to_map_s'))} "
                    f"| {f(m.get('startup_s'))} | {f(m.get('load_save_s'))} | {f(m.get('walk_ms_per_key'), 1)} "
                    f"| {f(m.get('walk_ms_per_turn'), 1)} | {sum(x['debugmsgs'] for x in r['load'])} |")
    rows.append(f"\nMedians of {a.runs} interleaved load runs; walk = {a.moves} alternating steps in the evac shelter.")
    (a.out / "summary.md").write_text("\n".join(rows) + "\n")
    print(json.dumps(res, indent=2))


if __name__ == "__main__":
    main()
