"""Tests for the parts of the scoreboard that are plain Python (scoring rules, app, API, storage).

Run from the repository root:  python3 -m unittest discover -s tests
They run on the computer (CPython); the display code needs the board and is not covered here.
"""

import json
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

import colors  # noqa: E402
import scoreapp  # noqa: E402
from scoreapp import ROSTER_MAX, App  # noqa: E402

DOUBLES = {"sport": "pickleball", "mode": "doubles"}
TEAMS = [{"name": "Team A", "players": ["AL", "BO"]}, {"name": "Team B", "players": ["CY", "DI"]}]


class Board(unittest.TestCase):
    """Each test gets a fresh App on an empty data directory."""

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.app = App(self.dir)

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def call(self, method, path, body=None):
        raw = body if isinstance(body, str) else ("" if body is None else json.dumps(body))
        return self.app.handle(method, path, {}, raw)

    def ok(self, method, path, body=None):
        code, _, text = self.call(method, path, body)
        self.assertEqual(code, 200, text)
        return text

    def start(self, cfg=DOUBLES, teams=TEAMS, first=0):
        self.ok("POST", "/api/match", {"cfg": cfg, "teams": teams, "first_serving": first})
        return self.app.match

    def rally(self, team):
        self.ok("POST", "/api/rally", {"team": team})

    def call_text(self):
        return self.app.match.game.call()


class PickleballRules(Board):
    def test_first_serve_is_server_two(self):
        m = self.start()
        self.assertEqual(self.call_text(), "0-0-2")
        self.assertEqual(m.game.serving, 0)
        self.assertEqual(m.game.server_idx, 0)  # the player starting on the right court
        self.assertEqual(m.game.side(), "R")

    def test_serving_team_scores_and_server_switches_courts(self):
        m = self.start()
        self.rally(0)
        self.assertEqual(self.call_text(), "1-0-2")
        self.assertEqual(m.game.server_idx, 0)  # same server ...
        self.assertEqual(m.game.side(), "L")  # ... now on the left court

    def test_side_out_then_first_and_second_server(self):
        m = self.start()
        self.rally(1)  # server 2 loses the rally: side out
        self.assertEqual(self.call_text(), "0-0-1")
        self.assertEqual(m.game.serving, 1)
        self.assertEqual(m.game.server_idx, 0)  # first server is on the right court
        self.rally(0)  # server 1 loses: the partner serves
        self.assertEqual(self.call_text(), "0-0-2")
        self.assertEqual(m.game.server_idx, 1)
        self.rally(0)  # server 2 loses: side out back to team A
        self.assertEqual(self.call_text(), "0-0-1")
        self.assertEqual(m.game.serving, 0)

    def test_receiving_team_never_scores_in_side_out_scoring(self):
        self.start()
        for _ in range(6):
            self.rally(1 - self.app.match.game.serving)  # always the receiving team
        self.assertEqual(self.app.match.game.unit_score(), [0, 0])

    def test_rally_scoring_receivers_score_and_serve(self):
        m = self.start(cfg={"sport": "pickleball", "mode": "doubles", "scoring": "rally"})
        self.rally(1)
        self.assertEqual(m.game.unit_score(), [0, 1])
        self.assertEqual(m.game.serving, 1)
        # odd score: the player on the left court serves
        self.assertEqual(m.game.side(), "L")

    def test_win_by_two(self):
        m = self.start(cfg={"sport": "pickleball", "mode": "singles"},
                       teams=[{"players": ["AL"]}, {"players": ["CY"]}])
        game = m.game
        game.scores = [10, 10]
        game.serving = 0
        self.rally(0)  # 11-10: not over yet
        self.assertIsNone(self.app.match.game.winner)
        self.rally(0)  # 12-10: won by two
        self.assertEqual(self.app.match.game.winner, 0)

    def test_singles_side_follows_the_servers_score(self):
        m = self.start(cfg={"sport": "pickleball", "mode": "singles"},
                       teams=[{"players": ["AL"]}, {"players": ["CY"]}])
        self.assertEqual(m.game.side(), "R")
        self.rally(0)
        self.assertEqual(m.game.side(), "L")

    def test_undo_restores_the_previous_call(self):
        self.start()
        self.rally(1)
        before = self.call_text()
        self.rally(0)
        self.ok("POST", "/api/undo", {})
        self.assertEqual(self.call_text(), before)


    def test_switch_ends_reminder_goes_when_its_point_is_undone(self):
        self.start({"sport": "pickleball", "mode": "singles", "switch_ends": True}, [{"name": "A", "players": ["AL"]}, {"name": "B", "players": ["CY"]}])
        for _ in range(6):  # 6-0: half way to 11
            self.rally(0)
        self.assertEqual(self.app.alert["k"], "switch")
        self.ok("POST", "/api/undo")
        self.assertIsNone(self.app.alert)
        self.rally(0)  # the same point again: remind again
        self.assertEqual(self.app.alert["k"], "switch")
        self.rally(0)  # play went on
        self.assertIsNone(self.app.alert)



