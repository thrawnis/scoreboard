// The LED board's layouts (a port of panel.py and anim.py): the start screen with its QR codes, messages,
// the start-of-match splash, the court view (pickleball, badminton), the standard and timed layouts, the
// point glow, side-out notices and the game/match animation. Each frame is drawn whole into a Canvas, in
// the order CircuitPython's display groups drew it, so overlaps come out the same.
//
// As wired, the frame buffer's first 32 rows show on the BOTTOM screen and the next 32 on the top one.
// The case covers the outermost LEDs: columns 0 and 63 and frame rows 31 and 32 (EDGE).
#pragma once

#include <string>

#include "app.h"
#include "gfx.h"
#include "qr.h"

struct NetInfo {
  std::string mode = "off";  // "ap", "station" or "off"
  std::string ssid, ap_ssid, ap_password, ip, host;
};

class Display {
 public:
  explicit Display(int pct = 100) : pct(pct) {}
  // Draw the frame for this moment. `mono` is a monotonic clock in seconds.
  void render(app::App &app, const NetInfo &net, double mono, Canvas &cv);
  // Dimmed after this long with nothing happening (no score, setting or clicker press; no running clock)
  static constexpr double IDLE_DIM_SECS = 600;
  bool dimmed = false;
  // A full-screen message (start-up): two lines in the 7x14 font, two in 6x10
  void message(Canvas &cv, const std::string &top, const std::string &bottom, const std::string &smallTop,
               const std::string &small, uint32_t topColor, uint32_t bottomColor);
  void testFill(uint32_t rgb, double until) {
    testColor = rgb;
    testUntil = until;
  }
  int pct = 100;

  // what the tests look at
  std::string startTurn;  // "wifi", "url" or "text"
  bool animPlaying() const { return anim.active; }

 private:
  uint32_t team[2] = {0xFF3000, 0x0090FF};
  double monoNow = 0;  // the frame's monotonic time
  int celebrated = 0;
  int glowTeam = -1;
  int undoneSeen = 0;  // App::undone as last seen
  int serveFlashTeam = -1;  // a side-out: the new serving team's box blinks
  double serveFlashStart = 0;
  double glowStart = 0;
  int glowStep = -1;
  std::string noticeText;
  int noticeTeam = -1;
  double noticeUntil = 0;
  int notedN = 0;  // the app's board notes already shown
  double noteUntil = 0;
  long lastVersion = -1;
  int lastPoke = 0;
  double lastActive = 0;
  int matchWinner = -1;  // once the match is over: the winning team (-1: a tie)
  int setupMode = 0;  // the clicker's setup step (App::setupStage): its name for the score, SETUP for the timer
  void frame(app::App &app, const NetInfo &net, double mono, Canvas &cv);
  long splashMatch = -1;
  double splashUntil = 0;
  uint32_t testColor = 0;
  double testUntil = 0;
  // the QR codes, made when their text changes
  std::string qrText[2];
  qr::Matrix qrRows[2];

  struct Anim {
    bool active = false, big = false;
    double t0 = 0, duration = 1.2;
    int oy = 0;
    uint32_t teamColor = 0, white = 0;
    std::string caption;
  } anim;

  double glowAmount(int t) const;
  uint32_t glowing(int t, uint32_t base) const;
  void label(Canvas &cv, const Font &f, const std::string &text, double ax, double ay, int x, int y, uint32_t color);
  void startScreen(Canvas &cv, const NetInfo &net, double mono);
  void splash(Canvas &cv, const std::string &key);
  void comet(Canvas &cv, int x, int y, int w, int h, uint32_t base, double progress);
  void court(Canvas &cv, JsonObjectConst v, double now, int second, bool blink, const std::string &key);
  void standard(Canvas &cv, JsonObjectConst v, double now, int second, bool blink, const std::string &key);
  void timed(Canvas &cv, JsonObjectConst v, bool blink);
  void drawAnim(Canvas &cv, double mono);
  std::string centerText(JsonObjectConst v, double now, int second, bool wide, uint32_t &color);
};
