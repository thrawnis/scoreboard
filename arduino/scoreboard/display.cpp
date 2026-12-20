// Port of panel.py (StackPanel) and anim.py: see display.h. Positions, colours and drawing order follow
// the Python; the comments there explain the layouts.
#include "display.h"

#include <algorithm>
#include <cmath>

#include "fonts.h"
#include "icons.h"
#include "pyval.h"

using pyval::fmt;

namespace {

const int H = 32;  // one team's half of the frame buffer
const int EDGE = 1;
const uint32_t SCORE = 0xFFC800, TIMER = 0xC8E8FF, NET = 0xFFFFFF, SERVER_BOX = 0x30FF30, SERVER_TEXT = 0xFFFFFF,
               PLAYER = 0x707070, SERVER_NUM = 0xFFFFFF, GAMES = 0xFFFFFF, DOT_OFF = 0x282828, ALERT = 0xFFC800,
               QR_LIGHT = 0xA0A0A0;
const int BOX_W = 22, BOX_H = 9;
const double GLOW_SECS = 1.0, NOTICE_SECS = 2, FINISHED_IDLE_SECS = 180, SERVE_FLASH_SECS = 0.9;
const int GLOW_STEPS = 12, GLOW_TIMES = 2, FRAMES = 6;  // a point: the glow, GLOW_SECS each time
const int OY[2] = {0, 32};

// standard layout
const int SCORE_X = 18, BOX_X = 37, NUM_X = 61, ROWS_Y[2] = {12, 22}, SINGLE_Y = 17, DOT_X[3] = {1, 4, 7}, DOT_Y = 10,
          NAME_CHARS = 5;
// court view
const int DOT_XS[2][3] = {{1, 4, 7}, {61, 58, 55}};

uint32_t mix(uint32_t base, uint32_t peak, double amount) {
  uint32_t out = 0;
  for (int shift : {16, 8, 0}) {
    int b = (base >> shift) & 0xFF, p = (peak >> shift) & 0xFF;
    out |= (uint32_t)(int)(b + (p - b) * amount) << shift;
  }
  return out;
}

std::string shortName(const std::string &name) {  // drop a leading "Team "
  if (name.size() > 5 && pyval::lower(name.substr(0, 5)) == "team ") return name.substr(5);
  return name;
}

std::string fmtSecs(double s) {
  int n = (int)std::max(0.0, s);
  if (n >= 20 * 60) return "--:--";  // after 20 minutes the timer just shows dashes
  return fmt("%d:%02d", n / 60, n % 60);
}

std::string head(const std::string &s, size_t n) { return s.size() > n ? s.substr(0, n) : s; }

std::string jstr(JsonVariantConst v) { return v.is<const char *>() ? v.as<const char *>() : ""; }

}  // namespace

void Display::label(Canvas &cv, const Font &f, const std::string &text, double ax, double ay, int x, int y,
                    uint32_t color) {
  Label l(&f, text.empty() ? " " : text);  // as panel.py's _text(): never an empty label
  l.anchor(ax, ay, x, y);
  l.draw(cv, scale(color, pct));
}

double Display::glowAmount(int t) const {
  if (glowStep < 0 || glowTeam != t) return 0.0;
  double left = 1 - (double)(glowStep % GLOW_STEPS) / GLOW_STEPS;
  return left * left;
}

uint32_t Display::glowing(int t, uint32_t base) const {
  double a = glowAmount(t);
  return a ? mix(base, 0xFFFFFF, a) : base;
}

void Display::message(Canvas &cv, const std::string &top, const std::string &bottom, const std::string &smallTop,
                      const std::string &small, uint32_t topColor, uint32_t bottomColor) {
  // The screens are swapped as wired: the top lines go in the second half of the frame buffer.
  label(cv, FONT_7X14B, top, 0.5, 0.0, 32, 36, topColor);  // top screen, rows 4-17 as seen
  label(cv, FONT_7X14B, bottom, 0.5, 1.0, 32, 28, bottomColor);  // bottom screen, rows 46-59 as seen
  label(cv, FONT_6X10, smallTop, 0.5, 0.0, 32, 34, topColor);
  label(cv, FONT_6X10, small, 0.5, 1.0, 32, 30, bottomColor);
}

