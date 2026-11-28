# LED panel rendering for the scoreboard: two 64x32 panels stacked into one 64x64 board.
# Layouts are driven by Match.view() so they don't need to know the sport.
#
# Pickleball and badminton use the court view (see "court diagram" below). Other rally sports use the
# standard layout, where each team owns one 64x32 half and both halves use the same layout:
#  y 0-9    TEAM NAME           (first half: idle timer / TB; second half: sport icon)
#  y 10-11  games-won dots
#  y 12-31  [MIKE]  big score   (server box + serve number on the left)
#           [JO  ]
#  Tennis: games in the current set replace the player rows; the server's
#  name sits below them.
#
# "Switch ends", scoring animations and the start-up screen take over the display
# (a scoring animation plays on the scorer's own half).

import gc
import sys
import time

import displayio
import vectorio
from adafruit_bitmap_font import bitmap_font
from adafruit_display_text import label

import colors
import icons
from anim import Animator

H = 32  # height of one 64x32 panel

# The two team colours, chosen in Settings (colors.py); red and blue by default.
# Updated in place whenever the setting changes, so everything that reads it picks the change up.
TEAM_COLORS = colors.as_ints(None)
SCORE = 0xFFC800
TIMER = 0xC8E8FF  # idle timer: a pale cyan-white, easy to tell from the team colours
NET = 0xFFFFFF  # the net: a white line where the two teams' courts meet
SERVER_BOX = 0x30FF30
SERVER_TEXT = 0xFFFFFF  # bright name inside a green outline reads better than inverse text
PLAYER = 0x707070
SERVER_NUM = 0xFFFFFF
GAMES = 0xFFFFFF
DOT_OFF = 0x282828
ALERT = 0xFFC800
BOX_W, BOX_H = 22, 9  # fits a 4-character player name in the 5x7 font (the court view shows all 5)

# The 3D-printed case covers the outermost row of LEDs all round the board, so nothing is drawn there.
# As wired (see StackPanel), the board's outer edge is columns 0 and 63, and frame-buffer rows 31 (the
# bottom of the bottom screen) and 32 (the top of the top screen). Rows 0 and 63 are where the two
# screens meet in the middle of the board, so they stay usable.
EDGE = 1

# An ordinary point doesn't take over the board: the new score shows at once and the scorer's court (or
# name and score) glows briefly, fading back in GLOW_STEPS steps. Games, sets and matches still get the
# full animation (anim.py).
GLOW_SECS = 0.6
GLOW_STEPS = 8
NOTICE_SECS = 2  # "SIDE OUT" / "SERVER 2" after a rally that only moved the serve
FINISHED_IDLE_SECS = 180  # a finished match left alone this long gives way to the start screen
NOTICE_SHORT = {"SIDE OUT": "S/OUT", "2ND SERVER": "SRV 2"}  # for the standard layout's narrow slot
NOTICE_WIDE = {"2ND SERVER": "SERVER 2"}  # the court view: fits between the games-won dots