SINGLES = [{"name": "A", "players": ["AL"]}, {"name": "B", "players": ["CY"]}]


class SwitchEnds(Board):
    """When the board reminds players to change ends."""

    def games(self, winners):
        for t in winners:  # one game each, won to love
            for _ in range(4):
                self.rally(t)

    def test_off_unless_asked_for(self):
        self.start({"sport": "pickleball", "mode": "singles"}, SINGLES)
        for _ in range(6):  # 6-0: half way to 11, but the reminder is off by default
            self.rally(0)
        self.assertIsNone(self.app.alert)

    def test_tennis_set_ending_on_an_odd_game(self):
        self.start({"sport": "tennis", "games": 3, "switch_ends": True}, SINGLES)
        self.games([0, 1, 0, 1, 0, 1, 0, 0])  # 5-3
        self.app.alert = None
        self.games([0])  # 6-3: the set's 9th game
        self.assertTrue(self.app.match.game.over)
        self.assertEqual(self.app.alert["k"], "switch")
        self.ok("POST", "/api/next_game")
        self.assertEqual(self.app.alert["k"], "switch")  # still shown while set 2 starts

    def test_tennis_set_ending_on_an_even_game_then_first_game_of_next_set(self):
        self.start({"sport": "tennis", "games": 3, "switch_ends": True}, SINGLES)
        self.games([0, 1, 0, 1, 0, 1, 0, 1, 0])  # 5-4
        self.app.alert = None
        self.games([0])  # 6-4: 10 games, no change of ends yet
        self.assertIsNone(self.app.alert)
        self.ok("POST", "/api/next_game")
        self.games([1])  # first game of set 2
        self.assertEqual(self.app.alert["k"], "switch")

    def test_tennis_tiebreak_set(self):
        self.start({"sport": "tennis", "games": 3, "switch_ends": True}, SINGLES)
        self.games([0, 1] * 6)  # 6-6
        for _ in range(7):
            self.rally(0)
        self.assertEqual(self.app.match.game.games, [7, 6])
        self.assertEqual(self.app.alert["k"], "switch")  # game 13

    def test_no_reminder_when_the_match_is_over(self):
        self.start({"sport": "tennis", "games": 1, "switch_ends": True}, SINGLES)
        self.games([0, 1, 0, 1, 0, 1, 0, 0])  # 5-3
        self.app.alert = None
        self.games([0])  # 6-3 wins the match
        self.assertTrue(self.app.match.over())
        self.assertIsNone(self.app.alert)

    def test_indoor_volleyball_only_in_the_deciding_set(self):
        self.start({"sport": "volleyball", "variant": "indoor", "games": 1, "switch_ends": True}, SINGLES)
        for _ in range(8):
            self.rally(0)
        self.assertIsNone(self.app.alert)  # a single set to 25: no change at 8
        self.start({"sport": "volleyball", "variant": "indoor", "games": 3, "switch_ends": True}, SINGLES)
        m = self.app.match
        for t in (0, 1):  # one set each: the third decides
            for _ in range(25):
                self.rally(t)
            self.ok("POST", "/api/next_game")
        self.assertEqual(m.game._target(), 15)
        for _ in range(8):
            self.rally(0)
        self.assertEqual(self.app.alert["k"], "switch")

    def test_blank_team_name_gets_the_default(self):
        self.start({"sport": "pickleball", "mode": "singles"}, [{"name": "   ", "players": ["AL"]}, {"name": "", "players": ["CY"]}])
        self.assertEqual([t["name"] for t in self.app.match.d["teams"]], ["TEAM A", "TEAM B"])