void Display::render(app::App &app, const NetInfo &net, double mono, Canvas &cv) {
  frame(app, net, mono, cv);
  // A dim blue dot for each connected clicker (up to 4), from the bottom-right corner leftwards, inside the
  // case's edge (each only where its pixel is free: full-width text such as SIDE OUT uses them)
  cv.ox = cv.oy = 0;
  const int y = 30;  // the frame's row 30 shows as the board's second-to-last row
  if (mono >= testUntil)
    for (int i = 0; i < std::min(app.clickerCount, 4); i++) {
      int x = 62 - 2 * i;
      if (cv.px[y * Canvas::W + x] == 0) cv.set(x, y, scale(0x0030C0, pct));
    }
}

void Display::frame(app::App &app, const NetInfo &net, double mono, Canvas &cv) {
  cv.clear();
  cv.ox = cv.oy = 0;
  monoNow = mono;
  JsonObjectConst meta = app.meta.as<JsonObjectConst>();
  pct = meta["brightness"].is<int>() ? meta["brightness"].as<int>() : 100;
  if (mono < testUntil) {  // troubleshooting: one colour on every pixel
    cv.fill(0, 0, 64, 64, scale(testColor, pct));
    return;
  }
  // Idle: dimmed to a quarter of the brightness until something happens (saves the power bank)
  if (app.version != lastVersion || app.poke != lastPoke || (app.match && app.match->game->isRunning()) ||
      lastVersion < 0) {
    lastVersion = app.version;
    lastPoke = app.poke;
    lastActive = mono;
  }
  dimmed = mono - lastActive > IDLE_DIM_SECS;
  if (dimmed) pct = std::max(5, pct / 4);
  // A note from the clicker (UNDO, REMATCH, GAME 2...): a moment, full screen, before anything else
  if (app.note.n != notedN) {
    notedN = app.note.n;
    noteUntil = mono + 1.2;
  }
  if (mono < noteUntil) {
    message(cv, app.note.top, app.note.bottom, "", "", 0xFFFFFF, 0xFFFFFF);
    return;
  }
  team[0] = app::colorAt(meta["colors"], 0);
  team[1] = app::colorAt(meta["colors"], 1);

  // Scoring celebrations: a glow for an ordinary point, the full animation for a game, set or match.
  if (app.undone != undoneSeen) {  // an undo: stop celebrating what was undone
    undoneSeen = app.undone;
    glowTeam = -1;
    serveFlashTeam = -1;
    anim.active = false;
  }
  const app::Celebrate &c = app.celebrate;
  if (c.n != celebrated) {
    celebrated = c.n;
    noticeText.clear();
    bool animations = meta["animations"].isNull() ? true : pyval::truthy(meta["animations"]);
    if (c.level == "serve") {  // a side-out or the second server: said for a moment, animations or not
      noticeText = c.text;
      noticeTeam = c.tm;
      noticeUntil = mono + NOTICE_SECS;
      glowTeam = -1;
      if (animations) {  // and the new server's box blinks
        serveFlashTeam = c.tm;
        serveFlashStart = mono;
      }
    } else if (animations && app.match) {
      if (c.level == "point") {
        anim.active = false;
        glowTeam = c.tm;
        glowStart = mono;
      } else {
        glowTeam = -1;
        anim.active = true;
        anim.big = c.level == "unit" || c.level == "match";
        anim.duration = anim.big ? 2.4 : 1.2;
        anim.t0 = mono;
        anim.oy = OY[c.tm];
        anim.teamColor = scale(team[c.tm], pct);
        anim.white = scale(0xFFFFFF, pct);
        anim.caption = head(pyval::upper(c.text.empty() ? " " : c.text), 9);
      }
    }
  }
  if (anim.active && (mono - anim.t0) / anim.duration >= 1) anim.active = false;
  bool playing = anim.active;
  glowStep = -1;
  if (glowTeam >= 0) {
    int step = (int)((mono - glowStart) * GLOW_STEPS / GLOW_SECS);
    if (step >= GLOW_STEPS * GLOW_TIMES)
      glowTeam = -1;
    else
      glowStep = step;
  }

  sports::Match *m = app.match.get();
  std::string key;
  if (m) key = icons::iconKey(m->cfg.sport, m->cfg.preset);
  // Start-of-match splash: the sport's icon (double size) and name.
  if (m && m->d["id"].as<long>() != splashMatch) {
    splashMatch = m->d["id"].as<long>();
    splashUntil = mono + 2.5;
  }
  if (m && mono < splashUntil) {
    splash(cv, key);
    return;
  }
  int second = (int)(mono * 2);  // half-second ticks for blinking and timers
  bool blink = second % 2 == 0;
  if (!m) {
    startScreen(cv, net, mono);
    return;
  }
  if (m->matchOver() && app.clock() - m->game->last_t > FINISHED_IDLE_SECS) {
    // A finished match nobody has touched for a while: show how to join instead, for the next players.
    startScreen(cv, net, mono);
    return;
  }
  if (app.alert.on && app.alert.k == "switch" && !playing) {  // after any game/set animation
    message(cv, "SWITCH", "ENDS", "", "", ALERT, blink ? ALERT : 0x806000);
    return;
  }
  matchWinner = m->matchOver() ? m->matchWinner() : -1;
  setupMode = app.setupStage();
  JsonDocument vd;
  double now = app.clock();
  m->view(now, vd.to<JsonObject>());
  JsonObjectConst v = vd.as<JsonObjectConst>();
  if (jstr(v["layout"]) == "timed")
    timed(cv, v, blink);
  else if (!v["courts"].isNull())
    court(cv, v, now, second, blink, key);
  else
    standard(cv, v, now, second, blink, key);
  if (playing) drawAnim(cv, mono);  // on the scorer's half; the rest shows the new score
}

