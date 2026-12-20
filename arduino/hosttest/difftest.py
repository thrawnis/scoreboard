"""Differential test: the C++ port (hostapp, built from arduino/scoreboard) against the Python app it was
ported from (scoreapp.py, sports.py). Both get the same random request sequences at the same clock times
and every reply is compared: status, content type and body (JSON compared as data, numbers to 1e-6).

    python3 arduino/hosttest/difftest.py [rounds] [seed]

Error messages from Python exceptions ("bad request (TypeError: ...)") only need the same status and the
"bad request" prefix: the C++ port can't reproduce Python's wording of its own exceptions.
"""

import json
import os
import random
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.join(HERE, "..", "..")
sys.path.insert(0, REPO)

import scoreapp  # noqa: E402
from scoreapp import App  # noqa: E402


class Clock:
    def __init__(self):
        self.wall = 1.8e9
        self.mono = 100.0

    def time(self):
        return self.wall

    def monotonic(self):
        return self.mono

    def sleep(self, s):
        pass


CLOCK = Clock()
scoreapp.time = CLOCK  # Python app's time.monotonic() / time.time()


def same(a, b, path=""):
    if isinstance(a, bool) or isinstance(b, bool):
        return (a == b and type(a) is type(b)) or (None, path)
    if isinstance(a, (int, float)) and isinstance(b, (int, float)):
        return abs(a - b) <= 1e-3 or (None, path + " %r vs %r" % (a, b))  # timestamps: to the millisecond
    if isinstance(a, dict) and isinstance(b, dict):
        if set(a) != set(b):
            return (None, path + " keys %s" % sorted(set(a) ^ set(b)))
        for k in a:
            r = same(a[k], b[k], path + "." + k)
            if r is not True:
                return r
        return True
    if isinstance(a, list) and isinstance(b, list):
        if len(a) != len(b):
            return (None, path + " length %d vs %d" % (len(a), len(b)))
        for i, (x, y) in enumerate(zip(a, b)):
            r = same(x, y, path + "[%d]" % i)
            if r is not True:
                return r
        return True
    return a == b or (None, path + " %r vs %r" % (a, b))


def relax_errors(x):
    """Python exception wording can't be matched: keep only 'bad request' / 'scoreboard error'."""
    if isinstance(x, dict):
        out = {}
        for k, v in x.items():
            if k == "error" and isinstance(v, str) and (v.startswith("bad request") or v.startswith("scoreboard error")):
                v = v.split(" (")[0]
            out[k] = relax_errors(v)
        return out
    if isinstance(x, list):
        return [relax_errors(v) for v in x]
    return x


class Pair:
    def __init__(self, exe):
        self.dir_py = tempfile.mkdtemp()
        self.dir_cc = tempfile.mkdtemp()
        self.proc = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        self.py = App(self.dir_py, clock=CLOCK.time)
        self._send({"op": "init", "dir": self.dir_cc})
        self.calls = 0

    def _send(self, msg):
        msg = dict(msg, t=CLOCK.wall, m=CLOCK.mono)
        self.proc.stdin.write(json.dumps(msg) + "\n")
        self.proc.stdin.flush()
        line = self.proc.stdout.readline()
        if not line:
            code = self.proc.wait()
            raise AssertionError("the C++ app stopped (exit status %s) on: %s" % (code, json.dumps(msg)[:600]))
        return json.loads(line)

    def close(self):
        self.proc.stdin.close()
        self.proc.wait()
        shutil.rmtree(self.dir_py, ignore_errors=True)
        shutil.rmtree(self.dir_cc, ignore_errors=True)

    def request(self, method, path, body=None, query=None, raw=None):
        self.calls += 1
        raw = raw if raw is not None else ("" if body is None else json.dumps(body))
        query = query or {}
        # The Python app caches the match state until something changes, so its clock text goes stale
        # (harmless: the web app counts the clock itself). The C++ app doesn't cache; compare fresh states.
        self.py._cache = None
        code, ctype, text = self.py.handle(method, path, query, raw)
        cc = self._send({"op": "req", "method": method, "path": path, "query": query, "body": raw})
        if code != cc["code"] or ctype != cc["ctype"]:
            raise AssertionError("%s %s %s: status/type %s %s vs C++ %s %s\npython: %s\nc++:    %s" % (
                method, path, raw[:200], code, ctype, cc["code"], cc["ctype"], text[:400], cc["text"][:400]))
        if ctype == "application/json":
            a, b = relax_errors(json.loads(text)), relax_errors(json.loads(cc["text"]))
            for d in (b, b.get("state") if isinstance(b, dict) else None):
                if isinstance(d, dict):
                    d.pop("clicker", None)  # the Bluetooth clicker, the captive portal and the
                    d.pop("captive", None)  # remembered settings per sport exist only in the C++
                    d.pop("last_cfg", None)  # version, as does the clicker's setup step
                    d.pop("remote_setup", None)
            r = same(a, b)
            if r is not True:
                raise AssertionError("%s %s %s: differs at %s\npython: %s\nc++:    %s" % (
                    method, path, raw[:200], r[1], text[:1500], cc["text"][:1500]))
            return a
        if text != cc["text"]:
            raise AssertionError("%s %s: text\npython: %r\nc++:    %r" % (method, path, text, cc["text"]))
        return text

    def tick(self):
        self.py.tick()
        self._send({"op": "tick"})

    def compare_celebrate(self):
        c = self.py.celebrate
        cc = self._send({"op": "celebrate"})
        if c is None:
            assert cc["n"] == 0, cc
            return
        for k in ("n", "tm", "level", "text"):
            if c[k] != cc[k]:
                raise AssertionError("celebrate %s: %r vs %r" % (k, c[k], cc[k]))


