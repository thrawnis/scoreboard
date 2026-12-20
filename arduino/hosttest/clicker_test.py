"""The clicker's behaviour in the C++ app (App::clickerPress), on the computer through hostapp: the setup
steps before a court game's first rally, instant presses ("redouble"), undo, and going back from a next
game or rematch the clicker started. Run: python3 -I tools/board.py clicker-test (builds hostapp first).
Prints PASS/FAIL per check; exits 1 if any failed."""
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import render  # noqa: E402  (the Board driver)

T2 = [{"name": "Team A", "players": ["CHASE", "ALEX"]}, {"name": "Team B", "players": ["RAM", "ANDY"]}]
T1 = [{"name": "A", "players": ["X"]}, {"name": "B", "players": ["Y"]}]
failed = []


class B(render.Board):
    def state(self):
        return json.loads(self.send({"op": "req", "method": "GET", "path": "/api/state", "query": {}, "body": ""})["text"])

    def history(self):
        return json.loads(self.send({"op": "req", "method": "GET", "path": "/api/history", "query": {}, "body": ""})["text"])["games"]

    def press(self, p):
        r = self.send({"op": "press", "p": p})
        self.wait(0.05)
        return r

    def setup(self):
        return self.send({"op": "setup"})["setup"]

    def game(self):
        return self.state()["match"]["game"]

    def snap(self):
        s = self.state()
        g = s["match"]["game"]
        return tuple(tuple(t["players"]) for t in s["match"]["teams"]), tuple(g["right"]), g["serving"]

    def start(self, cfg, teams=T2):
        self.api("/api/match", {"cfg": cfg, "teams": teams})
        self.wait(3)

    def play(self):  # double press twice: through both setup steps
        self.press("double")
        self.press("double")

    def win_game(self, points):  # the serving team wins every rally
        for _ in range(points):
            self.api("/api/rally", {"team": self.game()["serving"]})


def check(cond, what):
    print(("PASS " if cond else "FAIL ") + what)
    if not cond:
        failed.append(what)


def setup_steps():
    b = B()
    b.start({"sport": "pickleball", "mode": "doubles", "points": 3, "games": 3})
    check(b.setup() and b.state()["remote_setup"] == 1, "a new doubles match starts in setup step 1 (players)")
    sv0 = b.snap()[2]
    seen = []
    for _ in range(24):
        seen.append(b.snap())
        b.press("single")
    check(len(set(seen)) == 24 and b.snap() == seen[0], "24 player options (3 pairings x 2 ends x 4 courts), wrapping")
    check(all(x[2] == sv0 for x in seen), "step 1 never changes the serving team")
    b.press("single")
    b.press("single")
    b.press("long")
    check(b.snap() == seen[1], "hold in step 1: the option before")
    cur = b.snap()
    b.press("double")
    check(b.snap() == cur and b.state()["remote_setup"] == 2, "double press: step 2 (serve), players kept")
    b.press("single")
    check(b.snap()[2] == 1 - cur[2] and b.snap()[:2] == cur[:2], "step 2: a press swaps the serving team only")
    b.press("long")
    check(b.state()["remote_setup"] == 1, "hold in step 2: back to step 1")
    b.press("double")
    b.press("double")
    check(not b.setup() and b.game()["call"] == "0-0-2", "double press in step 2: play at 0-0-2")
    b.press("long")
    check(b.state()["remote_setup"] == 2, "hold at 0-0 once playing: back to step 2")
    b.press("double")
    b.win_game(3)
    r = b.press("single")
    check(r["note"] == "GAME 2" and b.setup(), "a press after a game: the next game, in setup")
    teams = b.snap()[0]
    opts = set()
    for _ in range(4):
        opts.add(b.snap())
        b.press("single")
    check(len(opts) == 4 and all(o[0] == teams for o in opts), "game 2: 4 court options, the teams kept")
    b.close()
    b = B()
    b.start({"sport": "pickleball", "mode": "singles"}, T1)
    a = b.snap()
    b.press("single")
    c = b.snap()
    check(a[0] != c[0] and a[2] == c[2], "singles, game 1: a press swaps the ends")
    b.close()
    b = B()
    b.start({"sport": "tennis", "mode": "doubles"})
    check(not b.setup(), "tennis: no setup step")
    b.close()


def instant_presses():
    b = B()
    b.start({"sport": "pickleball", "mode": "doubles", "points": 5, "games": 3})
    s0 = b.snap()
    b.press("single")
    b.press("redouble")
    check(b.snap() == s0 and b.state()["remote_setup"] == 2, "setup: press + quick 2nd press = a double press")
    sv = b.game()["serving"]
    b.press("single")
    b.press("redouble")
    check(b.game()["serving"] == sv and not b.setup(), "serve step: press + quick press = play, swap taken back")
    b.press("single")
    check(b.game()["call"] == "1-0-2", "a single press scores at once")
    b.press("single")
    b.press("redouble")
    check(b.game()["call"] == "0-1-1", "press + quick press: the point taken back, the receiving team's rally")
    b.press("double")
    check(b.game()["call"] == "0-1-2", "a plain double press still works")
    b.close()


def undo_and_back():
    b = B()
    b.start({"sport": "pickleball", "mode": "doubles", "points": 3, "games": 3})
    b.play()
    b.win_game(3)
    r = b.press("long")
    check(r["note"] == "UNDO" and b.game()["call"] == "2-0-2" and not b.game()["over"], "hold after the final point: undone")
    b.win_game(1)
    b.press("single")
    r = b.press("long")
    m = b.state()["match"]
    check(r["note"] == "UNDO" and m["n"] == 1 and m["game"]["call"] == "2-0-2", "hold first thing in game 2's setup: back to game 1, final point undone")
    b.win_game(1)
    b.press("single")
    b.press("single")
    r = b.press("long")
    check(r["note"] != "UNDO" and b.state()["match"]["n"] == 2, "after a press in the setup, hold is just the option before")
    b.close()
    b = B()
    b.start({"sport": "pickleball", "mode": "doubles", "points": 3, "games": 1})
    b.play()
    b.win_game(3)
    mid = b.state()["match"]["id"]
    h0 = len(b.history())
    r = b.press("double")
    check(r["note"] == "REMATCH", "a press after the match: a rematch")
    r = b.press("long")
    m = b.state()["match"]
    check(r["note"] == "UNDO" and m["id"] == mid and not m["over"] and m["game"]["call"] == "2-0-2", "hold first thing in the rematch: back to the match, final point undone")
    check(len(b.history()) == h0 - 1, "its saved result taken out of the history")
    b.win_game(1)
    check(b.state()["match"]["over"] and len(b.history()) == h0, "replaying the point: over again, saved once")
    b.send({"op": "init", "dir": b.dir})
    check(b.state()["match"]["id"] == mid, "survives a restart")
    b.close()


def main():
    setup_steps()
    instant_presses()
    undo_and_back()
    print("%d failed" % len(failed) if failed else "all passed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