std::string Display::centerText(JsonObjectConst v, double now, int second, bool wide, uint32_t &color) {
  double mono = monoNow;
  // Idle timer, alternating with a short status (e.g. TB). At game, set, match or break point that shows
  // instead of the timer; right after a side-out (or the second server's turn) that is said instead.
  if (v["over"].as<bool>()) {
    color = 0xFFFFFF;
    // the match is over: MATCH, OVER, the winner's name, WINS (1.5 s each; a tie leaves out the winner).
    // A clicker press then starts a rematch.
    if (v["match_over"].as<bool>()) {
      int phase = (int)((long)(mono / 1.5) % (matchWinner >= 0 ? 4 : 2));
      if (phase == 2) {
        color = team[matchWinner];
        std::string name = jstr(v["names"][matchWinner]);  // "TEAM B" when it fits, else "B"
        size_t room = wide ? 8 : 5;
        return pyval::upper(head(name.size() <= room ? name : shortName(name), room));
      }
      return phase == 0 ? "MATCH" : phase == 1 ? "OVER" : "WINS";
    }
    return jstr(v["unit"]);
  }
  if (setupMode) {  // choosing the starting arrangement with the clicker: press for the next, double to play
    color = (second % 2 == 0) ? 0xFFFFFF : 0x404040;
    return "SETUP";
  }
  if (!noticeText.empty() && mono < noticeUntil) {
    color = team[noticeTeam];
    if (noticeText == "SIDE OUT") return wide ? "SIDE OUT" : "S/OUT";
    if (noticeText == "2ND SERVER") return wide ? "SERVER 2" : "SRV 2";
    return head(noticeText, wide ? 8 : 5);
  }
  std::string status = jstr(v["status"]);
  if (!status.empty() && (second / 4) % 2 == 1) {
    color = ALERT;
    return status == "TIEBREAK" ? "TB" : head(status, 5);
  }
  if (v["point"].is<JsonArrayConst>()) {
    int t = v["point"][0].as<int>();
    std::string what = jstr(v["point"][1]);
    color = team[t];
    if (what == "MATCH POINT") return "MP";
    if (what == "SET POINT") return "SP";
    if (what == "GAME POINT") return "GP";
    if (what == "BREAK POINT") return "BP";
    return head(what, 5);
  }
  color = TIMER;
  return fmtSecs(now - v["last_t"].as<double>());
}