class SmallReplies(Board):
    """RAM on the board is fragmented: replies and save files are made in pieces, never whole."""

    def test_streamed_json_is_the_same_json(self):
        obj = {"a": [1, 2.5, None, True, False, 'x"y\\z·'], "b": {"c": [], "d": {}},
               "rows": [{"id": i, "teams": [{"name": "T%d" % i, "players": ["AL", "BO"]}]} for i in range(60)]}
        pieces = list(scoreapp.iter_json(obj))
        self.assertEqual(json.loads("".join(pieces)), obj)
        self.assertGreater(len(pieces), 4)
        self.assertTrue(all(len(p) < 2 * scoreapp.CHUNK for p in pieces))

    def test_every_reply_comes_in_small_pieces(self):
        for _ in range(4):  # a few finished games in the history
            self.start({"sport": "pickleball", "mode": "singles"}, SINGLES)
            for _ in range(11):
                self.rally(0)
        self.start()
        self.rally(0)
        for method, path in (("GET", "/api/state"), ("GET", "/api/history"), ("GET", "/api/info"), ("GET", "/api/roster")):
            code, ctype, body = self.app.handle_stream(method, path, {}, "")
            pieces = list(body)
            self.assertEqual(code, 200)
            self.assertLessEqual(max(len(p) for p in pieces), 2 * scoreapp.CHUNK, path)
            json.loads("".join(pieces))

    def test_unchanged_state_is_a_short_reply(self):
        self.start()
        v = json.loads(self.ok("GET", "/api/state"))["v"]
        code, _, text = self.app.handle("GET", "/api/state", {"v": str(v)}, "")
        self.assertEqual(json.loads(text), {"v": v, "now": json.loads(text)["now"], "same": True})
        self.assertLess(len(text), 80)
        self.rally(0)  # a change: the whole state again
        code, _, text = self.app.handle("GET", "/api/state", {"v": str(v)}, "")
        st = json.loads(text)
        self.assertNotIn("same", st)
        self.assertEqual(st["match"]["game"]["call"], "1-0-2")
        code, _, text = self.app.handle("GET", "/api/state", {"v": "bogus"}, "")
        self.assertIn("match", json.loads(text))  # a bad version just gets the whole state

    def test_saved_game_is_sent_as_saved(self):
        self.start({"sport": "pickleball", "mode": "singles"}, SINGLES)
        for _ in range(11):
            self.rally(0)
        gid = self.app.ids[0]
        code, _, body = self.app.handle_stream("GET", "/api/history/%d" % gid, {}, "")
        pieces = list(body)
        self.assertTrue(all(len(p) <= scoreapp.CHUNK for p in pieces))
        with open(self.app._game_path(gid)) as f:
            self.assertEqual("".join(pieces), f.read())
        self.assertEqual(json.loads("".join(pieces))["score"], [11, 0])
        self.assertEqual(self.call("GET", "/api/history/99999")[0], 404)

    def test_save_files_round_trip(self):
        self.start()
        self.rally(0)
        self.app.flush()
        with open(os.path.join(self.dir, "current.json")) as f:
            self.assertEqual(json.load(f), self.app.match.d)


class FoundByTheCppPort(Board):
    """Bugs the differential test against the C++ port found in this Python version."""

    def test_state_reports_the_right_court_players_as_they_are(self):
        # badge() tries points out on the game; that used to change the list the state had already taken
        self.start()  # pickleball doubles: badges try a point that swaps the server's courts
        st = json.loads(self.ok("GET", "/api/state"))
        self.assertEqual(st["match"]["game"]["right"], self.app.match.game.right)
        self.assertEqual(st["match"]["game"]["right"], [0, 0])

    def test_tennis_correction_to_ad_against_love_keeps_the_board_answering(self):
        self.start({"sport": "tennis", "mode": "singles"}, SINGLES)
        self.ok("POST", "/api/adjust", {"g": [0, 0], "p": [0, 4], "sv": 0})
        st = json.loads(self.ok("GET", "/api/state"))  # used to fail: IndexError in the call
        self.assertEqual(st["match"]["game"]["call"], "Love-40")


