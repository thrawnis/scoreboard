"""Draw the Arduino version's LED screens on the computer (hostapp's "frame" op) and check them:
nothing lit on the covered edge, and the start screen's QR codes decode (zbarimg). Pictures go to
arduino/hosttest/out/*.png, as the LEDs show them (the frame buffer's halves swapped back as wired).

    python3 arduino/hosttest/render.py
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "out")
EXE = os.path.join(HERE, "hostapp")


class Board:
    def __init__(self):
        self.dir = tempfile.mkdtemp()
        self.p = subprocess.Popen([EXE], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        self.t, self.m = 1.8e9, 1008.0  # 1008 is a multiple of the start screen's 21 s cycle: it starts on Wi-Fi
        self.send({"op": "init", "dir": self.dir})

    def send(self, msg):
        msg = dict(msg, t=self.t, m=self.m)
        self.p.stdin.write(json.dumps(msg) + "\n")
        self.p.stdin.flush()
        line = self.p.stdout.readline()
        if not line:
            sys.exit("hostapp stopped on %s" % msg)
        return json.loads(line)

    def api(self, path, body=None):
        r = self.send({"op": "req", "method": "POST", "path": path, "query": {}, "body": json.dumps(body or {})})
        assert r["code"] == 200, r
        return r

    def wait(self, secs):
        # the board draws continuously: draw every 0.1 s on the way, so splashes and animations start on time
        while secs > 1e-9:
            step = min(0.1, secs)
            self.t += step
            self.m += step
            secs -= step
            self.send({"op": "tick"})
            self.send({"op": "frame"})

    def frame(self, **kw):
        r = self.send(dict({"op": "frame"}, **kw))
        rows = []
        for hexrow in r["rows"]:
            px = []
            for i in range(0, 256, 4):
                v = int(hexrow[i:i + 4], 16)
                px.append((((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31))
            rows.append(px)
        return rows[32:] + rows[:32], r.get("turn")  # as seen

    def close(self):
        self.p.stdin.close()
        self.p.wait()
        shutil.rmtree(self.dir, ignore_errors=True)


def save(frames, name, zoom=6):
    gap = 4
    cols = min(len(frames), 6)
    rows = (len(frames) + cols - 1) // cols
    im = Image.new("RGB", (cols * (64 * zoom + gap), rows * (64 * zoom + gap)), (40, 40, 40))
    for i, f in enumerate(frames):
        one = Image.new("RGB", (64, 64))
        one.putdata([c for row in f for c in row])
        im.paste(one.resize((64 * zoom, 64 * zoom), Image.NEAREST), ((i % cols) * (64 * zoom + gap), (i // cols) * (64 * zoom + gap)))
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, name + ".png")
    im.save(path)
    return path


problems = []


def check_edge(f, name):
    lit = [(x, y) for y in range(64) for x in range(64) if (x in (0, 63) or y in (0, 63)) and any(f[y][x])]
    if lit:
        problems.append("%s: %d lit pixels on the covered edge, e.g. %s" % (name, len(lit), lit[:4]))


def decode(f):
    d = tempfile.mkdtemp()
    im = Image.new("RGB", (64 * 6, 64 * 6))
    for y, row in enumerate(f):
        for x, c in enumerate(row):
            im.paste(c, (x * 6, y * 6, x * 6 + 6, y * 6 + 6))
    path = os.path.join(d, "f.png")
    im.save(path)
    out = subprocess.run(["zbarimg", "-q", "--raw", path], capture_output=True, text=True).stdout
    shutil.rmtree(d, ignore_errors=True)
    return out[:-1] if out.endswith("\n") else out


T2 = [{"name": "Team A", "players": ["AL", "BOBBY"]}, {"name": "Team B", "players": ["CY", "DIANA"]}]
T1 = [{"name": "Team A", "players": ["AL"]}, {"name": "Team B", "players": ["CY"]}]


def scenario(name, steps):
    b = Board()
    frames = []
    for s in steps:
        if s[0] == "api":
            b.api(s[1], s[2] if len(s) > 2 else {})
        elif s[0] == "press":  # a clicker press: single, double or long
            b.send({"op": "press", "p": s[1]})
        elif s[0] == "wait":
            b.wait(s[1])
        elif s[0] == "frame":
            f, turn = b.frame(**(s[1] if len(s) > 1 else {}))
            check_edge(f, name)
            frames.append(f)
            if turn in ("wifi", "url") and len(s) > 2:
                got = decode(f)
                if got != s[2]:
                    problems.append("%s: QR decoded %r, wanted %r" % (name, got, s[2]))
    print(save(frames, name))
    b.close()


def main():
    scenario("start", [("frame", {}, "WIFI:T:WPA;S:scoreboard;P:scoreboard;;"), ("wait", 8),
                       ("frame", {}, "http://192.168.4.1/"), ("wait", 8), ("frame",),
                       ("frame", {"mode": "station", "ip": "192.168.1.40"}, "http://192.168.1.40/")])
    scenario("pickle", [("api", "/api/match", {"cfg": {"sport": "pickleball", "mode": "doubles"}, "teams": T2}),
                        ("wait", 0.5), ("frame",), ("wait", 3), ("frame",),
                        ("api", "/api/rally", {"team": 0}), ("wait", 0.05), ("frame",), ("wait", 0.25), ("frame",),
                        ("wait", 1), ("frame",),
                        ("api", "/api/rally", {"team": 1}), ("wait", 0.1), ("frame",),
                        ("api", "/api/rally", {"team": 1}), ("wait", 0.1), ("frame",), ("wait", 3), ("frame",)])
    scenario("pickle_game", [("api", "/api/match", {"cfg": {"sport": "pickleball", "mode": "singles", "games": 3},
                                                    "teams": T1}), ("wait", 3)]
             + [s for _ in range(10) for s in (("api", "/api/rally", {"team": 0}), ("wait", 1))]
             + [("frame",), ("api", "/api/rally", {"team": 0}), ("wait", 0.2), ("frame",), ("wait", 0.6), ("frame",),
                ("wait", 2), ("frame",)])
    scenario("tennis", [("api", "/api/match", {"cfg": {"sport": "tennis", "mode": "doubles"}, "teams": T2}),
                        ("wait", 3), ("frame",)]
             + [s for _ in range(4) for s in (("api", "/api/rally", {"team": 0}), ("wait", 0.5))]
             + [("frame",), ("wait", 1.5), ("frame",), ("wait", 8), ("frame",)])
    scenario("timed", [("api", "/api/match", {"cfg": {"sport": "timed", "preset": "basketball"},
                                              "teams": [{"name": "Home", "players": []}, {"name": "Away", "players": []}]}),
                       ("wait", 3), ("api", "/api/rally", {"team": 0, "n": 3}), ("wait", 1), ("frame",),
                       ("api", "/api/clock", {"action": "start"}), ("wait", 5), ("frame",)])
    scenario("volley", [("api", "/api/match", {"cfg": {"sport": "volleyball", "variant": "beach"}, "teams": T2}),
                        ("wait", 3), ("frame",), ("api", "/api/rally", {"team": 1}), ("wait", 0.1), ("frame",)])
    # the end of a match: MATCH, OVER, the winner's name, WINS (1.5 s each), after the match animation
    scenario("match_over", [("api", "/api/match", {"cfg": {"sport": "pickleball", "scoring": "rally", "points": 11},
                                                   "teams": T2}), ("wait", 3)] +
             [("api", "/api/rally", {"team": 1})] * 11 + [("wait", 3)] + [("frame",), ("wait", 1.5)] * 4)
    # the clicker's setup before the first rally: the players' places (press: next, hold: back), a double press,
    # then the serving team (press: swap), a double press to play. No score while it's on.
    scenario("setup", [("api", "/api/match", {"cfg": {"sport": "pickleball", "mode": "doubles"}, "teams": T2}),
                       ("wait", 3), ("frame",), ("press", "single"), ("wait", 0.5), ("frame",),
                       ("press", "single"), ("press", "single"), ("press", "single"), ("press", "single"), ("frame",),
                       ("press", "double"), ("wait", 0.5), ("frame",), ("press", "single"), ("frame",),
                       ("press", "double"), ("wait", 0.3), ("frame",), ("wait", 1.2), ("frame",)])
    for p in problems:
        print("PROBLEM:", p)
    print("%d problems" % len(problems))
    sys.exit(1 if problems else 0)


if __name__ == "__main__":
    main()