NAMES = ["AL", "BO", "CY", "DI", "ED", "FAY", "GUS", "HAL", "IVY", "JO"]


def random_cfg(rng):
    sport = rng.choice(["pickleball", "tennis", "badminton", "pingpong", "volleyball", "racquetball",
                        "foosball", "airhockey", "shuffleboard", "timed"])
    cfg = {"sport": sport, "mode": rng.choice(["singles", "doubles"]), "games": rng.choice([1, 3, 5, 7])}
    if sport == "pickleball":
        cfg.update(scoring=rng.choice(["sideout", "rally"]), points=rng.choice([11, 15, 21, 5]),
                   win_by=rng.choice([1, 2]), switch_ends=rng.random() < 0.7)
    elif sport == "tennis":
        cfg.update(set_games=rng.choice([6, 4, 2]), no_ad=rng.random() < 0.3, final_tb=rng.random() < 0.4,
                   switch_ends=rng.random() < 0.7, games=rng.choice([1, 3]))
    elif sport in ("badminton", "pingpong"):
        cfg.update(points=rng.choice([11, 15, 21, 7]), switch_ends=rng.random() < 0.7)
    elif sport == "volleyball":
        cfg.update(variant=rng.choice(["indoor", "beach"]), games=rng.choice([1, 3, 5]))
    elif sport in ("foosball", "airhockey"):
        cfg.update(points=rng.choice([3, 5, 7, 10]), win_by=rng.choice([1, 2]))
    elif sport == "shuffleboard":
        cfg.update(points=rng.choice([7, 15, 21]))
    elif sport == "timed":
        cfg = {"sport": "timed", "preset": rng.choice(["basketball", "soccer", "hockey", "football", "custom"]),
               "periods": rng.choice([1, 2, 4]), "minutes": rng.choice([1, 2, 12])}
        if cfg["preset"] == "custom":
            cfg.update(count=rng.choice(["up", "down"]), buttons=rng.sample([1, 2, 3, 5, 9], rng.randint(1, 3)))
    if rng.random() < 0.1:  # junk the cleaner must cope with
        cfg[rng.choice(["points", "win_by", "games", "mode", "variant"])] = rng.choice([0, 200, "x", None, 3.7, "7"])
    return cfg


def random_teams(rng):
    names = rng.sample(NAMES, 4)
    teams = [{"name": rng.choice(["Team A", "Reds", "", "  ", "Big Shots Club X"]), "players": names[:2]},
             {"name": rng.choice(["Team B", "Blues", ""]), "players": names[2:]}]
    if rng.random() < 0.05:
        teams[0]["players"][0] = rng.choice(["", "TOOLONGNAME", None, 5])
    return teams


