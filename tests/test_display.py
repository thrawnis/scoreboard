"""Runs the real panel.py and anim.py against stand-in display libraries (tests/fakes), with a fake
clock, through the screens the board shows. It catches crashes and wrong text or layout choices; it
can't show what the LEDs look like (use the serial `snap` command on the board for that).

Run from the repository root:  python3 -m unittest discover -s tests
"""

import os
import shutil
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "fakes"))
sys.path.insert(0, os.path.join(HERE, ".."))

import anim  # noqa: E402
import displayio  # noqa: E402  (the stand-in from tests/fakes)
import panel  # noqa: E402
from scoreapp import App  # noqa: E402

NET = {"mode": "ap", "ap_ssid": "Scoreboard", "ap_password": "pickleball", "ip": "192.168.4.1", "host": ""}


class Clock:
    """Stands in for time.monotonic() in panel.py and anim.py, and for the app's wall clock."""

    def __init__(self):
        self.t = 1000.0

    def monotonic(self):
        return self.t

    def wall(self):
        return 1.8e9 + self.t


class Screens(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.clock = Clock()
        self._saved = (panel.time, anim.time)
        panel.time = anim.time = self.clock
        self.app = App(self.dir, clock=self.clock.wall)
        self.panel = panel.make_panel(displayio.FakeDisplay())

    def tearDown(self):
        panel.time, anim.time = self._saved
        shutil.rmtree(self.dir, ignore_errors=True)

    def run_for(self, seconds, step=0.25):
        end = self.clock.t + seconds
        while self.clock.t < end:
            self.clock.t += step
            self.panel.update(self.app, NET)

    def api(self, path, body):
        import json
        code, _, text = self.app.handle("POST", path, {}, json.dumps(body))
        self.assertEqual(code, 200, text)

    def start(self, cfg, players=(("AL", "BO"), ("CY", "DI"))):
        self.api("/api/match", {"cfg": cfg, "teams": [{"name": "Team A", "players": list(players[0])},
                                                      {"name": "Team B", "players": list(players[1])}]})
        self.run_for(3)  # past the start-of-match splash

    def shown(self):
        return self.panel._shown

    # ---------------------------------------------------------------- tests

    def test_start_screen_shows_the_wifi_details(self):
        self.run_for(0.5)
        p = self.panel
        self.assertIs(self.shown(), p.start_group)
        self.assertEqual([lbl.text for lbl in p.s_lines], ["Scoreboard", "p---------", "192.168.4.1"])

    def test_pickleball_court_view_and_call(self):
        self.start({"sport": "pickleball", "mode": "doubles"})
        p = self.panel
        self.assertIs(self.shown(), p.court_group)
        self.assertEqual("".join(lbl.text for lbl in p.c_call).strip(), "0-0-2")
        names = sorted(lbl.text for row in p.c_slots for lbl in row)
        self.assertEqual(names, ["AL", "BO", "CY", "DI"])

    def test_a_point_glows_without_taking_over_the_board(self):
        self.start({"sport": "pickleball", "mode": "doubles"})
        self.api("/api/rally", {"team": 0})
        self.run_for(0.1, step=0.05)
        p = self.panel
        self.assertFalse(p.anim.active)
        self.assertIs(self.shown(), p.court_group)  # the board stays up...
        self.assertEqual("".join(lbl.text for lbl in p.c_call).strip(), "1-0-2")  # ...with the new score at once
        ring_a, ring_b = p.c_rings
        self.assertFalse(ring_a[0][0].hidden)  # team A's court glows
        self.assertTrue(ring_b[0][0].hidden)
        first = ring_a[1][0]
        self.run_for(0.3, step=0.05)
        self.assertLess(ring_a[1][0] & 0xFF0000, first & 0xFF0000)  # fading
        self.run_for(0.5, step=0.05)
        self.assertTrue(all(r.hidden for r in ring_a[0]))  # gone after GLOW_SECS

    def test_a_point_glow_on_the_standard_layout(self):
        self.start({"sport": "tennis", "mode": "singles"}, players=(("AL",), ("CY",)))
        self.api("/api/rally", {"team": 1})
        self.run_for(0.05, step=0.05)
        p = self.panel
        self.assertIs(self.shown(), p.score_group)
        self.assertEqual(p.scores[1].text, "15")
        self.assertNotEqual(p.scores[1].color, panel.SCORE)  # lit up
        self.assertEqual(p.scores[0].color, panel.SCORE)
        self.run_for(1)
        self.assertEqual(p.scores[1].color, panel.SCORE)

    def test_game_animation_plays_on_the_scorers_half_over_the_new_score(self):
        self.start({"sport": "pickleball", "mode": "singles", "games": 3}, players=(("AL",), ("CY",)))
        for _ in range(11):  # team A serves and wins every rally: game 1
            self.api("/api/rally", {"team": 0})
        self.run_for(0.75)
        p, a = self.panel, self.panel.anim
        self.assertTrue(a.active)
        self.assertIs(self.shown(), a.group)
        self.assertEqual(a.group.y, p.OY[0])  # team A's half of the frame buffer
        self.assertFalse(a.backdrop.hidden)
        self.assertEqual(a.caption.text, "GAME")
        self.assertIs(p._base, p.court_group)
        self.assertEqual("".join(lbl.text for lbl in p.c_call).strip(), "11-0")  # the rest of the board is current
        visible = [k for k, edges in enumerate(a.frames) if not edges[0].hidden]
        self.assertEqual(len(visible), 1)  # one frame at a time, growing
        self.run_for(3)
        self.assertFalse(a.active)
        self.assertIs(self.shown(), p.court_group)

    def test_game_animation_comes_before_switch_ends(self):
        self.start({"sport": "tennis", "mode": "singles", "switch_ends": True}, players=(("AL",), ("CY",)))
        for _ in range(4):  # the first game: players change ends after it
            self.api("/api/rally", {"team": 0})
        seen = []
        for _ in range(40):
            self.clock.t += 0.1
            self.panel.update(self.app, NET)
            name = "anim" if self.shown() is self.panel.anim.group else "msg" if self.shown() is self.panel.msg_group else "other"
            if not seen or seen[-1] != name:
                seen.append(name)
        self.assertEqual(seen[:2], ["anim", "msg"])  # no flicker back and forth

    def test_nothing_is_drawn_on_the_covered_edge(self):
        """The case covers the outermost LEDs: columns 0 and 63, and frame rows 31 and 32 (the outer edges
        of the two swapped screens). Checks every visible shape and icon in each layout; text is checked
        on the board or with a pixel renderer (glyph cells have blank margins this can't see)."""
        import vectorio

        def shapes(item, ox=0, oy=0, scale=1):
            if item.hidden:
                return
            if isinstance(item, displayio.Group):
                for child in item:
                    yield from shapes(child, ox + item.x * scale, oy + item.y * scale, scale * item.scale)
            elif isinstance(item, vectorio.Rectangle):
                yield ox + item.x * scale, oy + item.y * scale, item.width * scale, item.height * scale
            elif isinstance(item, displayio.TileGrid):  # icons, QR codes
                yield (ox + item.x * scale, oy + item.y * scale, item.bitmap.width * scale,
                       item.bitmap.height * scale)

        def check(where):
            for x, y, w, h in shapes(self.panel.stage):
                if w == 64 and h in (32, 64):
                    continue  # the black backgrounds
                self.assertGreaterEqual(x, 1, where)
                self.assertLessEqual(x + w, 63, where)
                self.assertFalse(y <= 31 < y + h or y <= 32 < y + h, "%s: shape at y=%d h=%d" % (where, y, h))

        for turn in ("wifi", "url"):
            self.start_turn(turn)
            check("start screen, " + turn + " QR code")
        self.start({"sport": "pickleball", "mode": "doubles"})
        check("court")
        self.api("/api/rally", {"team": 0})
        self.run_for(0.1, step=0.05)
        check("court glow")
        self.api("/api/end_match", {})
        self.start({"sport": "tennis", "mode": "doubles"})
        check("standard")
        for _ in range(4):
            self.api("/api/rally", {"team": 1})
        self.run_for(1)
        check("game animation")

    def test_match_win_animation_flashes_and_lasts_longer(self):
        self.start({"sport": "pickleball", "mode": "singles"}, players=(("AL",), ("CY",)))
        for _ in range(11):  # team A serves and wins every rally: 11-0
            self.api("/api/rally", {"team": 0})
        self.clock.t += 0.25
        self.panel.update(self.app, NET)
        a = self.panel.anim
        self.assertTrue(a.active)
        self.assertEqual(a.caption.text, "MATCH")
        self.assertEqual(a.duration, 2.4)
        colours = set()
        for _ in range(16):
            self.clock.t += 0.1
            self.panel.update(self.app, NET)
            if not a.caption.hidden:
                colours.add(a.caption.color)
        self.assertEqual(len(colours), 2)  # flashes between the team colour and white

    def test_switch_ends_message(self):
        self.start({"sport": "pickleball", "mode": "singles", "switch_ends": True}, players=(("AL",), ("CY",)))
        for _ in range(6):  # 6-0: half way to 11 in the only game
            self.api("/api/rally", {"team": 0})
        self.run_for(3)
        self.assertIs(self.shown(), self.panel.msg_group)
        self.assertEqual(self.panel.msg_top.text, "SWITCH")

    def test_idle_timer_stops_at_twenty_minutes(self):
        self.start({"sport": "pickleball", "mode": "doubles"})
        self.run_for(19 * 60, step=30)
        self.assertNotEqual(self.panel.c_timer.text, "--:--")
        self.run_for(2 * 60, step=30)
        self.assertEqual(self.panel.c_timer.text, "--:--")

    def test_tennis_uses_the_standard_layout(self):
        self.start({"sport": "tennis", "mode": "singles"}, players=(("AL",), ("CY",)))
        self.assertIs(self.shown(), self.panel.score_group)
        self.assertEqual([lbl.text for lbl in self.panel.names], ["A", "B"])  # "Team " dropped

    def test_timed_game_layout(self):
        self.start({"sport": "timed", "preset": "basketball"}, players=((), ()))
        self.assertIs(self.shown(), self.panel.timed_group)
        self.assertTrue(self.panel.t_clock.text.startswith("12:00"))

    def test_settings_changes_redraw(self):
        self.start({"sport": "pickleball", "mode": "doubles"})
        self.api("/api/settings", {"brightness": 30, "colors": ["FF7000", "A060FF"], "court": "mirror"})
        self.run_for(0.5)
        self.assertEqual(panel.TEAM_COLORS[:2], [0xFF7000, 0xA060FF])
        self.assertIs(self.shown(), self.panel.court_group)

    def board_image(self):
        """The start screen's QR code tiles as the LEDs show them (64x64, the frame buffer's halves swapped
        as wired), as rows of 0 (dark or unlit) / 1 (lit)."""
        canvas = [[0] * 64 for _ in range(64)]
        for item in self.panel.start_group:
            if isinstance(item, displayio.TileGrid) and not item.hidden:
                bm = item.bitmap
                for y in range(bm.height):
                    for x in range(bm.width):
                        canvas[item.y + y][item.x + x] = 1 if bm[x, y] == 0 else 0  # value 0 = light
        return canvas[32:] + canvas[:32]

    def start_turn(self, what):
        for _ in range(60):
            self.run_for(0.5)
            if self.panel.s_turn == what:
                return
        self.fail("the start screen never showed " + what)

    def test_start_screen_takes_turns_with_qr_codes(self):
        p = self.panel
        self.start_turn("wifi")
        self.assertEqual(p.s_qr_head.text, "JOIN WI-FI")
        self.assertTrue(all(lbl.hidden for lbl in p.s_lines))
        self.start_turn("url")
        self.assertEqual(p.s_qr_head.text, "OPEN THE APP")
        self.assertEqual(p.s_qr_foot.text, "192.168.4.1")
        self.start_turn("text")
        self.assertEqual([lbl.text for lbl in p.s_lines], ["Scoreboard", "p---------", "192.168.4.1"])
        self.assertFalse(any(t.hidden is False for _, tiles in p.s_qr.values() for t in tiles))

    def test_qr_codes_on_the_board_decode(self):
        try:
            import test_qr
            from PIL import Image
        except ImportError:
            self.skipTest("needs Pillow")
        if not test_qr.ZBAR:
            self.skipTest("needs zbarimg")
        for what, want in (("wifi", "WIFI:T:WPA;S:Scoreboard;P:pickleball;;"), ("url", "http://192.168.4.1/")):
            self.start_turn(what)
            img = self.board_image()
            for y in (0, 63):
                self.assertEqual(sum(img[y]), 0)  # nothing on the covered edge
            self.assertEqual(sum(r[0] + r[63] for r in img), 0)
            im = Image.new("L", (64 * 6, 64 * 6), 0)  # unlit LEDs all round, as on the board
            for y, row in enumerate(img):
                for x, v in enumerate(row):
                    if v:
                        im.paste(255, (x * 6, y * 6, x * 6 + 6, y * 6 + 6))
            self.assertEqual(test_qr.decode_image(im), want, what)

    def test_match_point_shows_on_the_board(self):
        self.start({"sport": "pickleball", "mode": "singles"}, players=(("AL",), ("CY",)))
        for _ in range(10):  # 10-0, team A serving: one more wins the match
            self.api("/api/rally", {"team": 0})
        self.run_for(3)
        self.assertEqual(self.panel.c_timer.text, "MP")
        self.assertEqual(self.panel.c_timer.base_color, panel.TEAM_COLORS[0])

    def test_game_point_in_a_longer_match(self):
        self.start({"sport": "pickleball", "mode": "singles", "games": 3}, players=(("AL",), ("CY",)))
        for _ in range(10):
            self.api("/api/rally", {"team": 0})
        self.run_for(3)
        self.assertEqual(self.panel.c_timer.text, "GP")

    def test_side_out_is_said_on_the_board(self):
        self.start({"sport": "pickleball", "mode": "doubles"})  # starts 0-0-2: the next lost rally is a side out
        self.api("/api/rally", {"team": 1})
        self.run_for(0.5)
        self.assertEqual(self.panel.c_timer.text, "SIDE OUT")
        self.assertEqual(self.panel.c_timer.base_color, panel.TEAM_COLORS[1])  # the team now serving
        self.run_for(2.5)
        self.assertNotEqual(self.panel.c_timer.text, "SIDE OUT")  # back to the timer
        self.api("/api/rally", {"team": 0})  # team B's first server loses the rally: server 2
        self.run_for(0.5)
        self.assertEqual(self.panel.c_timer.text, "SERVER 2")

    def test_side_out_in_the_standard_layout_is_short(self):
        self.start({"sport": "racquetball", "mode": "singles"}, players=(("AL",), ("CY",)))
        self.api("/api/rally", {"team": 1})
        self.run_for(0.5)
        self.assertEqual(self.panel.timer.text, "S/OUT")

    def test_a_finished_match_gives_way_to_the_start_screen(self):
        self.start({"sport": "pickleball", "mode": "singles"}, players=(("AL",), ("CY",)))
        for _ in range(11):
            self.api("/api/rally", {"team": 0})
        self.run_for(60, step=5)
        self.assertIs(self.shown(), self.panel.court_group)  # still the final score for a while
        self.run_for(150, step=5)
        self.assertIs(self.shown(), self.panel.start_group)  # then how to join
        self.assertIsNotNone(self.app.match)  # the match itself is untouched
        self.api("/api/undo", {})  # any change brings the board back
        self.run_for(0.5)
        self.assertIs(self.shown(), self.panel.court_group)

    def test_station_mode_has_no_wifi_code(self):
        net = {"mode": "station", "ssid": "Home", "ip": "192.168.1.40"}
        for _ in range(50):
            self.clock.t += 0.5
            self.panel.update(self.app, net)
        self.assertNotIn("wifi", self.panel.s_qr)  # the home network's password is never shown
        self.assertEqual(self.panel.s_qr["url"][0], "http://192.168.1.40/")

    def test_start_up_message_uses_the_saved_brightness(self):
        p = panel.make_panel(displayio.FakeDisplay(), 40)  # as code.py does, before the app is loaded
        p.message("STARTING", small="WI-FI...", top_color=0xFFFFFF)
        self.assertEqual(p.msg_top.color, 0x666666)  # white at 40%
        self.assertEqual(p.msg_small.color, 0x666666)

    def test_start_screen_font_is_freed_during_a_match_and_rebuilt_after(self):
        self.run_for(0.5)
        p = self.panel
        self.assertIsNotNone(p.start_group)
        micro_labels = [p.s_title] + p.s_lines
        self.start({"sport": "pickleball", "mode": "doubles"})
        self.assertIsNone(p.start_group)
        self.assertFalse(any(lbl is m for lbl in p._labels for m in micro_labels))
        self.api("/api/end_match", {})
        self.run_for(0.5)
        self.assertIs(self.shown(), p.start_group)
        self.assertEqual(p.s_lines[2].text, "192.168.4.1")

    def test_test_pattern_then_back(self):
        self.start({"sport": "pickleball", "mode": "doubles"})
        self.panel.test_fill(0xFFFFFF, 2)
        self.run_for(1)
        self.assertIs(self.shown(), self.panel.test_group)
        self.run_for(2)
        self.assertIs(self.shown(), self.panel.court_group)


if __name__ == "__main__":
    unittest.main()