// ---------------------------------------------------------------- start-up

void Display::startScreen(Canvas &cv, const NetInfo &net, double mono) {
  // Takes turns, so the QR codes stay up long enough to scan: JOIN WI-FI + a code a phone camera reads as
  // "join this network" (the board's own network only), OPEN THE APP + the app's address, the details.
  std::string lines[3];
  if (net.mode == "ap") {
    std::string pw = net.ap_password;
    lines[0] = net.ap_ssid;
    lines[1] = pw.empty() ? "" : pw.substr(0, 1) + std::string(pw.size() - 1, '-');
    lines[2] = net.ip;
  } else if (net.mode == "station") {
    lines[0] = net.ssid;
    lines[2] = net.ip;
  } else {
    lines[0] = "NO WI-FI";
  }
  std::string codes[2];  // wifi, url
  if (net.mode == "ap") codes[0] = qr::wifiText(net.ap_ssid, net.ap_password);
  if ((net.mode == "ap" || net.mode == "station") && !net.ip.empty()) codes[1] = "http://" + net.ip + "/";
  struct Turn {
    const char *what;
    int secs, code;
  } all[] = {{"wifi", 8, 0}, {"url", 8, 1}, {"text", 5, -1}};
  std::vector<Turn> turns;
  for (auto &t : all)
    if (t.code < 0 || !codes[t.code].empty()) turns.push_back(t);
  int cycle = 0;
  for (auto &t : turns) cycle += t.secs;
  int at = (int)mono % cycle;
  Turn turn = turns.back();
  for (auto &t : turns) {
    if (at < t.secs) {
      turn = t;
      break;
    }
    at -= t.secs;
  }
  startTurn = turn.what;
  for (int i = 0; i < 2; i++)
    if (codes[i] != qrText[i]) {
      qrText[i] = codes[i];
      qrRows[i] = codes[i].empty() ? qr::Matrix() : qr::matrix(codes[i]);
    }
  if (turn.code < 0) {
    label(cv, FONT_4X6, "SCOREBOARD", 0.5, 0.0, 32, 40, ALERT);
    const int ys[3] = {51, 7, 18};
    for (int i = 0; i < 3; i++) label(cv, FONT_4X6, head(lines[i], 15), 0.5, 0.0, 32, ys[i], 0xFFFFFF);
    return;
  }
  // above and below the code: rows 5-10 and 52-57 as seen (canvas rows 37 and 20)
  label(cv, FONT_4X6, turn.code == 0 ? "JOIN WI-FI" : "OPEN THE APP", 0.5, 0.0, 32, 37, ALERT);
  label(cv, FONT_4X6, head(turn.code == 0 ? net.ap_ssid : net.ip, 15), 0.5, 0.0, 32, 20, 0xFFFFFF);
  const qr::Matrix &rows = qrRows[turn.code];
  if (rows.empty()) return;  // too long for the board
  // Dark on a dim light square, 2 modules of margin (scanners need it), 1 LED per module, centred on the
  // whole board: rows y0.. as seen, the top screen's part in the frame buffer's second half.
  int n = (int)rows.size(), quiet = 2, size = n + 2 * quiet;
  int x0 = (64 - size) / 2, y0 = x0;
  uint32_t light = scale(QR_LIGHT, pct);
  for (int py = 0; py < size; py++) {
    int seen = y0 + py;
    int fy = seen < 32 ? seen + 32 : seen - 32;
    int my = py - quiet;
    for (int px = 0; px < size; px++) {
      int mx = px - quiet;
      bool dark = my >= 0 && my < n && mx >= 0 && mx < n && rows[my][mx];
      cv.set(x0 + px, fy, dark ? 0 : light);
    }
  }
}

