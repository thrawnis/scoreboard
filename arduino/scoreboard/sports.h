// Scoring engines for every sport the scoreboard supports: a C++ port of sports.py (the CircuitPython
// version), with the same events, the same saved data and the same texts. Plain C++ and ArduinoJson only,
// so it also builds on the computer, where tests compare it with the Python version.
//
// A match is a series of "units" (games; sets in tennis and volleyball). Each unit is a list of events;
// the current state is rebuilt by replaying the events still in effect, so "undo" is just another logged
// event and the full change history is kept. Event kinds ("k"): r (rally/point, team "tm", timed games
// "n" points), pos (before the first point: serving "sv", per-team choice "rt"), adj (correction), u
// (undo), and the game clock: cs start, cp stop, cset set to "secs", cexp ran out, cper next period, cot
// overtime, cend end the game (undoable; the other clock events aren't, time passing can't be undone).
#pragma once

#include "json.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace sports {

using std::optional;
using std::string;

extern const char *const SPORTS[];  // nullptr-terminated
bool knownSport(const char *s);

// The match settings, cleaned (see cleanCfg); read from the saved JSON.
struct Cfg {
  string sport = "pickleball";
  string mode;     // "doubles" / "singles" (sports with a mode)
  string scoring;  // pickleball: "sideout" / "rally"
  int points = 11, win_by = 2, games = 1, set_games = 6;
  bool switch_ends = false, no_ad = false, final_tb = false;
  bool has_switch_ends = false;
  string variant;  // volleyball: "indoor" / "beach"
  string preset;   // timed
  int periods = 0, minutes = 0;
  bool has_periods = false, has_minutes = false;
  string count;  // timed: "down" / "up"
  std::vector<int> buttons;
  static bool parse(JsonObjectConst o, Cfg &out);
};

void cleanCfg(JsonVariantConst raw, JsonObject out);  // as clean_cfg; may fail like Python's int() (ok=false)
bool cleanCfgChecked(JsonVariantConst raw, JsonObject out, string &err);
int teamCount();
int playersPerTeam(const Cfg &c);
optional<string> playerError(JsonVariantConst name);
optional<string> teamsError(JsonVariantConst raw, const Cfg &c);
void cleanTeams(JsonVariantConst raw, const Cfg &c, JsonArray out);
size_t utf8len(const string &s);

extern const char *POINT, *SECOND, *SIDEOUT, *POINT_SIDEOUT;

class Game {
 public:
  Game(const Cfg &cfg, bool final_game, double start_t);
  virtual ~Game() {}
  virtual std::unique_ptr<Game> clone() const = 0;
  void init(int serving, int r0, int r1) { place(serving, r0, r1); }

  // class attributes
  virtual const char *unit() const { return "GAME"; }
  virtual const char *verb() const { return "won point"; }
  virtual const char *pointWord() const { return "+1"; }
  virtual bool courts() const { return false; }
  virtual optional<string> setupLabel() const { return string("serves first"); }
  virtual const char *layout() const { return "standard"; }
  virtual bool hasButtons() const { return false; }
  virtual std::vector<int> buttons() const { return {}; }
  bool show_server = true;

  // state
  Cfg cfg;
  int n = 2, players = 0;
  bool doubles = false, final_game = false;
  int sc[2] = {0, 0};
  int winner = -1;
  bool switched = false, switch_now = false;
  int scored = -1, points_scored = 1;
  string level;  // "" (None), "point", "game", "unit"
  double last_t = 0;
  int rallies = 0, server_num = 0;
  int serving = 0, first_serving = 0, right[2] = {0, 0}, server_idx = 0;

  virtual int score(int t) const { return sc[t]; }
  virtual bool over() const { return winner >= 0; }
  virtual bool expired(double) const { return false; }  // timed games: the period's clock ran out
  virtual bool isRunning() const { return false; }       // timed games: the clock is running

  string apply(JsonObject e);  // "" or an error
  struct Sim {
    string level, call;
    int winner;
  };
  Sim sim(int team) const;

  virtual string big(int t) const;
  virtual optional<string> mid(int) const { return {}; }
  virtual optional<string> status() const { return {}; }
  virtual optional<string> side() const { return {}; }
  virtual string call() const;
  virtual string serveText(JsonArrayConst teams) const;
  virtual optional<string> effect(int t) const;
  virtual string pointCaption(JsonObjectConst) const { return pointWord(); }
  virtual void positions(JsonVariant out) const { out.set(nullptr); }
  virtual void unitScore(JsonArray out) const {
    out.add(score(0));
    out.add(score(1));
  }
  virtual int nextFirst() const { return 1 - first_serving; }
  virtual void clock(double, JsonVariant out) const { out.set(nullptr); }
  virtual void adjustSpec(JsonArray out) const;

 protected:
  virtual void place(int serving, int r0, int r1);
  virtual string scoreEvent(JsonObject e);  // _score
  virtual void rally(int team) = 0;         // _rally
  virtual string other(JsonObject) { return "not available in this sport"; }
  virtual string adjust(JsonObject e, bool &bad) = 0;  // bad: Python raised (KeyError, TypeError, ...)
  void check(int t, int points, int win_by, int cap = 0);
  void switchCheck(int at);
  string playerName(JsonArrayConst teams, int t, int i) const;
};

std::unique_ptr<Game> makeGame(const Cfg &cfg, bool final_game, double start_t, int serving, int r0, int r1);
string describe(JsonObjectConst e, JsonArrayConst teams, const Cfg &cfg);

// A match in progress. `d` is the saved document (the same JSON as the Python version's Match.d).
class Match {
 public:
  JsonDocument d;
  std::unique_ptr<Game> game;
  Cfg cfg;
  bool valid = false;  // false: the saved match couldn't be loaded

  explicit Match(JsonDocument &&doc);
  static std::unique_ptr<Match> create(long match_id, long game_id, JsonVariantConst cfg, JsonVariantConst teams,
                                       int first_serving, double now);
  const string &sport() const { return cfg.sport; }
  int nTeams() const { return (int)d["teams"].size(); }
  JsonArrayConst teams() const { return d["teams"].as<JsonArrayConst>(); }
  JsonObject cur() { return d["cur"].as<JsonObject>(); }

  std::vector<JsonObject> effective();
  JsonObject lastUndoable();
  bool rebuild();
  void gamesWon(int out[2]);
  int need() const { return cfg.games / 2 + 1; }
  bool matchOver();
  int matchWinner();
  optional<string> undoLabel();
  optional<string> badge(int t);
  bool point(int &team, string &what);
  string callsub();
  string act(JsonObject e);  // the event is appended to the log (copied) when accepted
  string nextGame(long game_id, double now);
  void view(double now, JsonObject out);
};

}  // namespace sports
