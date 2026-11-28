# Scoreboard application: match state, game history storage and the HTTP API.
# Platform independent: code.py runs it on CircuitPython, and the tests in tests/ run it on CPython.
#
# Files under data_dir:
#   current.json      match in progress (Match.d)
#   games/g<id>.json  full game record with its change history
#   games/s<id>.json  that game's summary, for the history list (only the ids are kept in RAM; a summary
#                     held in RAM took about 2.5 KB on the board). index.json, which held all of the
#                     summaries, is replaced by these on the first start with this code.
#   meta.json         id counter and board settings
#   roster.json       remembered player names, most recently used first
#   wifi.json         Wi-Fi network to join

import json
import os
import time

import colors
from sports import SPORTS, Match, clean_cfg, player_error, teams_error

HISTORY_MAX = 20  # games kept in the history (on flash; RAM holds only their ids)
ROSTER_MAX = 30  # remembered player names
SAVE_DELAY = 2  # seconds; coalesces bursts of taps into one flash write


def _exists(path):
    try:
        os.stat(path)
        return True
    except OSError:
        return False


CHUNK = 512  # the largest piece of JSON text made at once (RAM is fragmented: big blocks may not exist)


def _pieces(obj):
    if isinstance(obj, dict):
        yield "{"
        first = True
        for k, v in obj.items():
            yield ("" if first else ",") + json.dumps(str(k)) + ":"
            first = False
            yield from _pieces(v)
        yield "}"
    elif isinstance(obj, (list, tuple)):
        yield "["
        for i, v in enumerate(obj):
            if i:
                yield ","
            yield from _pieces(v)
        yield "]"
    else:
        yield json.dumps(obj)


def iter_json(obj, size=CHUNK):
    """`obj` as JSON text, in pieces of about `size` characters: the same text as json.dumps(obj) without
    ever holding all of it. On the Pico a reply or a save file of a few KB as one string can fail with
    MemoryError although plenty of RAM is free, because no free block is that big."""
    buf, n = [], 0
    for piece in _pieces(obj):
        buf.append(piece)
        n += len(piece)
        if n >= size:
            yield "".join(buf)
            buf, n = [], 0
    if buf:
        yield "".join(buf)


class RawBody:
    """A reply that is already JSON text, as an iterable of pieces (sent as they come)."""

    def __init__(self, pieces):
        self.pieces = pieces

    def __iter__(self):
        return iter(self.pieces)


class FileBody(RawBody):
    """A reply that is a file's contents (a saved game, already JSON), sent in pieces."""

    def __init__(self, path):
        self.path = path

    def __iter__(self):
        with open(self.path) as f:
            while True:
                piece = f.read(CHUNK)
                if not piece:
                    return
                yield piece


def _read_json(path, default=None):
    # _write_json removes the old file before renaming the new one into place (FAT can't rename over a
    # file). If the power went in between, only the .tmp copy is left, and it is complete: use it.
    for p in (path, path + ".tmp"):
        try:
            with open(p) as f:
                return json.load(f)  # parses from the file: no copy of all of its text in RAM
        except (OSError, ValueError):
            pass
    return default


def _write_json(path, obj):
    tmp = path + ".tmp"
    with open(tmp, "w") as f:
        for piece in iter_json(obj):
            f.write(piece)
    try:
        os.remove(path)
    except OSError:
        pass
    os.rename(tmp, path)