void Display::splash(Canvas &cv, const std::string &key) {
  bool known = false;
  for (const auto &e : icons::ICONS)
    if (key == e.key) known = true;
  icons::find(key).icon.draw(cv, 24, 12, pct, 2);  // double size, in the bottom screen's half
  label(cv, FONT_6X10, known ? icons::find(key).name : "SCOREBOARD", 0.5, 1.0, 32, 50, 0xFFFFFF);
}

// ---------------------------------------------------------------- court view

// A point's streak: a white light with a fading tail runs once round a box's border (clockwise from the
// top-left corner, easing out), over `progress` 0..1.
void Display::comet(Canvas &cv, int x, int y, int w, int h, uint32_t base, double progress) {
  if (progress < 0 || progress >= 1) return;
  int per = 2 * (w + h) - 4;  // the border's pixels
  double ease = 1 - (1 - progress) * (1 - progress);
  int head = (int)(ease * per);
  const int TAIL = 14;
  for (int i = 0; i < TAIL; i++) {
    int k = ((head - i) % per + per) % per, px, py;
    if (k < w) {
      px = x + k, py = y;
    } else if (k < w + h - 1) {
      px = x + w - 1, py = y + (k - w + 1);
    } else if (k < 2 * w + h - 2) {
      px = x + w - 1 - (k - (w + h - 2)), py = y + h - 1;
    } else {
      px = x, py = y + h - 1 - (k - (2 * w + h - 3));
    }
    double a = 1 - (double)i / TAIL;
    cv.fill(px, py, 1, 1, scale(mix(base, 0xFFFFFF, a * (1 - progress * 0.5)), pct));
  }
}