class Robustness(Board):
    def test_finished_match_state(self):
        self.start({"sport": "pickleball", "mode": "singles"}, SINGLES)
        for _ in range(11):
            self.rally(0)
        st = json.loads(self.ok("GET", "/api/state"))
        self.assertEqual(st["match"]["game"]["callsub"], "Final · Game 1")

    def test_requests_are_still_answered_when_state_fails(self):
        self.start({"sport": "pickleball", "mode": "singles"}, SINGLES)

        def broken():
            raise AttributeError("'str' object has no attribute 'capitalize'")

        self.app.state = broken
        code, _, text = self.call("GET", "/api/state")
        self.assertEqual(code, 400)
        self.assertIn("capitalize", json.loads(text)["error"])  # an answer the phone can show
        code, _, text = self.call("POST", "/api/rally", {"team": 5})
        self.assertEqual(code, 400)
        self.assertNotIn("state", json.loads(text))
        del self.app.state
        self.ok("POST", "/api/end_match")  # and the board can still be put right from the phone

class WifiSettings(Board):
    def saved(self):
        with open(os.path.join(self.dir, "wifi.json")) as f:
            return json.load(f)

    def test_saving_again_with_an_empty_password_keeps_it(self):
        self.ok("POST", "/api/wifi", {"ssid": "Home", "password": "secret123"})
        self.ok("POST", "/api/wifi", {"ssid": "Home", "password": ""})
        self.assertEqual(self.saved(), {"ssid": "Home", "password": "secret123"})

    def test_a_new_network_does_not_get_the_old_password(self):
        self.ok("POST", "/api/wifi", {"ssid": "Home", "password": "secret123"})
        self.ok("POST", "/api/wifi", {"ssid": "Cafe", "password": ""})
        self.assertEqual(self.saved(), {"ssid": "Cafe", "password": ""})

    def test_open_network_clears_the_password(self):
        self.ok("POST", "/api/wifi", {"ssid": "Home", "password": "secret123"})
        self.ok("POST", "/api/wifi", {"ssid": "Home", "password": "", "open": True})
        self.assertEqual(self.saved(), {"ssid": "Home", "password": ""})

    def test_a_new_password_replaces_the_old(self):
        self.ok("POST", "/api/wifi", {"ssid": "Home", "password": "secret123"})
        self.ok("POST", "/api/wifi", {"ssid": "Home", "password": "newpass99"})
        self.assertEqual(self.saved()["password"], "newpass99")


class SideOutNotice(Board):
    def test_a_side_out_is_announced_and_a_point_is_not(self):
        self.start()  # 0-0-2: team A serving, its second server
        self.rally(1)
        self.assertEqual(self.app.celebrate["level"], "serve")
        self.assertEqual(self.app.celebrate["text"], "SIDE OUT")
        self.assertEqual(self.app.celebrate["tm"], 1)
        self.rally(0)
        self.assertEqual(self.app.celebrate["text"], "2ND SERVER")
        self.rally(1)
        self.assertEqual(self.app.celebrate["level"], "point")

    def test_match_point_in_the_state(self):
        self.start({"sport": "pickleball", "mode": "singles"}, SINGLES)
        for _ in range(10):
            self.rally(0)
        self.assertEqual(self.app.match.point(), (0, "MATCH POINT"))
        self.assertEqual(self.app.match.view()["point"], (0, "MATCH POINT"))  # what the board shows as MP


class Remote(Board):
    def test_point_and_loss_follow_the_remote_team(self):
        self.start()  # team A serves; the remote defaults to team B
        self.ok("POST", "/api/w/loss")  # a rally for team A: A scores
        self.assertEqual(self.app.match.game.unit_score(), [1, 0])
        self.ok("POST", "/api/settings", {"remote_team": "a"})
        self.ok("POST", "/api/w/point")  # a rally for team A again
        self.assertEqual(self.app.match.game.unit_score(), [2, 0])