class ApiError(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code
        self.message = message


class App:
    def __init__(self, data_dir, clock=time.time, set_clock=None, net_info=None, reboot=None):
        self.dir = data_dir.rstrip("/")
        self.clock = clock
        self.set_clock = set_clock
        self.net_info = net_info or (lambda: {})
        self.reboot = reboot
        self.version = 1
        self.alert = None
        self.save_due = None
        self.reboot_due = None
        self.celebrate = None  # last scoring event, for the board's animation
        self._cache = None  # (version, match state) - replaying for previews isn't free
        self.synced = set_clock is None  # host clocks are already right
        self.unsynced_ids = []  # games saved this boot before the clock was set
        self.writable = True
        try:
            for d in (self.dir, self.dir + "/games"):
                if not _exists(d):
                    os.mkdir(d)
        except OSError:
            self.writable = False

        self.meta = _read_json(self._p("meta.json"), None) or {"next_id": 1, "brightness": 100}
        self.ids = self._load_history()  # saved games, newest first
        self._trim_history()  # e.g. a board updated from when 100 games were kept
        self.match = None
        cur = _read_json(self._p("current.json"), None)
        if cur and (cur.get("cfg") or {}).get("sport", "pickleball") not in SPORTS:
            cur = None  # a match from a sport that has since been removed (e.g. the 2-6 team scorer)
        if cur:
            try:
                self.match = Match(cur)
            except (KeyError, TypeError, ValueError, IndexError):
                self.match = None
        self.roster = _read_json(self._p("roster.json"), None)
        if not isinstance(self.roster, list):
            self.roster = self._seed_roster()
        # Never hand out an id that's already used, even if meta.json was lost: a new game would
        # otherwise overwrite an old one in the history.
        used = list(self.ids) + ([self.match.d["id"], self.match.d["cur"]["id"]] if self.match else [])
        self.meta["next_id"] = max([self.meta.get("next_id", 1)] + [i + 1 for i in used])
        self._save_meta()

    # ---------------------------------------------------------------- storage

    def _p(self, name):
        return self.dir + "/" + name

    def _game_path(self, gid):
        return self._p("games/g%05d.json" % gid)

    def _summary_path(self, gid):
        return self._p("games/s%05d.json" % gid)

    def _write(self, path, obj):
        try:
            _write_json(path, obj)
            self.writable = True
        except OSError:
            self.writable = False

    def _save_meta(self):
        self._write(self._p("meta.json"), self.meta)

    # ---------------------------------------------------------------- remembered player names

    def _seed_roster(self):
        """First start with this feature: begin with the names already used in the current match and history."""
        found = []
        teams_lists = [self.match.d["teams"]] if self.match else []
        for gid in self.ids:
            s = _read_json(self._summary_path(gid), None)
            if s:
                teams_lists.append(s.get("teams") or [])
        for teams in teams_lists:
            for t in teams:
                for p in t.get("players", []):
                    if (isinstance(p, str) and player_error(p) is None and p.upper() not in ("P1", "P2")
                            and p.upper() not in [f.upper() for f in found]):
                        found.append(p)
        return found[:ROSTER_MAX]

    def _remember(self, names):
        """Add player names to the front of the remembered list (most recently used first)."""
        keep = list(self.roster)
        for name in reversed(names):
            if not isinstance(name, str):
                continue
            name = name.strip().upper()  # names are shown and stored upper-case everywhere else
            if player_error(name) is not None or name in ("P1", "P2"):
                continue
            keep = [name] + [k for k in keep if k.upper() != name.upper()]
        keep = keep[:ROSTER_MAX]
        if keep != self.roster:
            self.roster = keep
            self._write(self._p("roster.json"), keep)

    def _forget(self, name):
        gone = str(name).strip().upper()
        keep = [k for k in self.roster if k.upper() != gone]
        if keep != self.roster:
            self.roster = keep
            self._write(self._p("roster.json"), keep)

    def _new_id(self):
        gid = self.meta["next_id"]
        self.meta["next_id"] = gid + 1
        self._save_meta()
        return gid

    def _load_history(self):
        """The saved games' ids, newest first, from the files in games/. A game without its summary file
        (saved by older code, which kept every summary in index.json) gets one made from its record, so
        index.json is no longer needed and is removed."""
        try:
            names = os.listdir(self._p("games"))
        except OSError:
            return []
        games, summaries = set(), set()
        for name in names:
            if name.endswith(".json") and name[:1] in ("g", "s") and name[1:-5].isdigit():
                (games if name[0] == "g" else summaries).add(int(name[1:-5]))
        for gid in summaries - games:  # a summary whose game was deleted
            self._remove(self._summary_path(gid))
        for gid in sorted(games - summaries):
            rec = _read_json(self._game_path(gid))
            if rec:
                self._write(self._summary_path(gid), self._summary(rec))
            else:
                games.discard(gid)
        for old in ("index.json", "index.json.tmp"):
            self._remove(self._p(old))
        return sorted(games, reverse=True)  # _trim_history() drops what's beyond HISTORY_MAX, files included

    @staticmethod
    def _summary(rec):
        cfg = rec["cfg"]
        return {
            "id": rec["id"],
            "sport": cfg.get("sport", "pickleball"),
            "preset": cfg.get("preset"),
            "variant": cfg.get("variant"),
            "match": rec["match"],
            "n": rec["n"],
            "games": cfg["games"],
            "mode": cfg.get("mode"),
            "scoring": cfg.get("scoring"),
            "teams": rec["teams"],
            "start": rec["start"],
            "end": rec["end"],
            "score": rec["score"],
            "winner": rec["winner"],
            "status": rec["status"],
            "changes": len(rec["events"]),
        }

    def _save_record(self, status):
        m = self.match
        cur = m.d["cur"]
        g = m.game
        rec = {
            "id": cur["id"],
            "match": m.d["id"],
            "n": cur["n"],
            "cfg": m.d["cfg"],
            "teams": m.d["teams"],
            "start": cur["start"],
            "end": self.clock(),
            "score": g.unit_score(),
            "winner": g.winner,
            "first_serving": g.first_serving,
            "status": status,
            "events": cur["events"],
        }
        self._write(self._game_path(rec["id"]), rec)
        self._write(self._summary_path(rec["id"]), self._summary(rec))
        if not self.synced:
            self.unsynced_ids.append(rec["id"])
        self.ids = sorted([i for i in self.ids if i != rec["id"]] + [rec["id"]], reverse=True)
        self._trim_history()

    def _trim_history(self):
        """Keep only the newest HISTORY_MAX games, deleting the older files."""
        for old in self.ids[HISTORY_MAX:]:
            self._remove(self._game_path(old))
            self._remove(self._summary_path(old))
        self.ids = self.ids[:HISTORY_MAX]

    def _delete_record(self, gid):
        self._remove(self._game_path(gid))
        self._remove(self._summary_path(gid))
        self.ids = [i for i in self.ids if i != gid]

    def _history_body(self):
        """GET /api/history, {"games": [summary, ...], "max": N}, sent from the summary files one piece at a
        time: the list is never held in RAM."""
        yield '{"max":%d,"games":[' % HISTORY_MAX
        first = True
        for gid in list(self.ids):
            path = self._summary_path(gid)
            if not _exists(path):
                continue
            if not first:
                yield ","
            first = False
            yield from FileBody(path)
        yield "]}"

    def _remove(self, path):
        try:
            os.remove(path)
        except OSError:
            pass

    def _changed(self, save_now=False):
        self.version += 1
        if save_now:
            self.flush()
        else:
            self.save_due = time.monotonic() + SAVE_DELAY

    def _settings_changed(self):
        # A setting (already saved in meta.json) changed: phones and the board redraw from the new
        # version. Unlike _changed() this doesn't rewrite the match file, which didn't change.
        self.version += 1

    def flush(self):
        self.save_due = None
        if self.match:
            self._write(self._p("current.json"), self.match.d)
        else:
            self._remove(self._p("current.json"))

    def tick(self):
        """Call regularly from the main loop."""
        if self.save_due is not None and time.monotonic() >= self.save_due:
            self.flush()
        g = self.match.game if self.match else None
        if g is not None and g.layout == "timed" and g.expired(self.clock()):
            try:
                self._event({"k": "cexp"})  # the period's clock ran out
            except ApiError:
                pass
        if self.alert and self.clock() >= self.alert["until"]:
            self.alert = None
            self.version += 1
        if self.reboot_due is not None and time.monotonic() >= self.reboot_due:
            self.reboot_due = None
            self.flush()
            if self.reboot:
                self.reboot()

    # ---------------------------------------------------------------- time

    def sync_time(self, now):
        """Adopt a client's clock when ours is unset (the Pico has no RTC battery)."""
        try:
            now = float(now)
        except (TypeError, ValueError):
            return
        if now < 1.6e9 or self.set_clock is None:
            return
        delta = now - self.clock()
        if abs(delta) < 3:
            self.synced = True
            return
        was_unset = self.clock() < 1.6e9
        self.set_clock(now)
        if was_unset and not self.synced and self.match:
            # Times logged before the first sync used the unset clock; shift them.
            # Times restored from an earlier, synced boot are already right.
            cur = self.match.d["cur"]
            if cur["start"] < 1.6e9:
                cur["start"] += delta
            for e in cur["events"]:
                if e["t"] < 1.6e9:
                    e["t"] += delta
            self.match.rebuild()
        if was_unset and not self.synced:
            self._shift_records(delta)
            self._cache = None
            self.version += 1
        if self.alert:
            self.alert["until"] += delta
            self.version += 1  # phones that only fetch changes must see the alert's new end time
        self.synced = True

    def _shift_records(self, delta):
        for gid in self.unsynced_ids:
            rec = _read_json(self._game_path(gid))
            if not rec:
                continue
            rec["start"] += delta
            rec["end"] += delta
            for e in rec["events"]:
                e["t"] += delta
            self._write(self._game_path(gid), rec)
            self._write(self._summary_path(gid), self._summary(rec))
        self.unsynced_ids = []

    # ---------------------------------------------------------------- actions

    def _need_match(self):
        if not self.match:
            raise ApiError(400, "no match in progress")
        return self.match

    def _team(self, body):
        team = body.get("team")
        n = self.match.n_teams if self.match else 2
        if isinstance(team, str):
            low = team.lower()
            team = "ab".index(low) if low in ("a", "b") else (int(low) if low.isdigit() else None)
        if team in range(n):
            return team
        raise ApiError(400, "team must be 0-%d" % (n - 1))

    def _event(self, e):
        m = self._need_match()
        was_over = m.game.over
        was_serving = m.game.serving
        e["t"] = self.clock()
        err = m.act(e)
        if err:
            raise ApiError(400, err)
        now_over = m.game.over
        g = m.game
        if e["k"] == "r" and g.scored is not None:
            level = g.level
            if level == "unit" and m.over():
                level = "match"
            if level == "point":
                text = g.point_caption(e)
            else:
                text = {"game": "GAME", "unit": g.unit, "match": "MATCH"}[level]
            n = self.celebrate["n"] + 1 if self.celebrate else 1
            self.celebrate = {"n": n, "tm": g.scored, "level": level, "text": text}
        elif e["k"] == "r" and not g.over and g.layout == "standard":
            # Side-out scoring: the rally only moved the serve. Easy to miss on the board, so it says so.
            n = self.celebrate["n"] + 1 if self.celebrate else 1
            self.celebrate = {"n": n, "tm": g.serving, "level": "serve",
                              "text": "SIDE OUT" if g.serving != was_serving else "2ND SERVER"}
        if m.game.switch_now and not m.over():  # no reminder once the match is decided
            self.alert = {"k": "switch", "until": e["t"] + 8}
        elif self.alert and self.alert["k"] == "switch" and e["k"] in ("r", "u", "adj"):
            # The reminder is out of date: the point that called for it was undone or corrected, or play
            # has already gone on. Don't keep the score hidden behind it.
            self.alert = None
        if now_over and not was_over:
            self._save_record("final")
        elif was_over and not now_over:
            self._delete_record(m.d["cur"]["id"])
        self._changed(save_now=now_over != was_over)

    def _abandon(self):
        m = self.match
        if m and not m.game.over and m.effective():
            self._save_record("abandoned")

    def new_match(self, body):
        cfg = clean_cfg(body.get("cfg"))
        err = teams_error(body.get("teams"), cfg)
        if err:
            raise ApiError(400, err)  # before abandoning the current game
        self._abandon()
        match_id = self._new_id()
        game_id = self._new_id()
        first = 1 if body.get("first_serving") in (1, "1", "b", "B") else 0
        self.match = Match.new(match_id, game_id, body.get("cfg"), body.get("teams"), first, self.clock())
        self.alert = None
        self._changed(save_now=True)
        # From the match's cleaned teams (upper-case, placeholders like P1 already filled in), not the raw
        # request: a malformed request can't break anything here, and the list matches what's on the board.
        self._remember([p for t in self.match.d["teams"] for p in t["players"]])

    def end_match(self):
        self._abandon()
        self.match = None
        self.alert = None
        self._changed(save_now=True)

    def next_game(self):
        m = self._need_match()
        # Check before allocating an id so a refused request doesn't burn one.
        if not m.game.over:
            raise ApiError(400, "%s is not over" % m.game.unit.lower())
        if m.over():
            raise ApiError(400, "match is over")
        err = m.next_game(self._new_id(), self.clock())
        if err:
            raise ApiError(400, err)
        if self.alert and self.alert["k"] != "switch":  # a set that ended on an odd game: still switch
            self.alert = None
        self._changed(save_now=True)

    # ---------------------------------------------------------------- views

    def state(self):
        now = self.clock()
        out = {
            "v": self.version,
            "now": now,
            "synced": self.synced,
            "storage": self.writable,
            "brightness": self.meta.get("brightness", 100),
            "serpentine": self.meta.get("serpentine", True),
            "court": self.meta.get("court", "over"),
            "colors": colors.effective(self.meta.get("colors")),
            "remote_team": 1 if self.meta.get("remote_team", 1) else 0,
            "animations": self.meta.get("animations", True),
            "alert": self.alert,
            "match": None,
        }
        m = self.match
        if m and self._cache and self._cache[0] == self.version:
            out["match"] = self._cache[1]
        elif m:
            g = m.game
            cur = m.d["cur"]
            out["match"] = {
                "id": m.d["id"],
                "cfg": m.d["cfg"],
                "teams": m.d["teams"],
                "games": m.d["games"],
                "n": cur["n"],
                "won": m.games_won(),
                "need": m.need(),
                "winner": m.winner(),
                "over": m.over(),
                "sport": m.sport,
                "game": {
                    "id": cur["id"],
                    "start": cur["start"],
                    "unit": g.unit,
                    "verb": g.verb,
                    "scores": g.unit_score(),
                    "layout": g.layout,
                    "buttons": g.buttons,
                    "allow_minus": g.allow_minus,
                    "big": [g.big(t) for t in range(m.n_teams)],
                    "mid": [g.mid(t) for t in range(m.n_teams)],
                    "status": g.status(),
                    "serving": g.serving,
                    "first_serving": g.first_serving,
                    "server_idx": g.server_idx,
                    "server_num": g.server_num,
                    "show_server": g.show_server,
                    "side": g.side(),
                    "right": list(g.right),  # a copy: badge() below tries points out on the live list
                    "positions": g.positions(),
                    "call": g.call(),
                    "callsub": m.callsub(),
                    "winner": g.winner,
                    "over": g.over,
                    "clock": g.clock(now),
                    "last_t": g.last_t,
                    "rallies": g.rallies,
                    "can_setup": g.rallies == 0 and g.unit_score() == [0] * m.n_teams,
                    "setup_label": g.setup_label,
                    "effect": [g.effect(t) for t in range(m.n_teams)],
                    "badge": [m.badge(t) for t in range(m.n_teams)],
                    "adjust": g.adjust_spec(),
                    "undo": m.undo_label(),
                    "changes": len(cur["events"]),
                },
            }
            self._cache = (self.version, out["match"])
        return out

    def watch_text(self):
        m = self.match
        if not m:
            return "No match in progress"
        g = m.game
        t = m.d["teams"]
        lines = ["%s %s - %s %s" % (t[0]["name"], g.big(0), g.big(1), t[1]["name"])]
        if g.mid(0) is not None:
            lines.append("Games %s-%s" % (g.mid(0), g.mid(1)))
        clock = g.clock(self.clock())
        if clock and not g.over:
            lines.append("%s %s%s" % (clock["period_text"], clock["text"], "" if clock["running"] else " (stopped)"))
        if g.over:
            if g.winner is None:
                lines.append("Final: tie")
            else:
                lines.append("%s wins the %s" % (t[g.winner]["name"], "match" if m.over() else g.unit.lower()))
        elif not clock:
            lines.append("%s  %s" % (g.call(), m.callsub()))
        return "\n".join(lines)

    # ---------------------------------------------------------------- HTTP

    def handle(self, method, path, query, raw_body):
        """Returns (status_code, content_type, body_text): for the serial console and the tests."""
        code, ctype, body = self.handle_stream(method, path, query, raw_body)
        return code, ctype, "".join(body)

    def handle_stream(self, method, path, query, raw_body):
        """Returns (status_code, content_type, body) where body is an iterable of text pieces: the web
        server sends them one by one, so no reply is ever built whole."""
        try:
            body = json.loads(raw_body) if raw_body else {}
            if not isinstance(body, dict):
                body = {}
        except ValueError:
            return 400, "application/json", iter_json({"error": "invalid JSON"})
        now = body.get("now") or (query or {}).get("now")
        if now:
            self.sync_time(now)
        try:
            ctype, payload = self._route(method, path.rstrip("/"), body, query or {})
        except ApiError as err:
            return self._error(err.code, err.message)
        except (TypeError, ValueError, KeyError, IndexError, AttributeError) as err:
            # A well-formed request with a malformed value (e.g. {"brightness": null}), or a bug: refuse it.
            # Letting it escape would stop code.py's main loop, and with it the whole scoreboard.
            return self._error(400, "bad request (%s: %s)" % (type(err).__name__, err))
        except MemoryError:
            raise  # code.py frees memory, and restarts the board if that doesn't help
        except Exception as err:  # anything else is a bug: say so instead of answering nothing
            return self._error(500, "scoreboard error (%s: %s)" % (type(err).__name__, err))
        if isinstance(payload, str):
            return 200, ctype, (payload,)
        if isinstance(payload, RawBody):
            return 200, ctype, payload
        return 200, ctype, iter_json(payload)

    def _error(self, code, message):
        """An error reply, with the current state when it can be built: a bug in state() itself must not
        stop every request from being answered (the phone could then do nothing at all)."""
        out = {"error": message}
        try:
            out["state"] = self.state()
        except MemoryError:
            raise
        except Exception:
            pass
        return code, "application/json", iter_json(out)

    def _route(self, method, path, body, query):
        js = "application/json"
        if path.startswith("/api/w/") and (method == "POST" or path in ("/api/w/point", "/api/w/loss")):
            # Minimal endpoints for Apple Watch / Siri Shortcuts: plain-text reply.
            what = path[7:]
            try:
                bits = what.split("/")
                if what in ("point", "loss"):
                    # For a one- or two-button remote: "point" is a rally won by the remote's team (the
                    # Settings choice), "loss" a rally won by the other team. (GET works too, for simple
                    # button apps.)
                    g = self._need_match().game
                    if g.layout != "standard":
                        raise ApiError(400, "the remote needs a two-team rally game")
                    mine = 1 if self.meta.get("remote_team", 1) else 0
                    self._event({"k": "r", "tm": mine if what == "point" else 1 - mine})
                elif what == "undo":
                    self._event({"k": "u"})
                elif what == "clock":
                    g = self._need_match().game
                    if g.layout != "timed":
                        raise ApiError(400, "no game clock in this sport")
                    self._event({"k": "cp" if g.running else "cs"})
                elif bits[0] in ("a", "b"):
                    # /api/w/a scores the first button's value; /api/w/a/3 scores 3
                    e = {"k": "r", "tm": self._team({"team": bits[0]})}
                    g = self._need_match().game
                    if g.buttons is not None:
                        e["n"] = int(bits[1]) if len(bits) > 1 else g.buttons[0]
                    self._event(e)
                elif what != "score":
                    raise ApiError(404, "unknown action")
            except ApiError as err:
                return "text/plain", "%s\n%s" % (err.message, self.watch_text())
            return "text/plain", self.watch_text()

        if method == "GET" and path == "/api/state":
            # Phones ask every second. When nothing changed since the version they have, a few bytes say
            # so instead of the whole state (it was 2-3 KB a second per phone).
            try:
                have = int(query.get("v") or 0)
            except (TypeError, ValueError):
                have = 0
            if have and have == self.version:
                return js, {"v": self.version, "now": self.clock(), "same": True}
            return js, self.state()

        if method == "POST":
            if "v" in body and body["v"] != self.version:
                raise ApiError(409, "the score changed on another device; check it and try again")
            if path == "/api/rally":
                e = {"k": "r", "tm": self._team(body)}
                if "n" in body:
                    e["n"] = int(body["n"])
                self._event(e)
            elif path == "/api/clock":
                g = self._need_match().game
                kinds = {"start": "cs", "stop": "cp", "set": "cset", "next": "cper", "ot": "cot", "end": "cend"}
                action = body.get("action")
                if action == "toggle":
                    action = "stop" if getattr(g, "running", False) else "start"
                if g.layout != "timed" or action not in kinds:
                    raise ApiError(400, "unknown clock action")
                e = {"k": kinds[action]}
                if action == "set":
                    e["secs"] = float(body.get("secs", 0))
                self._event(e)
            elif path == "/api/undo":
                self._event({"k": "u"})
            elif path == "/api/positions":
                right = body.get("right") or [0, 0]
                self._event({"k": "pos", "sv": 1 if body.get("serving") else 0,
                             "rt": [1 if right[0] else 0, 1 if right[1] else 0]})
            elif path == "/api/adjust":
                e = {"k": "adj", "sv": 0, "si": 0, "sn": 1, "rt": [0, 0]}
                for key in ("s", "g", "p", "sv", "si", "sn", "rt"):
                    if key in body:
                        e[key] = body[key]
                self._event(e)
            elif path == "/api/next_game":
                self.next_game()
            elif path == "/api/match":
                self.new_match(body)
            elif path == "/api/end_match":
                self.end_match()
            elif path == "/api/settings":
                if "brightness" in body:
                    self.meta["brightness"] = max(5, min(100, int(body["brightness"])))
                    self._save_meta()
                    self._settings_changed()
                if "animations" in body:
                    self.meta["animations"] = bool(body["animations"])
                    self._save_meta()
                    self._settings_changed()
                if body.get("remote_team") in (0, 1, "a", "b", "A", "B"):
                    self.meta["remote_team"] = 1 if body["remote_team"] in (1, "b", "B") else 0
                    self._save_meta()
                    self._settings_changed()
                if "colors" in body:
                    # Team colours: a list of up to 2 palette colours ("RRGGBB"), or null for red and blue
                    picked = body["colors"]
                    if picked is None:
                        self.meta.pop("colors", None)
                    elif isinstance(picked, list) and len(picked) <= 2 and all(colors.valid(p) for p in picked):
                        self.meta["colors"] = colors.effective(picked)
                    else:
                        raise ApiError(400, "team colours must come from the palette")
                    self._save_meta()
                    self._settings_changed()
                if body.get("court") in ("over", "mirror", "same"):
                    self.meta["court"] = body["court"]  # court diagram orientation; applies at once
                    self._save_meta()
                    self._settings_changed()
                if "serpentine" in body and bool(body["serpentine"]) != self.meta.get("serpentine", True):
                    # Is the bottom panel of the stacked board mounted upside-down? Also applied at start-up.
                    self.meta["serpentine"] = bool(body["serpentine"])
                    self._save_meta()
                    self._settings_changed()
                    self.reboot_due = time.monotonic() + 1.5
            elif path == "/api/wifi":
                ssid = str(body.get("ssid", "")).strip()
                if ssid:
                    password = str(body.get("password") or "")
                    if not password and not body.get("open"):
                        # An empty box keeps the saved password of the same network (the page never shows
                        # it, so saving again used to wipe it). {"open": true} is a network without one.
                        saved = _read_json(self._p("wifi.json"), None) or {}
                        if saved.get("ssid") == ssid:
                            password = str(saved.get("password") or "")
                    self._write(self._p("wifi.json"), {"ssid": ssid, "password": password})
                else:
                    self._remove(self._p("wifi.json"))
                return js, {"ok": True, "saved": self.writable}
            elif path == "/api/roster":
                # {"add": "NAME"} and/or {"remove": "NAME"} on the remembered player names
                if "add" in body:
                    err = player_error(body["add"])
                    if err:
                        raise ApiError(400, err)
                    self._remember([body["add"]])
                if "remove" in body:
                    self._forget(body["remove"])
                return js, {"names": self.roster}
            elif path == "/api/reboot":
                self.flush()
                if self.reboot:
                    self.reboot()
                return js, {"ok": True}
            else:
                raise ApiError(404, "not found")
            return js, self.state()

        if method == "GET" and path == "/api/roster":
            return js, {"names": self.roster}
        if method == "GET" and path == "/api/history":
            return js, RawBody(self._history_body())
        if path.startswith("/api/history/"):
            try:
                gid = int(path[13:])
            except ValueError:
                raise ApiError(404, "not found")
            if method == "GET":
                if not _exists(self._game_path(gid)):
                    raise ApiError(404, "game not found")
                return js, FileBody(self._game_path(gid))  # sent in pieces, as saved
            if method == "DELETE":
                self._delete_record(gid)
                return js, {"ok": True}
        if method == "GET" and path == "/api/info":
            wifi = _read_json(self._p("wifi.json"), None) or {}
            info = {"storage": self.writable, "synced": self.synced, "wifi_ssid": wifi.get("ssid", "")}
            info.update(self.net_info())
            return js, info
        raise ApiError(404, "not found")