// The court sports (pickleball, badminton), in play and in the clicker's setup: no drawn court, so it reads
// the same from either end. At the top, the call (the serving team's score first, the server number) or,
// in setup, the step's name. Per team, in a box of its colour on its own screen (A bottom, B top): "L" and
// the player in the left court, "R" and the one on the right, the ball to the left of the server's letter.
// At the bottom, the idle timer or a status (SETUP in setup), with each team's games won as dots.
void Display::court(Canvas &cv, JsonObjectConst v, double now, int second, bool blink, const std::string &key) {
  auto fy = [](int seen) { return (seen + 32) % 64; };  // a row as seen -> the frame buffer's row
  JsonVariantConst server = v["server"];
  bool hasServer = server.is<JsonArrayConst>();
  int srvTeam = hasServer ? server[0].as<int>() : -1, srvIdx = hasServer ? server[1].as<int>() : -1;
  int need = v["need"] | 0;
  uint32_t timerColor;
  std::string timerText = centerText(v, now, second, true, timerColor);  // the idle timer's slot
  JsonArrayConst big = v["big"].as<JsonArrayConst>();
  struct Seg {
    std::string text;
    uint32_t color;
  } segs[4];
  auto shade = [&](int t) -> uint32_t {
    return (v["over"].as<bool>() && v["winner"].is<int>() && v["winner"].as<int>() == t && !blink) ? 0 : team[t];
  };
  if (setupMode) {  // the clicker's setup: no score, the step's name
    segs[0] = {setupMode == 1 ? "PLAYERS" : "SERVE", 0xFFFFFF};
  } else if (hasServer) {
    int num = server[2].as<int>();
    segs[0] = {jstr(big[srvTeam]), team[srvTeam]};
    segs[1] = {"-", TIMER};
    segs[2] = {jstr(big[1 - srvTeam]), team[1 - srvTeam]};
    segs[3] = {num ? fmt("-%d", num) : "", 0xFFFFFF};
  } else {  // game over: the final score, A first
    segs[0] = {jstr(big[0]), shade(0)};
    segs[1] = {"-", TIMER};
    segs[2] = {jstr(big[1]), shade(1)};
  }
  if (!setupMode && glowTeam >= 0)  // a point: the scorer's number flashes white, then fades back
    for (auto &sg : segs)
      if (!sg.text.empty() && sg.color == team[glowTeam]) sg.color = glowing(glowTeam, team[glowTeam]);
  int total = 0;
  for (auto &sg : segs) total += (int)sg.text.size();
  int x = (64 - 7 * total);
  x = x >= 0 ? x / 2 : -((-x + 1) / 2);  // Python's // (floor)
  for (auto &sg : segs) {  // digits on rows 1-10 as seen
    if (!sg.text.empty()) label(cv, FONT_7X14B, sg.text, 0.0, 0.0, x, fy(-1), sg.color);
    x += 7 * (int)sg.text.size();
  }
  // as seen: each team's box (top row; 19 rows, inside the covered outer columns), its lines' text tops
  const int BOX_Y[2] = {33, 12}, LINE_Y[2][2] = {{34, 42}, {13, 21}};
  for (int t = 0; t < 2; t++) {
    int by = fy(BOX_Y[t]);
    cv.outline(EDGE, by, 64 - 2 * EDGE, 19, scale(shade(t), pct));
    double g = glowAmount(t);  // the point glow: a ring just inside the box
    if (g) cv.outline(EDGE + 1, by + 1, 64 - 2 * EDGE - 2, 17, scale(mix(0, team[t], g), pct));
    if (g) comet(cv, EDGE, by, 64 - 2 * EDGE, 19, team[t], std::fmod((monoNow - glowStart) / GLOW_SECS, 1.0));
    if (t == serveFlashTeam && !setupMode) {  // a side-out: the new server's box blinks white 3 times
      double e = monoNow - serveFlashStart;
      if (e >= SERVE_FLASH_SECS)
        serveFlashTeam = -1;
      else if ((int)(e * 6 / SERVE_FLASH_SECS) % 2 == 0) {
        cv.outline(EDGE, by, 64 - 2 * EDGE, 19, scale(0xFFFFFF, pct));
        cv.outline(EDGE + 1, by + 1, 64 - 2 * EDGE - 2, 17, scale(team[t], pct));
      }
    }
    JsonArrayConst players = v["players"][t].as<JsonArrayConst>();
    int line = 0, lines = (int)v["courts"][t].as<JsonObjectConst>().size();
    for (const char *side : {"L", "R"}) {
      JsonVariantConst idxv = v["courts"][t][side];
      if (idxv.isNull()) continue;
      int idx = idxv.as<int>();
      int y = fy(lines == 1 ? BOX_Y[t] + 5 : LINE_Y[t][line++]);  // singles: the one line in the middle
      bool serving = t == srvTeam && idx == srvIdx;
      if (serving) icons::find(key).icon.draw(cv, 3, y + 1, pct);
      label(cv, FONT_6X10, side, 0.0, 0.0, 13, y, team[t]);
      label(cv, FONT_6X10, idx < (int)players.size() ? jstr(players[idx]) : " ", 0.0, 0.0, 23, y,
            serving ? SERVER_TEXT : PLAYER);
    }
  }
  label(cv, FONT_6X10, timerText, 0.5, 0.0, 32, fy(52), timerColor);
  for (int t = 0; t < 2; t++)
    for (int i = 0; i < 3; i++)
      if (i < need) cv.fill(DOT_XS[t][i], fy(55), 2, 2, scale(i < v["won"][t].as<int>() ? team[t] : DOT_OFF, pct));
}

// ---------------------------------------------------------------- standard layout