class Validation(Board):
    """Malformed values must be refused with 400, never escape (that would stop the board)."""

    BAD = [
        ("POST", "/api/settings", {"brightness": None}),
        ("POST", "/api/settings", {"brightness": "x"}),
        ("POST", "/api/positions", {"right": 5}),
        ("POST", "/api/rally", {"team": 0, "n": "x"}),
        ("POST", "/api/clock", {"action": "set", "secs": "x"}),
        ("POST", "/api/settings", {"colors": ["123456"]}),
        ("POST", "/api/roster", {"add": "TOOLONG"}),
        ("POST", "/api/match", {"cfg": DOUBLES, "teams": [{"players": ["TOOLONG", "B"]}, {"players": ["C", "D"]}]}),
        ("POST", "/api/match", "not json"),
    ]

    def test_bad_requests_are_refused(self):
        self.start()
        for method, path, body in self.BAD:
            with self.subTest(path=path, body=body):
                code, _, _ = self.call(method, path, body)  # must not raise
                self.assertIn(code, (400, 409), (path, body))

    def test_odd_team_entries_still_start_a_saved_match(self):
        self.ok("POST", "/api/match", {"cfg": {"sport": "timed"}, "teams": ["x", "y"]})
        self.assertEqual(self.app.match.sport, "timed")
        self.assertTrue(os.path.exists(os.path.join(self.dir, "current.json")))


class Roster(Board):
    def test_new_match_remembers_players_upper_case_most_recent_first(self):
        self.start(teams=[{"players": ["al", "Bo"]}, {"players": ["CY", "di"]}])
        self.assertEqual(self.app.roster[:4], ["AL", "BO", "CY", "DI"])
        self.start(teams=[{"players": ["ZED", "AL"]}, {"players": ["CY", "DI"]}])
        self.assertEqual(self.app.roster[:2], ["ZED", "AL"])
        self.assertEqual(len(self.app.roster), len(set(self.app.roster)))  # no duplicates

    def test_add_forget_and_limit(self):
        for i in range(ROSTER_MAX + 5):
            self.ok("POST", "/api/roster", {"add": "N%d" % i})
        self.assertEqual(len(self.app.roster), ROSTER_MAX)
        self.ok("POST", "/api/roster", {"remove": "n%d" % (ROSTER_MAX + 4)})  # any case
        self.assertNotIn("N%d" % (ROSTER_MAX + 4), self.app.roster)

    def test_survives_a_restart(self):
        self.ok("POST", "/api/roster", {"add": "KEEP"})
        self.assertIn("KEEP", App(self.dir).roster)


class Storage(Board):
    def test_settings_do_not_rewrite_the_match_file(self):
        self.start()
        self.app.flush()
        path = os.path.join(self.dir, "current.json")
        before = os.stat(path).st_mtime_ns
        v = self.app.version
        self.ok("POST", "/api/settings", {"brightness": 50, "court": "same", "colors": ["FF7000"]})
        self.assertGreater(self.app.version, v)  # phones and the board still redraw
        self.assertIsNone(self.app.save_due)
        self.assertEqual(os.stat(path).st_mtime_ns, before)

    def test_power_cut_between_remove_and_rename(self):
        m = self.start()
        self.rally(0)
        self.app.flush()
        os.rename(os.path.join(self.dir, "current.json"), os.path.join(self.dir, "current.json.tmp"))
        again = App(self.dir)
        self.assertEqual(again.match.d["id"], m.d["id"])
        self.assertEqual(again.match.game.unit_score(), [1, 0])

    def test_lost_settings_never_reuse_a_game_id(self):
        self.start()
        self.rally(0)
        self.ok("POST", "/api/end_match", {})  # saved to the history
        used = list(self.app.ids)
        os.remove(os.path.join(self.dir, "meta.json"))
        again = App(self.dir)
        self.assertGreater(again.meta["next_id"], max(used))