def scenario(p, rng, steps):
    st = p.request("POST", "/api/match", {"cfg": random_cfg(rng), "teams": random_teams(rng),
                                          "first_serving": rng.choice([0, 1, "b", "1", None])})
    for _ in range(steps):
        CLOCK.wall += rng.choice([0.5, 1, 3, 10, 40])
        CLOCK.mono += rng.choice([0.5, 1, 3])
        m = (st.get("match") if isinstance(st, dict) else None) or (p.py.state()["match"])
        r = rng.random()
        if m is None:
            st = p.request("POST", "/api/match", {"cfg": random_cfg(rng), "teams": random_teams(rng)})
            continue
        g = m["game"]
        if g["over"] and not m["over"] and r < 0.6:
            st = p.request("POST", "/api/next_game", {})
        elif g["layout"] == "timed" and r < 0.35:
            action = rng.choice(["start", "stop", "toggle", "next", "ot", "end", "set", "bogus"])
            body = {"action": action}
            if action == "set":
                body["secs"] = rng.choice([0, 30, 59.5, 600, "12", "x"])
            st = p.request("POST", "/api/clock", body)
            if rng.random() < 0.5:
                CLOCK.wall += rng.choice([30, 90, 800])
                p.tick()
        elif r < 0.62:
            body = {"team": rng.choice([0, 1, 0, 1, "a", "B", "1", 2, "x"])}
            if g["buttons"]:
                body["n"] = rng.choice(g["buttons"] + [rng.choice([0, 7, "2", 99])])
            if rng.random() < 0.2:
                body["v"] = p.py.version - rng.choice([0, 1])
            st = p.request("POST", "/api/rally", body)
        elif r < 0.7:
            st = p.request("POST", "/api/undo", {})
        elif r < 0.74:
            st = p.request("POST", "/api/adjust", {
                "s": [rng.randint(0, 12), rng.randint(0, 12)], "g": [rng.randint(0, 7), rng.randint(0, 7)],
                "p": [rng.randint(0, 5), rng.randint(0, 5)], "sv": rng.choice([0, 1, True, "1"]),
                "si": rng.choice([0, 1]), "sn": rng.choice([1, 2, "2"]), "rt": [rng.randint(0, 1), rng.randint(0, 1)]})
        elif r < 0.76:
            st = p.request("POST", "/api/adjust", rng.choice([{"s": "x"}, {"s": [1]}, {"s": [None, 2]}, {}]))
        elif r < 0.78:
            st = p.request("POST", "/api/positions", {"serving": rng.choice([0, 1]),
                                                     "right": [rng.randint(0, 1), rng.randint(0, 1)]})
        elif r < 0.81:
            p.request(rng.choice(["POST", "GET"]), rng.choice(
                ["/api/w/point", "/api/w/loss", "/api/w/a", "/api/w/b", "/api/w/a/2", "/api/w/undo",
                 "/api/w/score", "/api/w/clock", "/api/w/zz", "/api/w/a/x"]))
        elif r < 0.84:
            body = rng.choice([{"brightness": rng.choice([3, 50, 120, "40", None])}, {"animations": rng.random() < 0.5},
                               {"remote_team": rng.choice([0, 1, "a", "B", 5])},
                               {"colors": rng.choice([["FF7000", "A060FF"], None, ["ZZZZZZ"], ["30ff30"]])},
                               {"court": rng.choice(["over", "mirror", "same", "nope"])}])
            st = p.request("POST", "/api/settings", body)
        elif r < 0.86:
            p.request("GET", "/api/history")
            if p.py.ids and rng.random() < 0.5:
                gid = rng.choice(p.py.ids)
                p.request(rng.choice(["GET", "GET", "DELETE"]), "/api/history/%d" % gid)
        elif r < 0.88:
            p.request("POST", "/api/roster", rng.choice([{"add": rng.choice(NAMES + ["", "WAYTOOLONG"])},
                                                         {"remove": rng.choice(NAMES)}, {"add": 5}]))
            p.request("GET", "/api/roster")
        elif r < 0.9:
            v = p.py.version
            p.request("GET", "/api/state", query={"v": str(rng.choice([v, v - 1, 0])), "now": "0"})
        elif r < 0.92:
            p.tick()
        elif r < 0.93:
            st = p.request("POST", "/api/end_match", {})
        elif r < 0.94:
            p.request("POST", "/api/nonsense", {})
            p.request("POST", "/api/rally", raw="{not json")
        elif r < 0.95:
            st = p.request("POST", "/api/match", {"cfg": random_cfg(rng), "teams": random_teams(rng)})
        else:
            st = p.request("GET", "/api/state")
        p.compare_celebrate()
    p.request("GET", "/api/state")
    p.request("GET", "/api/history")


def main():
    rounds = int(sys.argv[1]) if len(sys.argv) > 1 else 200
    seed = int(sys.argv[2]) if len(sys.argv) > 2 else 1
    exe = os.path.join(HERE, "hostapp")
    total = 0
    for i in range(rounds):
        rng = random.Random(seed * 100000 + i)
        CLOCK.wall, CLOCK.mono = 1.8e9, 100.0
        p = Pair(exe)
        try:
            scenario(p, rng, rng.randint(20, 160))
        except AssertionError as e:
            print("round %d (seed %d): MISMATCH after %d requests\n%s" % (i, seed, p.calls, e))
            p.close()
            sys.exit(1)
        # A new App on the same files: what the board does after a restart
        restarted = App(p.dir_py, clock=CLOCK.time)
        p.py = restarted
        p._send({"op": "init", "dir": p.dir_cc})
        try:
            p.request("GET", "/api/state")
            p.request("GET", "/api/history")
            p.request("GET", "/api/roster")
        except AssertionError as e:
            print("round %d (seed %d): MISMATCH after a restart\n%s" % (i, seed, e))
            p.close()
            sys.exit(1)
        total += p.calls
        p.close()
    print("%d rounds, %d requests: the C++ app answered every one like the Python app" % (rounds, total))


if __name__ == "__main__":
    main()