void Display::standard(Canvas &cv, JsonObjectConst v, double now, int second, bool blink, const std::string &key) {
  JsonVariantConst server = v["server"];
  bool hasServer = server.is<JsonArrayConst>();
  bool tennisLike = !v["mid"][0].isNull();
  bool doubles = v["doubles"].as<bool>();
  bool over = v["over"].as<bool>();
  int need = v["need"] | 0;
  struct Box {
    int y = 0;
    std::string text = " ";
    bool hl = false;
  } boxes[2][2];
  bool ball[2];
  std::string numText[2] = {" ", " "};
  int numY[2] = {OY[0], OY[1]};
  for (int t = 0; t < 2; t++) {
    int oy = OY[t];
    int rows[2] = {oy + ROWS_Y[0], oy + ROWS_Y[1]};
    int single = oy + SINGLE_Y;
    JsonArrayConst players = v["players"][t].as<JsonArrayConst>();
    bool serving = hasServer && server[0].as<int>() == t;
    ball[t] = v["serving"].is<int>() && v["serving"].as<int>() == t && !hasServer && !over;
    auto box = [&](int r, int y, const std::string &text, bool hl) { boxes[t][r] = {y, text.empty() ? " " : text, hl}; };
    if (tennisLike) {  // games above; only the server's initials below
      box(0, rows[0], " ", false);
      if (serving)
        box(1, rows[1], head(jstr(players[server[1].as<int>()]), 4), true);
      else
        box(1, rows[1], " ", false);
    } else {
      for (int r = 0; r < 2; r++) {
        if (r >= (int)players.size()) {
          box(r, rows[r], " ", false);
          continue;
        }
        int y = doubles ? rows[r] : single;
        box(r, y, head(jstr(players[r]), 4), serving && server[1].as<int>() == r);
      }
    }
    if (serving && server[2].as<int>()) {
      int rowY = doubles ? rows[server[1].as<int>()] : single;
      numY[t] = rowY + BOX_H / 2 + 1;
      numText[t] = fmt("%d", server[2].as<int>());
    }
  }
  // drawing order as the score group: dots, boxes, balls, names, timer, scores, games, initials, numbers, icon
  for (int t = 0; t < 2; t++)
    for (int i = 0; i < 3; i++)
      if (i < need) cv.fill(DOT_X[i], OY[t] + DOT_Y, 2, 2, scale(i < v["won"][t].as<int>() ? team[t] : DOT_OFF, pct));
  for (int t = 0; t < 2; t++)
    for (int r = 0; r < 2; r++)
      if (boxes[t][r].hl) {
        cv.fill(BOX_X, boxes[t][r].y, BOX_W, BOX_H, scale(SERVER_BOX, pct));
        cv.fill(BOX_X + 1, boxes[t][r].y + 1, BOX_W - 2, BOX_H - 2, 0);
      }
  for (int t = 0; t < 2; t++)
    if (ball[t]) cv.fill(34, OY[t] + 13, 3, 3, scale(0xFFFFFF, pct));
  for (int t = 0; t < 2; t++) {
    bool off = over && v["winner"].is<int>() && v["winner"].as<int>() == t && !blink;
    std::string name = pyval::upper(head(shortName(jstr(v["names"][t])), NAME_CHARS));
    label(cv, FONT_6X10, name, 0.0, 0.0, 1, OY[t], off ? 0 : glowing(t, team[t]));
  }
  uint32_t tcolor;
  std::string ttext = centerText(v, now, second, false, tcolor);
  label(cv, FONT_6X10, ttext, 1.0, 0.0, 64 - EDGE, 0, tcolor);
  for (int t = 0; t < 2; t++)
    label(cv, FONT_SCORE, jstr(v["big"][t]), 0.5, 1.0, SCORE_X, OY[t] + H - EDGE, glowing(t, SCORE));
  for (int t = 0; t < 2; t++)
    label(cv, FONT_7X14B, tennisLike ? jstr(v["mid"][t]) : " ", 0.5, 0.0, BOX_X + BOX_W / 2, OY[t] + 10, GAMES);
  for (int t = 0; t < 2; t++)
    for (int r = 0; r < 2; r++)
      label(cv, FONT_5X7, boxes[t][r].text, 0.5, 0.5, BOX_X + BOX_W / 2, boxes[t][r].y + BOX_H / 2 + 1,
            boxes[t][r].hl ? SERVER_TEXT : PLAYER);
  for (int t = 0; t < 2; t++) label(cv, FONT_5X7, numText[t], 0.5, 0.5, NUM_X, numY[t], SERVER_NUM);
  icons::find(key).icon.draw(cv, 64 - 9, OY[1] + 1, pct);  // bottom panel, top right
}