class History(Board):
    def play_games(self, count):
        for i in range(count):
            self.start()
            self.rally(0)
            self.ok("POST", "/api/end_match", {})  # saved to the history (as abandoned)

    def games_on_disk(self):
        return sorted(n for n in os.listdir(os.path.join(self.dir, "games")) if n.startswith("g"))

    def summaries_on_disk(self):
        return sorted(n for n in os.listdir(os.path.join(self.dir, "games")) if n.startswith("s"))

    def history(self):
        return json.loads(self.ok("GET", "/api/history"))

    def test_only_the_last_twenty_games_are_kept(self):
        self.play_games(25)
        self.assertEqual(len(self.app.ids), scoreapp.HISTORY_MAX)
        self.assertEqual(scoreapp.HISTORY_MAX, 20)
        self.assertEqual(len(self.games_on_disk()), 20)
        self.assertEqual(len(self.summaries_on_disk()), 20)
        ids = [s["id"] for s in self.history()["games"]]
        self.assertEqual(ids, sorted(ids, reverse=True))  # newest first: the oldest five went
        self.assertEqual(ids, self.app.ids)

    def test_history_list_comes_from_the_summary_files(self):
        self.play_games(3)
        h = self.history()
        self.assertEqual(h["max"], 20)
        self.assertEqual([g["score"] for g in h["games"]], [[1, 0]] * 3)
        self.assertEqual(h["games"][0]["teams"][0]["players"], ["AL", "BO"])
        self.ok("DELETE", "/api/history/%d" % h["games"][1]["id"])
        self.assertEqual(len(self.history()["games"]), 2)
        self.assertEqual(len(self.summaries_on_disk()), 2)
        self.assertEqual(len(self.games_on_disk()), 2)
        self.assertEqual(json.loads(self.ok("GET", "/api/history")), self.history())  # valid JSON with 2 entries

    def test_index_json_from_older_code_is_replaced_by_summary_files(self):
        self.play_games(3)
        for n in self.summaries_on_disk():  # as saved by the older code: no summary files...
            os.remove(os.path.join(self.dir, "games", n))
        with open(os.path.join(self.dir, "index.json"), "w") as f:  # ...but an index.json
            f.write("[]")
        again = App(self.dir)
        self.assertEqual(len(again.ids), 3)
        self.assertEqual(len(self.summaries_on_disk()), 3)
        self.assertFalse(os.path.exists(os.path.join(self.dir, "index.json")))
        code, _, text = again.handle("GET", "/api/history", {}, "")
        self.assertEqual([g["score"] for g in json.loads(text)["games"]], [[1, 0]] * 3)

    def test_the_board_holds_only_ids_in_ram(self):
        self.play_games(5)
        self.assertTrue(all(isinstance(i, int) for i in self.app.ids))
        self.assertFalse(hasattr(self.app, "index"))

    def test_a_longer_history_is_trimmed_at_start_up(self):
        saved = scoreapp.HISTORY_MAX
        scoreapp.HISTORY_MAX = 100  # as before this limit existed
        try:
            self.play_games(24)
        finally:
            scoreapp.HISTORY_MAX = saved
        self.assertEqual(len(self.games_on_disk()), 24)
        again = App(self.dir)
        self.assertEqual(len(again.ids), 20)
        self.assertEqual(len(self.games_on_disk()), 20)
        self.assertEqual(len(self.summaries_on_disk()), 20)


class RemovedSports(Board):
    def test_a_saved_match_from_the_removed_team_scorer_is_dropped(self):
        old = {"id": 5, "cfg": {"sport": "misc", "teams": 3, "games": 1},
               "teams": [{"name": "A", "players": []}, {"name": "B", "players": []}, {"name": "C", "players": []}],
               "start": 1.8e9, "games": [], "cur": {"id": 6, "n": 1, "start": 1.8e9, "sv": 0, "events": []}}
        with open(os.path.join(self.dir, "current.json"), "w") as f:
            json.dump(old, f)
        self.assertIsNone(App(self.dir).match)

    def test_asking_for_it_gives_pickleball(self):
        self.ok("POST", "/api/match", {"cfg": {"sport": "misc", "teams": 4}, "teams": TEAMS})
        self.assertEqual(self.app.match.sport, "pickleball")
        self.assertEqual(self.app.match.n_teams, 2)


class Colours(unittest.TestCase):
    def test_defaults_are_red_and_blue(self):
        self.assertEqual(colors.effective(None)[:2], ["FF3000", "0090FF"])

    def test_only_palette_colours_are_accepted(self):
        self.assertTrue(colors.valid("ff7000"))
        self.assertFalse(colors.valid("123456"))
        self.assertEqual(colors.effective(["a060ff"])[0], "A060FF")


if __name__ == "__main__":
    unittest.main()