def _scale(color, pct):
    r, g, b = (color >> 16) & 0xFF, (color >> 8) & 0xFF, color & 0xFF
    return (r * pct // 100) << 16 | (g * pct // 100) << 8 | (b * pct // 100)


def _mix(base, peak, amount):
    """`base` moved towards `peak` by `amount` (0.0-1.0), per colour channel."""
    out = 0
    for shift in (16, 8, 0):
        b, p = (base >> shift) & 0xFF, (peak >> shift) & 0xFF
        out |= int(b + (p - b) * amount) << shift
    return out


def short_name(name):
    """Drop a leading "Team " (the default names are "Team A" / "Team B")."""
    return name[5:] if name[:5].lower() == "team " and len(name) > 5 else name


def fmt_secs(s):
    s = int(max(0, s))
    if s >= 20 * 60:  # no point counting on: after 20 minutes the timer just shows dashes
        return "--:--"
    return "%d:%02d" % (s // 60, s % 60)


class _OutlineBox:
    """A 1-pixel outline rectangle: the border colour, with black inset over it."""

    def __init__(self, group, pal, x, y, w, h):
        self._outer = vectorio.Rectangle(pixel_shader=pal, width=w, height=h, x=x, y=y, color_index=0)
        self._inner = vectorio.Rectangle(pixel_shader=pal, width=w - 2, height=h - 2, x=x + 1, y=y + 1, color_index=1)
        group.append(self._outer)
        group.append(self._inner)
        self.hidden = True

    @property
    def hidden(self):
        return self._outer.hidden

    @hidden.setter
    def hidden(self, value):
        self._outer.hidden = value
        self._inner.hidden = value

    @property
    def x(self):
        return self._outer.x

    @x.setter
    def x(self, value):
        self._outer.x = value
        self._inner.x = value + 1

    @property
    def y(self):
        return self._outer.y

    @y.setter
    def y(self, value):
        self._outer.y = value
        self._inner.y = value + 1


def make_panel(display, pct=100):
    """`pct`: the saved brightness, so the start-up screens use it before the app's settings are loaded."""
    return StackPanel(display, pct)


class _Panel:
    """Shared plumbing: fonts, brightness, change detection, messages, animations."""

    W = 64

    def __init__(self, display, pct=100):
        self.display = display
        self.small = bitmap_font.load_font("/fonts/6x10.bdf")
        self.tiny = bitmap_font.load_font("/fonts/5x7.bdf")  # player names (2-4 characters)
        self.tiny.load_glyphs("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:.-+/ ")
        self.mid = bitmap_font.load_font("/fonts/7x14B.bdf")
        self.big = bitmap_font.load_font("/fonts/score-20.bdf")
        self.small.load_glyphs(" ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:.-+/")
        self.mid.load_glyphs(" ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:.-!+")
        self.big.load_glyphs("0123456789AD")
        self.pct = pct
        self._labels = []  # every label, so brightness can be reapplied (labels are unhashable)
        self.version = None
        self.last_second = None
        self.celebrated = None
        self.glow = None  # (team, start time) while a point's glow plays
        self.glow_step = None  # the glow's current step (0 = brightest), None when there is none
        self._glow_seen = None
        self.notice = None  # (text, team, until) after a side-out or the second server's turn
        self._base = None  # the scoreboard layout a game/match animation plays over
        self._colors_seen = False  # the "colors" setting last applied (False: none yet)
        self.test_until = 0  # a test pattern (see test_fill) holds the display until then
        self.test_group = None
        self.score_group = displayio.Group()
        self.timed_group = None  # built on first use
        self.anim = Animator(self.W, self.mid)
        self.icon = None  # (key, TileGrid) - one icon, moved between layouts
        self.icon_parent = None
        self.splash_match = None
        self.splash_until = 0
        self.splash_group = displayio.Group()
        self.splash_big = displayio.Group(scale=2, x=self.W // 2 - 8, y=1)
        self.splash_group.append(self.splash_big)
        self.splash_name = self._label(self.small, 0xFFFFFF, (0.5, 1.0), (self.W // 2, H - 1), self.splash_group)

        W = self.W
        self.msg_group = displayio.Group()
        self.msg_top = self._label(self.mid, ALERT, (0.5, 0.0), (W // 2, 0), self.msg_group)
        self.msg_bottom = self._label(self.mid, 0xFFFFFF, (0.5, 1.0), (W // 2, H), self.msg_group)
        self.msg_small_top = self._label(self.small, 0xFFFFFF, (0.5, 0.0), (W // 2, 2), self.msg_group)
        self.msg_small = self._label(self.small, 0xFFFFFF, (0.5, 1.0), (W // 2, H - 1), self.msg_group)
        display.root_group = self.msg_group

    def _label(self, font, color, anchor, pos, group=None):
        lbl = label.Label(font, text=" ", color=_scale(color, self.pct), anchor_point=anchor)
        lbl.anchored_position = pos
        lbl.base_color = color
        self._labels.append(lbl)
        (group if group is not None else self.score_group).append(lbl)
        return lbl

    def _rect(self, x, y, w, h, group=None):
        pal = displayio.Palette(1)
        rect = vectorio.Rectangle(pixel_shader=pal, width=w, height=h, x=x, y=y)
        rect.hidden = True
        (group if group is not None else self.score_group).append(rect)
        return rect, pal

    def _place_icon(self, group, key, x, y, show=True):
        """Put the sport icon in `group` at (x, y); there is one icon, shared by the layouts."""
        if self.icon is None or self.icon[0] != key:
            if self.icon is not None and self.icon_parent is not None:
                try:
                    self.icon_parent.remove(self.icon[1])
                except ValueError:
                    pass
            self.icon = (key, icons.make(key, self.pct))
            self.icon_parent = None
        tile = self.icon[1]
        if self.icon_parent is not group:
            if self.icon_parent is not None:
                self.icon_parent.remove(tile)
            group.append(tile)
            self.icon_parent = group
        tile.x, tile.y = x, y
        tile.hidden = not show

    def _outline(self, x, y, w, h, group=None):
        pal = displayio.Palette(2)
        pal[1] = 0x000000
        return _OutlineBox(group if group is not None else self.score_group, pal, x, y, w, h), pal

    def _text(self, lbl, text):
        text = text or " "
        if lbl.text != text:
            lbl.text = text

    def _color(self, lbl, color):
        lbl.base_color = color
        scaled = _scale(color, self.pct)
        if lbl.color != scaled:
            lbl.color = scaled

    def _fill(self, pal, color):
        scaled = _scale(color, self.pct)
        if pal[0] != scaled:
            pal[0] = scaled

    def _show(self, group):
        if self.display.root_group is not group:
            self.display.root_group = group

    def _is_shown(self, group):
        return self.display.root_group is group

    def _glow_amount(self, t):
        """How strongly team t's point glow shows now: 1.0 just after the point, easing out to 0."""
        if self.glow_step is None or self.glow[0] != t:
            return 0.0
        left = 1 - self.glow_step / GLOW_STEPS
        return left * left

    def _glowing(self, t, base, peak=0xFFFFFF):
        """`base`, or while team t's point glow plays, a blend from `peak` fading back to `base`."""
        a = self._glow_amount(t)
        return _mix(base, peak, a) if a else base

    def message(self, top=None, bottom=None, small_top=None, small=None, top_color=ALERT, bottom_color=0xFFFFFF):
        self._text(self.msg_top, top)
        self._color(self.msg_top, top_color)
        self._text(self.msg_bottom, bottom)
        self._color(self.msg_bottom, bottom_color)
        self._text(self.msg_small_top, small_top)
        self._color(self.msg_small_top, top_color)
        self._text(self.msg_small, small)
        self._color(self.msg_small, bottom_color)
        self._show(self.msg_group)

    def _dots(self, dots, v):
        for t in (0, 1):
            for i, (rect, pal) in enumerate(dots[t]):
                rect.hidden = i >= v["need"]
                self._fill(pal, TEAM_COLORS[t] if i < v["won"][t] else DOT_OFF)

    POINT_CODES = {"MATCH POINT": "MP", "SET POINT": "SP", "GAME POINT": "GP", "BREAK POINT": "BP"}

    def _center_text(self, v, now, second, wide=False):
        """Idle timer, alternating with a short status (e.g. TB) when there is one. At game, set, match or
        break point that shows instead of the timer, in the colour of the team that has it. Right after
        a side-out (or the second server's turn) that is said instead, in the colour of the team serving.
        `wide`: the court view's centred slot (8 characters) rather than the standard layout's (5)."""
        if v["over"]:
            return ("MATCH" if v["match_over"] else v["unit"]), 0xFFFFFF
        if self.notice and time.monotonic() < self.notice[2]:
            text, t, _ = self.notice
            return (NOTICE_WIDE if wide else NOTICE_SHORT).get(text, text[:8 if wide else 5]), TEAM_COLORS[t]
        if v["status"] and (second // 4) % 2 == 1:
            return "TB" if v["status"] == "TIEBREAK" else v["status"][:5], ALERT
        if v.get("point"):
            t, what = v["point"]
            return self.POINT_CODES.get(what, what[:5]), TEAM_COLORS[t]
        return fmt_secs(now - v["last_t"]), TIMER

    def test_fill(self, color, seconds):
        """Troubleshooting: fill every pixel with one colour (at the current brightness) for a while,
        e.g. to compare the brightness of the two screens."""
        if self.test_group is None:
            self.test_pal = displayio.Palette(1)
            self.test_group = displayio.Group()
            self.test_group.append(vectorio.Rectangle(pixel_shader=self.test_pal, width=self.display.width,
                                                      height=self.display.height, x=0, y=0))
        self.test_pal[0] = _scale(color, self.pct)
        self.test_until = time.monotonic() + seconds
        self._show(self.test_group)

    def update(self, app, net=None):
        """Redraw from the app. Cheap when nothing changed; call every loop."""
        if time.monotonic() < self.test_until:
            return
        if self.test_until:  # test pattern over: redraw the scoreboard
            self.test_until = 0
            self.version = None
        self.court_mode = app.meta.get("court", "over")
        picked = app.meta.get("colors")
        if picked != self._colors_seen:  # team colours changed in Settings: redraw everything
            self._colors_seen = picked
            TEAM_COLORS[:] = colors.as_ints(picked)
            self.version = None
        pct = app.meta.get("brightness", 100)
        if pct != self.pct:
            self.pct = pct
            self.version = None
            for lbl in self._labels:
                lbl.color = _scale(lbl.base_color, pct)
            if self.icon is not None:
                self.icon = (None, self.icon[1])  # rebuild at the new brightness

        # Scoring celebrations: a glow for an ordinary point, the full animation for a game, set or match.
        c = app.celebrate
        if c and c["n"] != self.celebrated:
            self.celebrated = c["n"]
            self.notice = None
            if c["level"] == "serve":  # a side-out or the second server: said for a moment, animations or not
                self.notice = (c["text"], c["tm"], time.monotonic() + NOTICE_SECS)
            elif app.meta.get("animations", True) and app.match:
                t = c["tm"]
                if c["level"] == "point":
                    self.anim.stop()
                    self.glow = (t, time.monotonic())
                else:
                    # on the scorer's half, over a black backdrop (the other half shows the new score)
                    self.glow = None
                    self.anim.start(t, c["text"], c["level"], TEAM_COLORS[t], self.pct, self.OY[t], True)
        playing = self.anim.step()
        if not playing and self._is_shown(self.anim.group):
            self.version = None  # animation over: show the scoreboard alone again
        if self.glow is not None:
            step = int((time.monotonic() - self.glow[1]) * GLOW_STEPS / GLOW_SECS)
            if step >= GLOW_STEPS:
                self.glow = None
            self.glow_step = step if self.glow is not None else None
        else:
            self.glow_step = None

        m = app.match
        if m is not None and self.start_group is not None:
            self.free_start_screen()  # once it's off the display (the splash has replaced it)
        # Start-of-match splash: the sport's icon (double size) and name.
        if m is not None and m.d["id"] != self.splash_match:
            self.splash_match = m.d["id"]
            self.splash_until = time.monotonic() + 2.5
            key = icons.icon_key(m.d["cfg"])
            while len(self.splash_big):
                self.splash_big.pop()
            self.splash_big.append(icons.make(key, self.pct))
            self._text(self.splash_name, icons.NAMES.get(key, "SCOREBOARD"))
            self._show(self.splash_group)
        if time.monotonic() < self.splash_until:
            return
        if self._is_shown(self.splash_group):
            self.version = None

        fast = m is not None and m.game.layout == "timed" and m.game.running
        second = int(time.monotonic() * 2)  # half-second ticks for blinking and timers
        tick = int(time.monotonic() * 10) if fast else second  # tenths for a running game clock
        if app.version == self.version and tick == self.last_second and self.glow_step == self._glow_seen:
            if playing:
                self._show(self.anim.group)
            return
        self.version = app.version
        self.last_second = tick
        self._glow_seen = self.glow_step
        blink_on = second % 2 == 0

        if m is None:
            self.start_screen(net or {}, second // 6)  # rotate every 3 seconds
            return
        if m.over() and app.clock() - m.game.last_t > FINISHED_IDLE_SECS:
            # A finished match nobody has touched for a while: show how to join instead, for the next
            # players. The match stays as it was; any change (undo, a new match) brings the board back.
            self.start_screen(net or {}, second // 6)
            return
        if app.alert and app.alert["k"] == "switch" and not playing:  # after any game/set animation
            self.message("SWITCH", "ENDS", top_color=ALERT, bottom_color=ALERT if blink_on else 0x806000)
            return
        v = m.view(app.clock())
        key = icons.icon_key(m.d["cfg"])
        if v["layout"] == "timed":
            self.draw_timed(v, key, blink_on)
            group = self.timed_group
        else:
            group = self.draw(v, app.clock(), second, blink_on, key) or self.score_group  # a layout may pick its own group
        if playing:
            self._base = group  # the animation covers the scorer's half; the rest shows this, up to date
            self._show(self.anim.group)
        else:
            self._show(group)


class StackPanel(_Panel):
    """Two 64x32 panels stacked into a 64x64 board. Team A is drawn in the first half of the frame
    buffer, which (as wired) shows on the bottom screen; team B in the second half, on the top screen."""

    W = 64
    OY = (0, 32)  # top of each team's panel
    SCORE_X = 18
    BOX_X = 37
    NUM_X = 61
    ROWS_Y = (12, 22)
    SINGLE_Y = 17
    DOT_X = (1, 4, 7)
    DOT_Y = 10
    NAME_CHARS = 5  # leaves room on the right of the name row for the timer / clock

    def __init__(self, display, pct=100):
        super().__init__(display, pct)
        # Everything is shown through one stage group, so a scoring animation can sit
        # on top of the scoreboard and cover only the panel of the team that scored.
        self.stage = displayio.Group()
        self._shown = None
        self.court_group = None  # court diagram (pickleball, badminton), built on first use
        self.start_group = None  # the Wi-Fi details shown before a match, built on first use
        # A full-screen black layer under everything. Changing it (see _show) makes the display redraw the
        # whole screen, so nothing of the previous layout is left behind when the next one is sparse.
        bg_pal = displayio.Palette(1)
        bg_pal[0] = 0x000000
        self._bg = vectorio.Rectangle(pixel_shader=bg_pal, width=self.W, height=64, x=0, y=0)
        display.root_group = self.stage
        # Centre the full-screen messages on the taller board. The screens are swapped as wired, so the
        # top lines go in the second half of the frame buffer (the top screen) and the bottom lines in
        # the first, each kept clear of the board's covered outer edge.
        self.msg_top.anchored_position = (32, 36)  # top screen, rows 4-17 as seen
        self.msg_small_top.anchored_position = (32, 34)
        self.msg_bottom.anchor_point = (0.5, 1.0)
        self.msg_bottom.anchored_position = (32, 28)  # bottom screen, rows 46-59 as seen
        self.msg_small.anchored_position = (32, 30)
        self.splash_big.y = 12
        self.splash_name.anchored_position = (32, 50)
        self._show(self.msg_group)

        self.dots = [[self._rect(x, oy + self.DOT_Y, 2, 2) for x in self.DOT_X] for oy in self.OY]
        self.boxes = [[self._outline(self.BOX_X, oy + self.ROWS_Y[r], BOX_W, BOX_H) for r in (0, 1)] for oy in self.OY]
        # serve marker when there's no player to highlight (foosball): beside the score
        self.balls = [self._rect(34, oy + 13, 3, 3) for oy in self.OY]
        self.names = [self._label(self.small, TEAM_COLORS[t], (0.0, 0.0), (1, self.OY[t])) for t in (0, 1)]
        self.timer = self._label(self.small, TIMER, (1.0, 0.0), (self.W - EDGE, 0))  # top panel, right
        self.scores = [self._label(self.big, SCORE, (0.5, 1.0), (self.SCORE_X, oy + H - EDGE)) for oy in self.OY]
        self.mids = [self._label(self.mid, GAMES, (0.5, 0.0), (self.BOX_X + BOX_W // 2, oy + 10)) for oy in self.OY]
        self.inits = [
            [self._label(self.tiny, PLAYER, (0.5, 0.5), (self.BOX_X + BOX_W // 2, oy + self.ROWS_Y[r] + BOX_H // 2 + 1))
             for r in (0, 1)]
            for oy in self.OY
        ]
        self.nums = [self._label(self.tiny, SERVER_NUM, (0.5, 0.5), (self.NUM_X, oy)) for oy in self.OY]

    # ---------------------------------------------------------------- display plumbing

    def _show(self, group):
        if group is self._shown:
            return
        self._shown = group
        if group in (self.score_group, self.timed_group, self.court_group):
            self._base = group
        while len(self.stage):
            self.stage.pop()
        self.stage.append(self._bg)
        if group is self.anim.group and self._base is not None:
            self.stage.append(self._base)
        self.stage.append(group)
        self._bg.hidden = True  # hide-then-show marks the whole screen for redrawing
        self._bg.hidden = False

    def _is_shown(self, group):
        return self._shown is group

    # ---------------------------------------------------------------- start-up

    # The start screen takes turns, so the QR codes stay up long enough to scan:
    #   JOIN WI-FI + a QR code a phone camera reads as "join this network" (the board's own network only)
    #   OPEN THE APP + a QR code of the app's address
    #   the details as text (network, password with all but its first character as dashes, address)
    START_TURNS = (("wifi", 8), ("url", 8), ("text", 5))  # (what, seconds)
    QR_LIGHT = 0xA0A0A0  # the code's light modules: dimmer than white, which is easier on phone cameras

    def start_screen(self, net, step=None):
        """Shown until a match starts: how to join the scoreboard. Text lines each sit wholly on one
        screen; a QR code is centred on the whole board, across the middle where the screens meet."""
        if self.start_group is None:
            # The smallest font (4x6, public domain), with lower-case letters: the Wi-Fi name and the first
            # character of the password are shown exactly as written (the rest of the password is dashes).
            # Loaded only now, because RAM is tight at start-up.
            gc.collect()
            micro = bitmap_font.load_font("/fonts/4x6.bdf")
            micro.load_glyphs("".join(chr(c) for c in range(32, 127)))
            g = displayio.Group()
            # No headings: the title and the network name on the screen that shows them (canvas rows
            # 32-63), the password and the address on the other, each pair centred on its screen.
            self.s_title = self._label(micro, ALERT, (0.5, 0.0), (32, 40), g)
            self.s_lines = [self._label(micro, 0xFFFFFF, (0.5, 0.0), (32, y), g) for y in (51, 7, 18)]
            # Above and below a QR code: rows 5-10 and 52-57 as seen (canvas rows 37 and 20)
            self.s_qr_head = self._label(micro, ALERT, (0.5, 0.0), (32, 37), g)
            self.s_qr_foot = self._label(micro, 0xFFFFFF, (0.5, 0.0), (32, 20), g)
            self.s_qr_pal = displayio.Palette(2)
            self.s_qr = {}  # what -> (text it encodes, [tile grids])
            self.s_turn = None
            self.start_group = g
        mode = net.get("mode")
        if mode == "ap":
            password = net.get("ap_password") or ""
            lines = [net.get("ap_ssid") or "", password[:1] + "-" * (len(password) - 1), net.get("ip") or ""]
        elif mode == "station":
            lines = [net.get("ssid") or "", "", net.get("ip") or ""]
        else:
            lines = ["NO WI-FI", "", ""]
        codes = {}
        if mode == "ap":
            import qr  # only for the start screen
            codes["wifi"] = qr.wifi_text(net.get("ap_ssid") or "", net.get("ap_password") or "")
        if mode in ("ap", "station") and net.get("ip"):
            codes["url"] = "http://%s/" % net["ip"]
        turns = [t for t in self.START_TURNS if t[0] == "text" or t[0] in codes]
        now = int(time.monotonic())
        cycle = sum(secs for _, secs in turns)
        at, turn = now % cycle, turns[-1][0]
        for what, secs in turns:
            if at < secs:
                turn = what
                break
            at -= secs
        if self.s_qr_pal[0] != _scale(self.QR_LIGHT, self.pct):
            self.s_qr_pal[0] = _scale(self.QR_LIGHT, self.pct)
            self.s_qr_pal[1] = 0x000000
        for what, text in codes.items():
            if what not in self.s_qr or self.s_qr[what][0] != text:
                self._make_qr(what, text)
        self._text(self.s_title, "SCOREBOARD")
        for lbl, text in zip(self.s_lines, lines):
            self._text(lbl, text[:15])  # 15 characters fit inside the covered edge
        if turn != self.s_turn:
            self.s_turn = turn
            for what, (_, tiles) in self.s_qr.items():
                for t in tiles:
                    t.hidden = what != turn
            for lbl in [self.s_title] + self.s_lines:
                lbl.hidden = turn != "text"
            self.s_qr_head.hidden = self.s_qr_foot.hidden = turn == "text"
            if turn == "wifi":
                self._text(self.s_qr_head, "JOIN WI-FI")
                self._text(self.s_qr_foot, (net.get("ap_ssid") or "")[:15])
            elif turn == "url":
                self._text(self.s_qr_head, "OPEN THE APP")
                self._text(self.s_qr_foot, (net.get("ip") or "")[:15])
        self._show(self.start_group)

    def _make_qr(self, what, text):
        """The QR code for `text`, as two tile grids: the top screen's part and the bottom screen's (the
        frame buffer has them the other way round, see StackPanel). 2 light modules of margin all round,
        which scanners need, and 1 LED per module."""
        import qr
        old = self.s_qr.pop(what, None)
        if old:
            for t in old[1]:
                self.start_group.remove(t)
        rows = qr.matrix(text)
        if rows is None:  # too long for the board (a very long network name and password)
            return
        n, quiet = len(rows), 2
        size = n + 2 * quiet
        x0 = y0 = (64 - size) // 2  # as seen; 15 for the 29-module Wi-Fi code: rows and columns 15-47
        top = 32 - y0  # rows on the top screen
        tiles = []
        for first, count, canvas_y in ((0, top, y0 + 32), (top, size - top, 0)):
            bm = displayio.Bitmap(size, count, 2)  # value 0 = light (the palette's first colour), 1 = dark
            for py in range(count):
                my = first + py - quiet
                if 0 <= my < n:
                    row = rows[my]
                    for mx in range(n):
                        if row[mx]:
                            bm[mx + quiet, py] = 1
            tile = displayio.TileGrid(bm, pixel_shader=self.s_qr_pal, x=x0, y=canvas_y)
            tile.hidden = True
            self.start_group.append(tile)
            tiles.append(tile)
        self.s_qr[what] = (text, tiles)
        self.s_turn = None  # show or hide it with the rest

    def free_start_screen(self):
        """Drop the start screen, its font (all 95 glyphs of 4x6) and its QR codes once a match is on: a
        few KB of RAM that would otherwise stay taken all game. It is rebuilt the next time it's needed."""
        if self.start_group is None or self._is_shown(self.start_group):
            return
        gone = [self.s_title, self.s_qr_head, self.s_qr_foot] + self.s_lines
        self._labels = [lbl for lbl in self._labels if not any(lbl is g for g in gone)]
        self.start_group = self.s_title = self.s_lines = self.s_qr_head = self.s_qr_foot = None
        self.s_qr = {}
        sys.modules.pop("qr", None)  # the QR encoder's code too: imported again if needed
        gc.collect()

    # ---------------------------------------------------------------- standard layout

    def _box(self, t, r, y, text, highlight):
        box, pal = self.boxes[t][r]
        lbl = self.inits[t][r]
        box.y = y
        box.hidden = not highlight
        self._fill(pal, SERVER_BOX)
        lbl.anchored_position = (self.BOX_X + BOX_W // 2, y + BOX_H // 2 + 1)
        self._text(lbl, text)
        self._color(lbl, SERVER_TEXT if highlight else PLAYER)

    # ---------------------------------------------------------------- court diagram
    # One 64x64 canvas (the two panels act as a single screen), top to bottom:
    #   A's court (0-18) | games-won dots and idle timer (22-28) | the call X-Y-Z (33-43) | B's court (45-63)
    # Teams are told apart by colour, so there are no team-name rows. Inside the courts every element
    # keeps a 1-row margin; the call and the timer are centred in the rows left above and below.
    # As displayed the screens are swapped, so the call is at the very top of the board and the
    # timer at the very bottom; the courts meet in the middle at the white net line.
    COURT_Y = (0, 45)
    COURT_HS = (19, 19)
    INFO_Y = 21
    CALL_Y = 31
    DOT_XS = ((1, 4, 7), (61, 58, 55))  # A's games-won dots on the left, B's on the right

    def _build_court(self):
        g = displayio.Group()
        W = self.W
        # 6x10, the next size down from the score's 7x14 bold; its 7-row digits start 1 row below the
        # label's top, so INFO_Y puts them in the middle of the free rows 19-31
        self.c_timer = self._label(self.small, TIMER, (0.5, 0.0), (W // 2, self.INFO_Y), g)
        self.c_dots = [[self._rect(x, self.INFO_Y + 3, 2, 2, g) for x in xs] for xs in self.DOT_XS]
        # the call is four labels so the scores can wear their team's colour: X, "-", Y, "-Z"
        self.c_call = [self._label(self.mid, 0xFFFFFF, (0.0, 0.0), (0, self.CALL_Y), g) for _ in range(4)]
        self.c_ball = []  # the sport's ball, in the server's court (one tile per team)
        self.c_ball_key = None
        self.c_frames = []
        self.c_slots = []  # [team][column] player name; column 0 = left on the board
        for t, cy in enumerate(self.COURT_Y):
            # the team's court, in the team's colour, inside the covered outer columns
            frame, pal = self._outline(EDGE, cy, W - 2 * EDGE, self.COURT_HS[t], g)
            frame.hidden = False
            self.c_frames.append((frame, pal))
            self.c_slots.append([self._label(self.tiny, PLAYER, (0.5, 0.5), (16 + 32 * c, cy + 10), g) for c in (0, 1)])
        # The point glow: a ring just inside each court's line, shown in the team's colour after a point
        # and fading out. Players, the ball and the dividers never reach these rows and columns.
        self.c_rings = []
        for t, cy in enumerate(self.COURT_Y):
            x, y, w, h = EDGE + 1, cy + 1, W - 2 * EDGE - 2, self.COURT_HS[t] - 2
            pal = displayio.Palette(1)
            sides = [vectorio.Rectangle(pixel_shader=pal, width=rw, height=rh, x=rx, y=ry)
                     for rx, ry, rw, rh in ((x, y, w, 1), (x, y + h - 1, w, 1), (x, y, 1, h), (x + w - 1, y, 1, h))]
            for r in sides:
                r.hidden = True
                g.append(r)
            self.c_rings.append((sides, pal))
        # a line down the middle of each court, in the team's colour, between its two service courts
        self.c_div = []
        for t, cy in enumerate(self.COURT_Y):
            rect, pal = self._rect(W // 2, cy, 1, self.COURT_HS[t], g)
            rect.hidden = False
            self.c_div.append(pal)
        # The net: the two courts' touching edges (the last row of the top screen's half of the
        # frame buffer and the first row of the other) drawn as one white line between the teams.
        # Added last so it runs unbroken over the ends of the dividers.
        self.c_net = []
        for y in (0, 63):
            rect, pal = self._rect(EDGE, y, W - 2 * EDGE, 1, g)
            rect.hidden = False
            self.c_net.append(pal)
        self.court_group = g

    def draw_court(self, v, now, second, blink_on, key):
        """Birds-eye view with the net in the middle: each team's court with its players where
        they stand (server and receiver at the baselines, partners at the net), the sport's ball
        in the server's court, and the call X-Y-Z (serving score, receiving score, server number).
        As the screens are wired, team B is the top court (facing down) and team A the bottom court
        (facing up); see Settings for the left/right choices."""
        if self.court_group is None:
            self._build_court()
        if self.c_ball_key != (key, self.pct):  # one ball tile per team, rebuilt for a new sport or brightness
            for tile in self.c_ball:
                self.court_group.remove(tile)
            self.c_ball = []
            for t in (0, 1):
                tile = icons.make(key, self.pct)
                tile.hidden = True
                self.court_group.append(tile)
                self.c_ball.append(tile)
            self.c_ball_key = (key, self.pct)
        server = v["server"]
        srv_side = None  # which court the server is standing in (R or L)
        if server is not None:
            for sd, ix in v["courts"][server[0]].items():
                if ix == server[1]:
                    srv_side = sd

        # the call, centred at the net
        big = v["big"]

        def shade(t):
            return 0x000000 if (v["over"] and v["winner"] == t and not blink_on) else TEAM_COLORS[t]

        if server is not None:
            s = server[0]
            segs = [(big[s], TEAM_COLORS[s]), ("-", TIMER), (big[1 - s], TEAM_COLORS[1 - s]),
                    ("-%d" % server[2] if server[2] else "", 0xFFFFFF)]
        else:  # game over: the final score, A first
            segs = [(big[0], shade(0)), ("-", TIMER), (big[1], shade(1)), ("", 0xFFFFFF)]
        x = (self.W - 7 * sum(len(text) for text, _ in segs)) // 2
        for lbl, (text, color) in zip(self.c_call, segs):
            self._text(lbl, text)
            self._color(lbl, color)
            pos = (x, self.CALL_Y)
            if lbl.anchored_position != pos:
                lbl.anchored_position = pos
            x += 7 * len(text)

        for pal in self.c_net:
            self._fill(pal, NET)
        for t, cy in enumerate(self.COURT_Y):
            self._fill(self.c_frames[t][1], TEAM_COLORS[t])
            self._fill(self.c_div[t], TEAM_COLORS[t])
            sides, ring_pal = self.c_rings[t]
            glow = self._glow_amount(t)
            if glow:
                self._fill(ring_pal, _mix(0x000000, TEAM_COLORS[t], glow))
            for r in sides:
                if r.hidden != (not glow):
                    r.hidden = not glow
            ball = self.c_ball[t]
            serve_col = None  # set once, below: never hide-then-show (the display refreshes in between)
            # The two screens are swapped (the Pico's cable plugs into the bottom screen), so the first
            # half of the frame buffer (team A) shows on the bottom screen and B's on the top. The net is
            # where the two courts meet: A's court has it at its top edge, B's at its bottom edge.
            # The baseline is the end of the court away from the net: the bottom for A, the top for B.
            # Text is 6 rows tall, drawn from 4 above its anchor row to 1 below it; both ends of both
            # courts leave 1 clear row inside the line. The 8-row ball is centred on the same row.
            base_y, net_y = (cy + 15, cy + 6) if t == 0 else (cy + 6, cy + 15)
            ball_y = cy + 2 if t == 0 else cy + 9
            for side in ("R", "L"):
                # over:   birds-eye. As displayed, B (top screen) faces down and A (bottom screen) faces up,
                #         so B's right-hand court is on the viewer's left and A's on the viewer's right
                # mirror: the same, flipped left-right
                # same:   every team's right court on the board's right (as if both stood at one end)
                right_col = 1 if (self.court_mode == "same" or (self.court_mode == "over") != bool(t)) else 0
                col = right_col if side == "R" else 1 - right_col
                idx = v["courts"][t].get(side)
                players = v["players"][t]
                lbl = self.c_slots[t][col]
                # the server and the player receiving the serve (the diagonal court) stand at the
                # baselines; everyone else is up at the net
                active = idx is not None and server is not None and side == srv_side
                self._text(lbl, players[idx] if idx is not None and idx < len(players) else " ")
                self._color(lbl, SERVER_TEXT if active else PLAYER)
                pos = (16 + 32 * col, base_y if active else (net_y if server is not None else cy + 10))
                if lbl.anchored_position != pos:
                    lbl.anchored_position = pos
                if active and t == server[0]:
                    serve_col = col
            if serve_col is None:
                if not ball.hidden:
                    ball.hidden = True
            else:
                # the ball, centred in the server's half at the net end of the court (the server
                # number is part of the call, so there is none beside the ball)
                bx = 32 * serve_col + 12
                if ball.x != bx or ball.y != ball_y:
                    ball.x, ball.y = bx, ball_y
                if ball.hidden:
                    ball.hidden = False
            for i, (rect, pal) in enumerate(self.c_dots[t]):
                rect.hidden = i >= v["need"]
                self._fill(pal, TEAM_COLORS[t] if i < v["won"][t] else DOT_OFF)
        text, color = self._center_text(v, now, second, wide=True)
        self._text(self.c_timer, text)
        self._color(self.c_timer, color)
        return self.court_group

    # ---------------------------------------------------------------- standard layout

    def draw(self, v, now, second, blink_on, key):
        if v.get("courts"):
            return self.draw_court(v, now, second, blink_on, key)
        server = v["server"]
        tennis_like = v["mid"][0] is not None
        self._place_icon(self.score_group, key, self.W - 9, self.OY[1] + 1)  # bottom panel, top right
        for t in (0, 1):
            oy = self.OY[t]
            rows = (oy + self.ROWS_Y[0], oy + self.ROWS_Y[1])
            single = oy + self.SINGLE_Y
            self._text(self.names[t], short_name(v["names"][t])[:self.NAME_CHARS].upper())
            self._color(self.names[t], 0x000000 if (v["over"] and v["winner"] == t and not blink_on)
                        else self._glowing(t, TEAM_COLORS[t]))
            self._text(self.scores[t], v["big"][t])
            self._color(self.scores[t], self._glowing(t, SCORE))
            self._text(self.mids[t], v["mid"][t] if tennis_like else " ")
            players = v["players"][t]
            is_serving = server is not None and server[0] == t
            ball, ball_pal = self.balls[t]
            ball.hidden = not (v["serving"] == t and server is None and not v["over"])
            self._fill(ball_pal, 0xFFFFFF)

            if tennis_like:
                # games above; only the server's initials below
                self._box(t, 0, rows[0], " ", False)
                if is_serving:
                    self._box(t, 1, rows[1], players[server[1]][:4], True)  # the box fits 4 characters
                else:
                    self._box(t, 1, rows[1], " ", False)
            else:
                for r in (0, 1):
                    if r >= len(players):
                        self._box(t, r, rows[r], " ", False)
                        continue
                    y = rows[r] if v["doubles"] else single
                    self._box(t, r, y, players[r][:4], is_serving and server[1] == r)

            num = self.nums[t]
            if is_serving and server[2]:
                row_y = rows[server[1]] if v["doubles"] else single
                num.anchored_position = (self.NUM_X, row_y + BOX_H // 2 + 1)
                self._text(num, str(server[2]))
            else:
                self._text(num, " ")
        self._dots(self.dots, v)
        text, color = self._center_text(v, now, second)
        self._text(self.timer, text)
        self._color(self.timer, color)

    # ---------------------------------------------------------------- timed games

    def _build_timed(self):
        g = displayio.Group()
        W = self.W
        self.t_names = [self._label(self.small, TEAM_COLORS[t], (0.0, 0.0), (1, self.OY[t]), g) for t in (0, 1)]
        self.t_clock = self._label(self.small, 0xFFFFFF, (1.0, 0.0), (W - EDGE, 0), g)  # top panel, right
        self.t_period = self._label(self.small, TIMER, (1.0, 0.0), (W - EDGE, self.OY[1]), g)  # bottom panel, right
        self.t_big = [self._label(self.big, SCORE, (0.5, 1.0), (W // 2, oy + H - EDGE), g) for oy in self.OY]
        self.t_mid = [self._label(self.mid, SCORE, (0.5, 0.5), (W // 2, oy + 21), g) for oy in self.OY]
        self.timed_group = g

    def draw_timed(self, v, key, blink_on):
        if self.timed_group is None:
            self._build_timed()
        clock = v["clock"]
        for t in (0, 1):
            self._text(self.t_names[t], short_name(v["names"][t])[:self.NAME_CHARS].upper())
            self._color(self.t_names[t], self._glowing(t, TEAM_COLORS[t]))
        if v["over"]:
            self._text(self.t_clock, "FINAL")
            self._color(self.t_clock, 0xFFFFFF)
            self._text(self.t_period, " ")
        else:
            if clock["running"]:
                ccolor = 0xFF2000 if clock["low"] else 0xFFFFFF
            else:
                ccolor = ALERT  # stopped
            self._text(self.t_clock, clock["text"])
            self._color(self.t_clock, ccolor)
            self._text(self.t_period, "TIED" if clock["tied"] else clock["period_text"])
        big_ok = max(int(b) for b in v["big"]) < 1000
        for t in (0, 1):
            text = v["big"][t]
            off = v["over"] and v["winner"] == t and not blink_on
            self._text(self.t_big[t], text if big_ok else " ")
            self._text(self.t_mid[t], " " if big_ok else text)
            self._color(self.t_big[t], 0x000000 if off else self._glowing(t, SCORE))
            self._color(self.t_mid[t], 0x000000 if off else self._glowing(t, SCORE))