// ---------------------------------------------------------------- timed games

void Display::timed(Canvas &cv, JsonObjectConst v, bool blink) {
  JsonObjectConst clock = v["clock"];
  bool over = v["over"].as<bool>();
  for (int t = 0; t < 2; t++)
    label(cv, FONT_6X10, pyval::upper(head(shortName(jstr(v["names"][t])), NAME_CHARS)), 0.0, 0.0, 1, OY[t],
          glowing(t, team[t]));
  std::string ctext, ptext;
  uint32_t ccolor;
  if (over) {
    ctext = "FINAL";
    ccolor = 0xFFFFFF;
    ptext = " ";
    if (matchWinner >= 0 && (long)(monoNow / 1.5) % 2) {  // FINAL, then the winner's name and WINS
      ctext = pyval::upper(head(shortName(jstr(v["names"][matchWinner])), NAME_CHARS));
      ccolor = team[matchWinner];
      ptext = "WINS";
    }
  } else {
    ccolor = clock["running"].as<bool>() ? (clock["low"].as<bool>() ? 0xFF2000 : 0xFFFFFF) : ALERT;  // stopped
    ctext = jstr(clock["text"]);
    ptext = clock["tied"].as<bool>() ? "TIED" : jstr(clock["period_text"]);
  }
  label(cv, FONT_6X10, ctext, 1.0, 0.0, 64 - EDGE, 0, ccolor);  // top panel, right
  label(cv, FONT_6X10, ptext, 1.0, 0.0, 64 - EDGE, OY[1], TIMER);  // bottom panel, right
  bool bigOk = std::max(atoi(jstr(v["big"][0]).c_str()), atoi(jstr(v["big"][1]).c_str())) < 1000;
  for (int pass = 0; pass < 2; pass++)
    for (int t = 0; t < 2; t++) {
      bool off = over && v["winner"].is<int>() && v["winner"].as<int>() == t && !blink;
      uint32_t color = off ? 0 : glowing(t, SCORE);
      std::string text = jstr(v["big"][t]);
      if (pass == 0)
        label(cv, FONT_SCORE, bigOk ? text : " ", 0.5, 1.0, 32, OY[t] + H - EDGE, color);
      else
        label(cv, FONT_7X14B, bigOk ? " " : text, 0.5, 0.5, 32, OY[t] + 21, color);
    }
}

// ---------------------------------------------------------------- game / set / match animation

void Display::drawAnim(Canvas &cv, double mono) {
  // On the winner's half, over a black backdrop: a frame in the team's colour grows out from the middle
  // (FRAMES sizes, the largest 1 pixel inside the half), then the caption; for a set or match it flashes.
  double tn = (mono - anim.t0) / anim.duration;
  cv.oy = anim.oy;
  cv.fill(0, 0, 64, H, 0);
  double grow = std::min(1.0, tn / 0.4);  // the frame reaches the edges at 40% of the time
  int k = std::min(FRAMES - 1, (int)(grow * FRAMES)) + 1;
  int hw = (64 / 2 - 1) * k / FRAMES, hh = (H / 2 - 1) * k / FRAMES;
  cv.outline(32 - hw, H / 2 - hh, 2 * hw, 2 * hh, anim.teamColor);
  if (tn >= 0.3) {
    uint32_t color = anim.teamColor;
    if (anim.big && (int)(tn * 12) % 2 != 0) color = anim.white;
    Label l(&FONT_7X14B, anim.caption);
    l.anchor(0.5, 0.5, 32, H / 2);
    l.draw(cv, color);  // already at the brightness
  }
  cv.oy = 0;
}
