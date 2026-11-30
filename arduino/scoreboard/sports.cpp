// C++ port of sports.py: see sports.h. Each part follows the Python it replaces, in the same order.
#include "sports.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "pyval.h"

namespace sports {

using pyval::fmt;

const char *const SPORTS[] = {"pickleball", "tennis",      "badminton", "pingpong",     "volleyball",
                              "racquetball", "foosball",   "airhockey", "shuffleboard", "timed",
                              nullptr};
static const char *const WITH_MODE[] = {"pickleball", "tennis",   "badminton", "pingpong",     "racquetball",
                                        "foosball",   "airhockey", "shuffleboard", nullptr};

static bool inList(const char *const *list, const char *s) {
  if (!s) return false;
  for (int i = 0; list[i]; i++)
    if (!strcmp(list[i], s)) return true;
  return false;
}
bool knownSport(const char *s) { return inList(SPORTS, s); }

const char *POINT = "+1 point", *SECOND = "2nd server", *SIDEOUT = "Side out", *POINT_SIDEOUT = "+1 & serve";

struct Preset {
  const char *name;
  int periods, minutes;
  const char *count;
  std::vector<int> buttons;
  const char *label;
  int ot;
};
static const Preset PRESETS[] = {
    {"basketball", 4, 12, "down", {1, 2, 3}, "Q", 5}, {"soccer", 2, 45, "up", {1}, "H", 15},
    {"hockey", 3, 20, "down", {1}, "P", 5},           {"football", 4, 15, "down", {6, 3, 2, 1}, "Q", 10},
    {"custom", 2, 10, "down", {1, 2, 3}, "P", 5},
};
static const Preset *preset(const string &name) {
  for (auto &p : PRESETS)
    if (name == p.name) return &p;
  return nullptr;
}

// ---------------------------------------------------------------- settings

static void defaultCfg(const string &sport, JsonObject out) {
  // DEFAULTS in sports.py, then "sport"
  if (sport == "pickleball") {
    out["mode"] = "doubles";
    out["scoring"] = "sideout";
    out["points"] = 11;
    out["win_by"] = 2;
    out["games"] = 1;
    out["switch_ends"] = false;
  } else if (sport == "tennis") {
    out["mode"] = "singles";
    out["games"] = 3;
    out["set_games"] = 6;
    out["no_ad"] = false;
    out["final_tb"] = false;
    out["switch_ends"] = false;
  } else if (sport == "badminton") {
    out["mode"] = "singles";
    out["points"] = 21;
    out["games"] = 3;
    out["switch_ends"] = false;
  } else if (sport == "pingpong") {
    out["mode"] = "singles";
    out["points"] = 11;
    out["games"] = 3;
    out["switch_ends"] = false;
  } else if (sport == "volleyball") {
    out["variant"] = "indoor";
    out["games"] = 5;
    out["switch_ends"] = false;
  } else if (sport == "racquetball") {
    out["mode"] = "singles";
    out["games"] = 3;
  } else if (sport == "foosball") {
    out["mode"] = "doubles";
    out["points"] = 5;
    out["win_by"] = 1;
    out["games"] = 3;
  } else if (sport == "airhockey") {
    out["mode"] = "singles";
    out["points"] = 7;
    out["win_by"] = 1;
    out["games"] = 1;
  } else if (sport == "shuffleboard") {
    out["mode"] = "singles";
    out["points"] = 15;
    out["games"] = 1;
  } else if (sport == "timed") {
    out["preset"] = "basketball";
    out["periods"] = 4;
    out["minutes"] = 12;
    out["count"] = "down";
    JsonArray b = out["buttons"].to<JsonArray>();
    b.add(1);
    b.add(2);
    b.add(3);
    out["games"] = 1;
  }
  out["sport"] = sport;
}

static bool numEq(JsonVariantConst v, const int *vals, int n) {  // Python's `v in (1, 3, 5, 7)`
  if (!(v.is<long long>() || v.is<double>() || v.is<bool>())) return false;
  double d = v.is<bool>() ? (v.as<bool>() ? 1 : 0) : v.as<double>();
  for (int i = 0; i < n; i++)
    if (d == vals[i]) return true;
  return false;
}

bool cleanCfgChecked(JsonVariantConst rawv, JsonObject cfg, string &err) {
  JsonObjectConst raw = rawv.is<JsonObjectConst>() ? rawv.as<JsonObjectConst>() : JsonObjectConst();
  const char *rs = raw["sport"].is<const char *>() ? raw["sport"].as<const char *>() : nullptr;
  string sport = knownSport(rs) ? rs : "pickleball";
  defaultCfg(sport, cfg);
  auto rstr = [&](const char *k) -> string { return raw[k].is<const char *>() ? raw[k].as<const char *>() : ""; };
  if (inList(WITH_MODE, sport.c_str()) && (rstr("mode") == "doubles" || rstr("mode") == "singles"))
    cfg["mode"] = rstr("mode");
  if (!cfg["scoring"].isNull() && (rstr("scoring") == "sideout" || rstr("scoring") == "rally"))
    cfg["scoring"] = rstr("scoring");
  struct R {
    const char *k;
    int lo, hi;
  } ranges[] = {{"points", 1, 99}, {"win_by", 1, 5}, {"set_games", 1, 9}};
  for (auto &r : ranges) {
    if (!cfg[r.k].isNull() && pyval::hasKey(raw, r.k)) {
      bool ok;
      long v = pyval::toInt(raw[r.k], ok);
      if (!ok) {
        err = "ValueError";
        return false;
      }
      cfg[r.k] = std::max((long)r.lo, std::min((long)r.hi, v));
    }
  }
  static const int G1357[] = {1, 3, 5, 7}, G135[] = {1, 3, 5};
  if (sport != "timed" && numEq(raw["games"], G1357, 4)) cfg["games"] = raw["games"].as<int>();
  for (const char *k : {"switch_ends", "no_ad", "final_tb"})
    if (!cfg[k].isNull() && pyval::hasKey(raw, k)) cfg[k] = pyval::truthy(raw[k]);
  if (sport == "volleyball") {
    if (rstr("variant") == "indoor" || rstr("variant") == "beach") cfg["variant"] = rstr("variant");
    if (!numEq(raw["games"], G135, 3)) cfg["games"] = (string(cfg["variant"].as<const char *>()) == "indoor") ? 5 : 3;
  }
  if (sport == "timed") {
    string pn = preset(rstr("preset")) ? rstr("preset") : "basketball";
    const Preset *p = preset(pn);
    cfg["preset"] = pn;
    cfg["periods"] = p->periods;
    cfg["minutes"] = p->minutes;
    cfg["count"] = p->count;
    JsonArray b = cfg["buttons"].to<JsonArray>();
    for (int x : p->buttons) b.add(x);
    bool ok;
    if (pyval::hasKey(raw, "periods")) {
      long v = pyval::toInt(raw["periods"], ok);
      if (!ok) {
        err = "ValueError";
        return false;
      }
      cfg["periods"] = std::max(1L, std::min(9L, v));
    }
    if (pyval::hasKey(raw, "minutes")) {
      long v = pyval::toInt(raw["minutes"], ok);
      if (!ok) {
        err = "ValueError";
        return false;
      }
      cfg["minutes"] = std::max(1L, std::min(90L, v));
    }
    if (pn == "custom") {
      if (rstr("count") == "up" || rstr("count") == "down") cfg["count"] = rstr("count");
      if (raw["buttons"].is<JsonArrayConst>()) {
        std::vector<int> clean;
        int i = 0;
        for (JsonVariantConst x : raw["buttons"].as<JsonArrayConst>()) {
          if (i++ >= 4) break;
          long v = pyval::toInt(x, ok);
          if (!ok) {
            err = "ValueError";
            return false;
          }
          if (v >= 1 && v <= 9 && std::find(clean.begin(), clean.end(), (int)v) == clean.end()) clean.push_back((int)v);
        }
        if (!clean.empty()) {
          JsonArray bb = cfg["buttons"].to<JsonArray>();
          for (int x : clean) bb.add(x);
        }
      }
    }
  }
  return true;
}

void cleanCfg(JsonVariantConst raw, JsonObject out) {
  string err;
  cleanCfgChecked(raw, out, err);
}

bool Cfg::parse(JsonObjectConst o, Cfg &c) {
  if (o.isNull()) return false;
  c.sport = o["sport"].is<const char *>() ? o["sport"].as<const char *>() : "pickleball";
  c.mode = o["mode"] | "";
  c.scoring = o["scoring"] | "";
  c.points = o["points"] | 11;
  c.win_by = o["win_by"] | 2;
  if (!o["games"].is<int>()) return false;  // Python: KeyError
  c.games = o["games"].as<int>();
  c.set_games = o["set_games"] | 6;
  c.has_switch_ends = !o["switch_ends"].isNull();
  c.switch_ends = pyval::truthy(o["switch_ends"]);
  c.no_ad = pyval::truthy(o["no_ad"]);
  c.final_tb = pyval::truthy(o["final_tb"]);
  c.variant = o["variant"] | "";
  c.preset = o["preset"] | "";
  c.has_periods = o["periods"].is<int>();
  c.periods = o["periods"] | 0;
  c.has_minutes = o["minutes"].is<int>();
  c.minutes = o["minutes"] | 0;
  c.count = o["count"] | "";
  c.buttons.clear();
  if (o["buttons"].is<JsonArrayConst>())
    for (JsonVariantConst b : o["buttons"].as<JsonArrayConst>()) c.buttons.push_back(b.as<int>());
  return true;
}

int teamCount() { return 2; }

int playersPerTeam(const Cfg &c) {
  if (c.sport == "timed") return 0;
  if (c.sport == "volleyball") return c.variant == "beach" ? 2 : 0;
  return c.mode == "doubles" ? 2 : 1;
}

size_t utf8len(const string &s) {
  size_t n = 0;
  for (unsigned char ch : s)
    if ((ch & 0xC0) != 0x80) n++;
  return n;
}

static bool printableAscii(const string &s) {
  for (unsigned char ch : s)
    if (ch < 0x20 || ch > 0x7e) return false;
  return true;
}

optional<string> playerError(JsonVariantConst v) {
  if (!v.is<const char *>()) return string("player names are required");
  string name = pyval::strip(v.as<const char *>());
  size_t len = utf8len(name);
  if (len < 1 || len > 5) return string("player names must be 1-5 characters");
  if (!printableAscii(name)) return string("player names can only use letters, numbers and basic symbols");
  return {};
}

static JsonObjectConst teamRaw(JsonVariantConst raw, int i) {
  if (raw.is<JsonArrayConst>() && i < (int)raw.size() && raw[i].is<JsonObjectConst>()) return raw[i].as<JsonObjectConst>();
  return JsonObjectConst();
}

optional<string> teamsError(JsonVariantConst raw, const Cfg &c) {
  int count = playersPerTeam(c);
  for (int i = 0; i < teamCount(); i++) {
    JsonObjectConst t = teamRaw(raw, i);
    JsonArrayConst players = t["players"].is<JsonArrayConst>() ? t["players"].as<JsonArrayConst>() : JsonArrayConst();
    for (int p = 0; p < count; p++) {
      auto err = playerError(p < (int)players.size() ? players[p] : JsonVariantConst());
      if (err) return err;
    }
    string name = pyval::truthy(t["name"]) ? pyval::str(t["name"]) : "";
    if (!printableAscii(name)) return string("team names can only use letters, numbers and basic symbols");
  }
  return {};
}

static string utf8prefix(const string &s, size_t n) {  // Python s[:n] on code points
  size_t i = 0, count = 0;
  while (i < s.size()) {
    unsigned char ch = s[i];
    if ((ch & 0xC0) != 0x80) {
      if (count == n) break;
      count++;
    }
    i++;
  }
  return s.substr(0, i);
}

void cleanTeams(JsonVariantConst raw, const Cfg &c, JsonArray out) {
  int count = playersPerTeam(c);
  for (int i = 0; i < teamCount(); i++) {
    JsonObjectConst t = teamRaw(raw, i);
    string name = utf8prefix(pyval::strip(pyval::truthy(t["name"]) ? pyval::str(t["name"]) : ""), 16);
    if (name.empty()) name = fmt("TEAM %c", "ABCDEF"[i]);
    JsonObject team = out.add<JsonObject>();
    team["name"] = name;
    JsonArray ps = team["players"].to<JsonArray>();
    JsonArrayConst players = t["players"].is<JsonArrayConst>() ? t["players"].as<JsonArrayConst>() : JsonArrayConst();
    for (int p = 0; p < count; p++) {
      if (p < (int)players.size() && pyval::truthy(players[p]))
        ps.add(utf8prefix(pyval::upper(pyval::strip(pyval::str(players[p]))), 5));
      else
        ps.add(fmt("P%d", p + 1));
    }
  }
}

static int clampInt(JsonVariantConst v, int lo, int hi, bool &bad) {  // _int
  bool ok;
  long x = pyval::toInt(v, ok);
  if (!ok) bad = true;
  return (int)std::max((long)lo, std::min((long)hi, x));
}
static int bitOf(JsonVariantConst v, bool &bad) {  // _bit
  bool ok;
  long x = pyval::toInt(v, ok);
  if (!ok) bad = true;
  return x ? 1 : 0;
}
static int pymod(int a, int m) { return ((a % m) + m) % m; }
static int leader(int a, int b) { return a == b ? -1 : (a > b ? 0 : 1); }

// e[k] where Python indexes e["s"][0]: KeyError/TypeError/IndexError if it isn't there
static JsonVariantConst idx(JsonObjectConst e, const char *k, int i, bool &bad) {
  JsonVariantConst v = e[k];
  if (!v.is<JsonArrayConst>()) {  // (Python would also index a string; nobody sends one)
    bad = true;
    return JsonVariantConst();
  }
  JsonArrayConst a = v.as<JsonArrayConst>();
  if ((int)a.size() <= i) {
    bad = true;
    return JsonVariantConst();
  }
  return a[i];
}
static JsonVariantConst req(JsonObjectConst e, const char *k, bool &bad) {
  if (!pyval::hasKey(e, k)) bad = true;  // KeyError
  return e[k];
}

// ---------------------------------------------------------------- base

Game::Game(const Cfg &c, bool fg, double start_t) : cfg(c) {
  n = teamCount();
  players = playersPerTeam(c);
  doubles = players == 2;
  final_game = fg;
  last_t = start_t;
}

void Game::place(int sv, int r0, int r1) {
  serving = sv;
  first_serving = sv;
  right[0] = r0;
  right[1] = r1;
  server_idx = doubles ? right[sv] : 0;
}

string Game::apply(JsonObject e) {
  switch_now = false;
  scored = -1;
  level = "";
  string k = e["k"] | "";
  if (k == "r") {
    if (over()) return pyval::lower(unit()) + " is over";
    string err = scoreEvent(e);
    if (!err.empty()) return err;
    rallies++;
    last_t = e["t"].as<double>();
    if (scored >= 0 && level.empty()) level = over() ? "unit" : "point";
    return "";
  }
  if (k == "pos") {
    if (rallies || score(0) || score(1)) return "the serve can only be set before the first point";
    bool bad = false;
    int r0 = bitOf(e["rt"][0], bad), r1 = bitOf(e["rt"][1], bad);
    place(pyval::truthy(e["sv"]) ? 1 : 0, r0, r1);
    last_t = e["t"].as<double>();
    return "";
  }
  if (k == "adj") {
    bool bad = false;
    string err = adjust(e, bad);
    if (bad) return "bad correction";  // Python raised half-way; Match.act rebuilds the state
    if (err.empty()) last_t = e["t"].as<double>();
    return err;
  }
  return other(e);
}

string Game::scoreEvent(JsonObject e) {
  rally(e["tm"].as<int>());
  return "";
}

void Game::check(int t, int points, int win_by, int cap) {
  int s = score(t), o = score(1 - t);
  if ((s >= points && s - o >= win_by) || (cap && s >= cap)) winner = t;
}

void Game::switchCheck(int at) {
  if (final_game && cfg.switch_ends && !switched && std::max(score(0), score(1)) >= at) {
    switched = true;
    switch_now = true;
  }
}

Game::Sim Game::sim(int team) const {
  std::unique_ptr<Game> g = clone();
  g->scored = -1;
  g->level = "";
  g->rally(team);
  Sim out;
  out.level = !g->level.empty() ? g->level : (g->winner >= 0 ? "unit" : "point");
  out.call = g->call();
  out.winner = g->winner;
  return out;
}

string Game::big(int t) const { return fmt("%d", score(t)); }

string Game::call() const { return fmt("%d-%d", score(serving), score(1 - serving)); }

string Game::playerName(JsonArrayConst teams, int t, int i) const {
  JsonArrayConst ps = teams[t]["players"].as<JsonArrayConst>();
  return pyval::str(ps[i]);
}

string Game::serveText(JsonArrayConst teams) const { return playerName(teams, serving, server_idx) + " serving"; }

optional<string> Game::effect(int) const {
  if (over()) return {};
  return string(POINT);
}

static void specPair(JsonArray out, const char *k, const char *label, int a, int b) {
  JsonObject o = out.add<JsonObject>();
  o["k"] = k;
  o["type"] = "pair";
  o["label"] = label;
  JsonArray v = o["val"].to<JsonArray>();
  v.add(a);
  v.add(b);
}
static void specOne(JsonArray out, const char *k, const char *type, const char *label, int val) {
  JsonObject o = out.add<JsonObject>();
  o["k"] = k;
  o["type"] = type;
  o["label"] = label;
  o["val"] = val;
}

void Game::adjustSpec(JsonArray out) const {
  specPair(out, "s", "Score", score(0), score(1));
  specOne(out, "sv", "team", "Serving", serving);
  if (doubles && show_server) specOne(out, "si", "server", "Server", server_idx);
}

// ---------------------------------------------------------------- pickleball / badminton / racquetball

class PickleballGame : public Game {
 public:
  bool rallyScoring = false;
  PickleballGame(const Cfg &c, bool fg, double t) : Game(c, fg, t) { rallyScoring = cfg.scoring == "rally"; }
  std::unique_ptr<Game> clone() const override { return std::make_unique<PickleballGame>(*this); }
  const char *verb() const override { return "won rally"; }
  bool courts() const override { return true; }
  optional<string> setupLabel() const override { return string("right court"); }

 protected:
  void place(int sv, int r0, int r1) override {
    Game::place(sv, r0, r1);
    server_num = (doubles && !rallyScoring) ? 2 : 0;
  }
  void rally(int team) override {
    int s = serving;
    if (team == s) {
      sc[s]++;
      scored = s;
      if (doubles) right[s] = 1 - right[s];
    } else if (rallyScoring) {
      sc[team]++;
      scored = team;
      sideOut(team);
    } else if (server_num == 1) {
      server_num = 2;
      server_idx = 1 - server_idx;
    } else {
      sideOut(team);
    }
    switchCheck((cfg.points + 1) / 2);
    win();
  }
  virtual void win() {
    for (int t = 0; t < 2; t++) check(t, cfg.points, cfg.win_by);
  }
  void sideOut(int team) {
    serving = team;
    if (!doubles) return;
    if (rallyScoring) {
      bool even = sc[team] % 2 == 0;
      server_idx = even ? right[team] : 1 - right[team];
    } else {
      server_num = 1;
      server_idx = right[team];
    }
  }

 public:
  optional<string> side() const override {
    if (doubles) return string(right[serving] == server_idx ? "R" : "L");
    return string(sc[serving] % 2 == 0 ? "R" : "L");
  }
  string call() const override {
    string text = Game::call();
    if (server_num) text += fmt("-%d", server_num);
    return text;
  }
  string serveText(JsonArrayConst teams) const override {
    string text = playerName(teams, serving, server_idx) + " serving from the " + (*side() == "R" ? "right" : "left");
    if (server_num) text += fmt(" \xc2\xb7 Server %d", server_num);
    return text;
  }
  optional<string> effect(int team) const override {
    if (over()) return {};
    if (team == serving) return string(POINT);
    if (rallyScoring) return string(POINT_SIDEOUT);
    if (server_num == 1) return string(SECOND);
    return string(SIDEOUT);
  }
  void positions(JsonVariant out) const override {
    JsonArray a = out.to<JsonArray>();
    for (int t = 0; t < 2; t++) {
      JsonObject o = a.add<JsonObject>();
      if (doubles) {
        o["R"] = right[t];
        o["L"] = 1 - right[t];
      } else {
        o[*side()] = 0;
      }
    }
  }

 protected:
  string adjust(JsonObject e, bool &bad) override {
    int s0 = clampInt(idx(e, "s", 0, bad), 0, 99, bad);
    if (bad) return "";
    int s1 = clampInt(idx(e, "s", 1, bad), 0, 99, bad);
    if (bad) return "";
    sc[0] = s0;
    sc[1] = s1;
    serving = bitOf(req(e, "sv", bad), bad);
    if (bad) return "";
    int r0 = bitOf(idx(e, "rt", 0, bad), bad);
    if (bad) return "";
    int r1 = bitOf(idx(e, "rt", 1, bad), bad);
    if (bad) return "";
    right[0] = r0;
    right[1] = r1;
    if (doubles) {
      server_idx = pyval::hasKey(e, "si") ? bitOf(e["si"], bad) : 0;
      if (bad) return "";
      if (rallyScoring) {
        server_num = 0;
      } else {
        bool ok = true;
        long sn = pyval::hasKey(e, "sn") ? pyval::toInt(e["sn"], ok) : 1;
        if (!ok) {
          bad = true;
          return "";
        }
        server_num = sn == 2 ? 2 : 1;
      }
    } else {
      server_idx = 0;
      server_num = 0;
    }
    if (std::max(sc[0], sc[1]) >= (cfg.points + 1) / 2) switched = true;
    winner = -1;
    win();
    return "";
  }

 public:
  void adjustSpec(JsonArray out) const override {
    Game::adjustSpec(out);
    if (doubles) {
      if (!rallyScoring) {
        JsonObject o = out.add<JsonObject>();
        o["k"] = "sn";
        o["type"] = "choice";
        o["label"] = "Server number";
        JsonArray opts = o["options"].to<JsonArray>();
        opts.add(1);
        opts.add(2);
        o["val"] = server_num;
      }
      if (courts()) {
        specPair(out, "rt", "Right court", right[0], right[1]);
        out[out.size() - 1]["type"] = "players";
      }
    }
  }
};

static Cfg withCfg(Cfg c, void (*f)(Cfg &)) {
  f(c);
  return c;
}

class BadmintonGame : public PickleballGame {
 public:
  BadmintonGame(const Cfg &c, bool fg, double t)
      : PickleballGame(withCfg(c,
                               [](Cfg &x) {
                                 x.scoring = "rally";
                                 x.win_by = 2;
                               }),
                       fg, t) {}
  std::unique_ptr<Game> clone() const override { return std::make_unique<BadmintonGame>(*this); }
  int nextFirst() const override { return winner >= 0 ? winner : first_serving; }

 protected:
  void win() override {
    int points = cfg.points;
    int cap = points == 21 ? 30 : points == 15 ? 21 : points == 11 ? 15 : points + 9;
    for (int t = 0; t < 2; t++) check(t, points, 2, cap);
  }
};

class RacquetballGame : public PickleballGame {
 public:
  RacquetballGame(const Cfg &c, bool fg, double t) : PickleballGame(adjustCfg(c, fg), fg, t) {}
  static Cfg adjustCfg(Cfg c, bool fg) {
    c.scoring = "sideout";
    c.win_by = 1;
    c.switch_ends = false;
    c.points = (fg && c.games > 1) ? 11 : 15;
    return c;
  }
  std::unique_ptr<Game> clone() const override { return std::make_unique<RacquetballGame>(*this); }
  bool courts() const override { return false; }
  optional<string> setupLabel() const override { return string("serves first"); }
  optional<string> side() const override { return {}; }
  void positions(JsonVariant out) const override { out.set(nullptr); }
  string serveText(JsonArrayConst teams) const override {
    string text = playerName(teams, serving, server_idx) + " serving";
    if (server_num) text += fmt(" \xc2\xb7 Server %d", server_num);
    return text;
  }
};

// ---------------------------------------------------------------- table tennis

class PingPongGame : public Game {
 public:
  PingPongGame(const Cfg &c, bool fg, double t) : Game(c, fg, t) {}
  std::unique_ptr<Game> clone() const override { return std::make_unique<PingPongGame>(*this); }

  void turn(int &turnNo, int &left) const {
    int points = cfg.points;
    int per = points <= 11 ? 2 : 5;
    int deuce = points - 1;
    int total = sc[0] + sc[1];
    if (std::min(sc[0], sc[1]) >= deuce) {
      turnNo = (2 * deuce) / per + (total - 2 * deuce);
      left = 1;
      return;
    }
    turnNo = total / per;
    left = per - total % per;
  }
  string serveText(JsonArrayConst teams) const override {
    int t, left;
    turn(t, left);
    return Game::serveText(teams) + fmt(" \xc2\xb7 %d serve%s left", left, left == 1 ? "" : "s");
  }

 protected:
  void place(int sv, int r0, int r1) override {
    Game::place(sv, r0, r1);
    updateServer();
  }
  void updateServer() {
    int t, left;
    turn(t, left);
    int team = t % 2 == 0 ? first_serving : 1 - first_serving;
    serving = team;
    server_idx = doubles ? (right[team] + t / 2) % 2 : 0;
  }
  void rally(int team) override {
    sc[team]++;
    scored = team;
    switchCheck(cfg.points / 2);
    check(team, cfg.points, 2);
    updateServer();
  }
  string adjust(JsonObject e, bool &bad) override {
    int s0 = clampInt(idx(e, "s", 0, bad), 0, 99, bad);
    if (bad) return "";
    int s1 = clampInt(idx(e, "s", 1, bad), 0, 99, bad);
    if (bad) return "";
    sc[0] = s0;
    sc[1] = s1;
    int sv = bitOf(req(e, "sv", bad), bad);
    if (bad) return "";
    int t, left;
    turn(t, left);
    first_serving = t % 2 == 0 ? sv : 1 - sv;
    if (doubles) {
      int si = pyval::hasKey(e, "si") ? bitOf(e["si"], bad) : 0;
      if (bad) return "";
      right[sv] = pymod(si - t / 2, 2);
    }
    if (std::max(sc[0], sc[1]) >= cfg.points / 2) switched = true;
    winner = -1;
    for (int k = 0; k < 2; k++) check(k, cfg.points, 2);
    updateServer();
    return "";
  }
};

// ---------------------------------------------------------------- volleyball

class VolleyballGame : public Game {
 public:
  bool beach;
  int team_idx[2] = {0, 0};
  VolleyballGame(const Cfg &c, bool fg, double t) : Game(c, fg, t) {
    beach = cfg.variant == "beach";
    show_server = beach;
  }
  std::unique_ptr<Game> clone() const override { return std::make_unique<VolleyballGame>(*this); }
  const char *unit() const override { return "SET"; }
  const char *verb() const override { return "won rally"; }
  optional<string> setupLabel() const override {
    if (beach) return string("serves first");
    return {};
  }
  string serveText(JsonArrayConst teams) const override {
    if (beach) return Game::serveText(teams);
    return pyval::str(teams[serving]["name"]) + " serving";
  }
  optional<string> effect(int t) const override {
    if (over()) return {};
    return string(t == serving ? POINT : POINT_SIDEOUT);
  }

 protected:
  void place(int sv, int r0, int r1) override {
    Game::place(sv, r0, r1);
    team_idx[0] = r0;
    team_idx[1] = r1;
    team_idx[1 - sv] = 1 - right[1 - sv];
    server_idx = beach ? team_idx[sv] : 0;
  }
  bool deciding() const { return final_game && cfg.games > 1; }
  int target() const { return deciding() ? 15 : (beach ? 21 : 25); }
  void rally(int team) override {
    sc[team]++;
    scored = team;
    if (team != serving) {
      serving = team;
      if (beach) team_idx[team] = 1 - team_idx[team];
      server_idx = beach ? team_idx[team] : 0;
    }
    if (cfg.switch_ends) {
      if (beach) {
        int every = deciding() ? 5 : 7;
        if ((sc[0] + sc[1]) % every == 0) switch_now = true;
      } else if (deciding()) {
        switchCheck(8);
      }
    }
    check(team, target(), 2);
  }
  string adjust(JsonObject e, bool &bad) override {
    int s0 = clampInt(idx(e, "s", 0, bad), 0, 99, bad);
    if (bad) return "";
    int s1 = clampInt(idx(e, "s", 1, bad), 0, 99, bad);
    if (bad) return "";
    sc[0] = s0;
    sc[1] = s1;
    serving = bitOf(req(e, "sv", bad), bad);
    if (bad) return "";
    if (beach) {
      server_idx = pyval::hasKey(e, "si") ? bitOf(e["si"], bad) : 0;
      if (bad) return "";
      team_idx[serving] = server_idx;
    }
    winner = -1;
    for (int t = 0; t < 2; t++) check(t, target(), 2);
    return "";
  }
};

// ---------------------------------------------------------------- foosball / air hockey

class FoosballGame : public Game {
 public:
  FoosballGame(const Cfg &c, bool fg, double t) : Game(c, fg, t) { show_server = false; }
  std::unique_ptr<Game> clone() const override { return std::make_unique<FoosballGame>(*this); }
  const char *verb() const override { return "scored"; }
  const char *pointWord() const override { return "GOAL!"; }
  optional<string> setupLabel() const override { return {}; }
  string call() const override { return fmt("%d-%d", sc[0], sc[1]); }
  string serveText(JsonArrayConst teams) const override { return pyval::str(teams[serving]["name"]) + " to serve"; }
  optional<string> effect(int) const override {
    if (over()) return {};
    return string("+1 goal");
  }
  int nextFirst() const override { return winner >= 0 ? 1 - winner : first_serving; }

 protected:
  void rally(int team) override {
    sc[team]++;
    scored = team;
    serving = 1 - team;
    check(team, cfg.points, cfg.win_by);
  }
  string adjust(JsonObject e, bool &bad) override {
    int s0 = clampInt(idx(e, "s", 0, bad), 0, 99, bad);
    if (bad) return "";
    int s1 = clampInt(idx(e, "s", 1, bad), 0, 99, bad);
    if (bad) return "";
    sc[0] = s0;
    sc[1] = s1;
    serving = bitOf(req(e, "sv", bad), bad);
    if (bad) return "";
    winner = -1;
    for (int t = 0; t < 2; t++) check(t, cfg.points, cfg.win_by);
    return "";
  }
};

class AirHockeyGame : public FoosballGame {
 public:
  using FoosballGame::FoosballGame;
  std::unique_ptr<Game> clone() const override { return std::make_unique<AirHockeyGame>(*this); }
  string serveText(JsonArrayConst teams) const override { return pyval::str(teams[serving]["name"]) + "'s puck"; }
};

// ---------------------------------------------------------------- shuffleboard

class ShuffleboardGame : public Game {
 public:
  ShuffleboardGame(const Cfg &c, bool fg, double t) : Game(c, fg, t) { show_server = false; }
  std::unique_ptr<Game> clone() const override { return std::make_unique<ShuffleboardGame>(*this); }
  const char *verb() const override { return "scored"; }
  optional<string> setupLabel() const override { return {}; }
  bool hasButtons() const override { return true; }
  std::vector<int> buttons() const override { return {1, 2, 3, 4}; }
  string call() const override { return fmt("%d-%d", sc[0], sc[1]); }
  string serveText(JsonArrayConst teams) const override { return "Hammer: " + pyval::str(teams[serving]["name"]); }
  optional<string> effect(int) const override { return {}; }
  string pointCaption(JsonObjectConst) const override { return fmt("+%d", points_scored); }
  int nextFirst() const override { return winner >= 0 ? 1 - winner : first_serving; }
  void adjustSpec(JsonArray out) const override {
    specPair(out, "s", "Score", sc[0], sc[1]);
    specOne(out, "sv", "team", "Hammer (shoots last)", serving);
  }

 protected:
  string scoreEvent(JsonObject e) override {
    bool ok = true;
    long nn = pyval::hasKey(e, "n") ? pyval::toInt(e["n"], ok) : 1;
    if (!ok || nn < 1 || nn > 4) return "points must be 1-4";
    int t = e["tm"].as<int>();
    sc[t] += (int)nn;
    scored = t;
    points_scored = (int)nn;
    serving = 1 - t;
    if (sc[t] >= cfg.points) winner = t;
    return "";
  }
  void rally(int) override {}  // never used: points come with a value
  string adjust(JsonObject e, bool &bad) override {
    int s0 = clampInt(idx(e, "s", 0, bad), 0, 99, bad);
    if (bad) return "";
    int s1 = clampInt(idx(e, "s", 1, bad), 0, 99, bad);
    if (bad) return "";
    sc[0] = s0;
    sc[1] = s1;
    serving = bitOf(req(e, "sv", bad), bad);
    if (bad) return "";
    winner = -1;
    for (int t = 0; t < 2; t++)
      if (sc[t] >= cfg.points) winner = t;
    return "";
  }
};

// ---------------------------------------------------------------- tennis

static const char *TENNIS_POINTS[] = {"0", "15", "30", "40"};
static const char *TENNIS_CALL[] = {"Love", "15", "30", "40"};

class TennisSet : public Game {
 public:
  int games_[2] = {0, 0}, points[2] = {0, 0};
  bool match_tb = false, tb = false;
  int tb_first = 0, tb_idx0[2] = {0, 0}, team_idx[2] = {0, 0};
  TennisSet(const Cfg &c, bool fg, double t) : Game(c, fg, t) {}
  std::unique_ptr<Game> clone() const override { return std::make_unique<TennisSet>(*this); }
  const char *unit() const override { return "SET"; }
  int score(int t) const override { return match_tb ? points[t] : games_[t]; }

  string big(int t) const override {
    if (tb) return fmt("%d", points[t]);
    int p = points[t], q = points[1 - t];
    if (p >= 3 && q >= 3) return p > q ? "AD" : "40";
    return TENNIS_POINTS[std::min(p, 3)];
  }
  optional<string> mid(int t) const override {
    if (match_tb) return {};
    return fmt("%d", games_[t]);
  }
  optional<string> status() const override {
    if (tb) return string("TIEBREAK");
    return {};
  }
  optional<string> side() const override { return string((points[0] + points[1]) % 2 == 0 ? "R" : "L"); }
  string call() const override {
    int s = serving, o = 1 - serving;
    int p = points[s], q = points[o];
    if (tb) return fmt("%d-%d", p, q);
    if (p >= 3 && q >= 3) return p == q ? "Deuce" : (p > q ? "Ad in" : "Ad out");
    if (p == q) return string(TENNIS_CALL[std::min(p, 3)]) + "-All";
    return string(TENNIS_CALL[std::min(p, 3)]) + "-" + TENNIS_CALL[std::min(q, 3)];
  }
  string serveText(JsonArrayConst teams) const override {
    string court = *side() == "R" ? "deuce" : "ad";
    return Game::serveText(teams) + " \xc2\xb7 " + court + " court" + (tb ? " \xc2\xb7 tiebreak" : "");
  }
  optional<string> effect(int t) const override {
    if (over()) return {};
    Sim s = sim(t);
    if (s.level == "unit") return string("Set");
    if (s.level == "game") return string("Game");
    return "\xe2\x86\x92 " + s.call;
  }
  string pointCaption(JsonObjectConst) const override { return call(); }
  void unitScore(JsonArray out) const override {
    out.add(match_tb ? points[0] : games_[0]);
    out.add(match_tb ? points[1] : games_[1]);
  }
  int nextFirst() const override {
    if (tb && !match_tb) return 1 - tb_first;
    return serving;
  }
  void adjustSpec(JsonArray out) const override {
    specPair(out, "g", "Games", games_[0], games_[1]);
    specPair(out, "p", "Points (0, 15, 30, 40, Ad = 0-4; tiebreak: actual points)", points[0], points[1]);
    specOne(out, "sv", "team", "Serving", serving);
    if (doubles) specOne(out, "si", "server", "Server", server_idx);
  }

 protected:
  void place(int sv, int r0, int r1) override {
    games_[0] = games_[1] = 0;
    points[0] = points[1] = 0;
    match_tb = cfg.final_tb && final_game && cfg.games > 1;
    tb = match_tb;
    tb_first = sv;
    tb_idx0[0] = r0;
    tb_idx0[1] = r1;
    Game::place(sv, r0, r1);
    team_idx[0] = r0;
    team_idx[1] = r1;
  }
  void rally(int team) override {
    int other = 1 - team;
    points[team]++;
    scored = team;
    int *p = points;
    if (tb) {
      int target = match_tb ? 10 : 7;
      if (p[team] >= target && p[team] - p[other] >= 2) {
        winSet(team);
        return;
      }
      if (cfg.switch_ends && (p[0] + p[1]) % 6 == 0) switch_now = true;
      tbServer();
      return;
    }
    bool won;
    if (cfg.no_ad) {
      won = p[team] >= 4;
    } else {
      won = p[team] >= 4 && p[team] - p[other] >= 2;
      if (!won && p[0] >= 4 && p[1] >= 4) p[0] = p[1] = 3;
    }
    if (won) winGame(team);
  }
  void winGame(int team) {
    int other = 1 - team;
    games_[team]++;
    points[0] = points[1] = 0;
    level = "game";
    team_idx[serving] = 1 - team_idx[serving];
    serving = 1 - serving;
    server_idx = doubles ? team_idx[serving] : 0;
    int sg = cfg.set_games;
    oddGameSwitch();
    if (games_[team] >= sg && games_[team] - games_[other] >= 2) {
      winner = team;
      level = "unit";
      return;
    }
    if (games_[0] == sg && games_[1] == sg) {
      tb = true;
      tb_first = serving;
      tb_idx0[0] = team_idx[0];
      tb_idx0[1] = team_idx[1];
    }
  }
  void winSet(int team) {
    if (!match_tb) {
      games_[team]++;
      oddGameSwitch();
    }
    winner = team;
    level = "unit";
  }
  void oddGameSwitch() {
    if (cfg.switch_ends && (games_[0] + games_[1]) % 2 == 1) switch_now = true;
  }
  void tbServer() {
    int turn = (points[0] + points[1] + 1) / 2;
    int team = turn % 2 == 0 ? tb_first : 1 - tb_first;
    serving = team;
    server_idx = doubles ? (tb_idx0[team] + turn / 2) % 2 : 0;
  }
  string adjust(JsonObject e, bool &bad) override {
    int g0 = clampInt(idx(e, "g", 0, bad), 0, 13, bad);
    if (bad) return "";
    int g1 = clampInt(idx(e, "g", 1, bad), 0, 13, bad);
    if (bad) return "";
    games_[0] = g0;
    games_[1] = g1;
    int sg = cfg.set_games;
    tb = match_tb || (games_[0] == sg && games_[1] == sg);
    int cap = tb ? 99 : 4;
    int p0 = clampInt(idx(e, "p", 0, bad), 0, cap, bad);
    if (bad) return "";
    int p1 = clampInt(idx(e, "p", 1, bad), 0, cap, bad);
    if (bad) return "";
    points[0] = p0;
    points[1] = p1;
    serving = bitOf(req(e, "sv", bad), bad);
    if (bad) return "";
    if (doubles) {
      server_idx = pyval::hasKey(e, "si") ? bitOf(e["si"], bad) : 0;
      if (bad) return "";
      team_idx[serving] = server_idx;
    }
    if (tb) {
      int turn = (points[0] + points[1] + 1) / 2;
      tb_first = turn % 2 == 0 ? serving : 1 - serving;
      tb_idx0[serving] = pymod(server_idx - turn / 2, 2);
    }
    winner = -1;
    return "";
  }
};

// ---------------------------------------------------------------- timed games

class TimedGame : public Game {
 public:
  const Preset *pre;
  std::vector<int> btns;
  int periodsN, period_secs;
  string countMode;
  int period = 1;
  double used = 0.0, ref_t = 0;
  bool running = false, ended = false, tied = false;

  TimedGame(const Cfg &c, bool fg, double t) : Game(c, fg, t) {
    pre = preset(c.preset) ? preset(c.preset) : preset("custom");
    btns = !c.buttons.empty() ? c.buttons : pre->buttons;
    periodsN = c.has_periods ? c.periods : pre->periods;
    period_secs = (c.has_minutes ? c.minutes : pre->minutes) * 60;
    countMode = !c.count.empty() ? c.count : pre->count;
    ref_t = t;
    show_server = false;
  }
  std::unique_ptr<Game> clone() const override { return std::make_unique<TimedGame>(*this); }
  const char *verb() const override { return "scored"; }
  const char *layout() const override { return "timed"; }
  optional<string> setupLabel() const override { return {}; }
  bool hasButtons() const override { return true; }
  std::vector<int> buttons() const override { return btns; }
  bool over() const override { return ended; }
  bool expired(double now) const override { return running && remaining(now) <= 0; }
  bool isRunning() const override { return running; }

  int regularPeriods() const { return cfg.has_periods ? cfg.periods : pre->periods; }
  double length() const {
    if (period > regularPeriods()) return pre->ot * 60;
    return period_secs;
  }
  double played(double now) const {
    double u = used;
    if (running && now > ref_t) u += now - ref_t;
    return std::min(u, length());
  }
  double remaining(double now) const { return length() - played(now); }
  string periodText() const {
    int regular = regularPeriods();
    if (period > regular) {
      int extra = period - regular;
      return extra == 1 ? "OT" : fmt("OT%d", extra);
    }
    return fmt("%s%d", pre->label, period);
  }
  string clockText(double now) const {
    double secs = countMode == "down" ? remaining(now) : played(now);
    if (countMode == "down" && secs < 60) {
      int tenths = (int)(secs * 10);
      return fmt("%d.%d", tenths / 10, tenths % 10);
    }
    int s = countMode == "down" ? (int)(secs + 0.999) : (int)secs;
    return fmt("%d:%02d", s / 60, s % 60);
  }
  void clock(double now, JsonVariant out) const override {
    JsonObject o = out.to<JsonObject>();
    o["text"] = clockText(now);
    o["running"] = running;
    o["used"] = used;
    o["ref_t"] = ref_t;
    o["length"] = length();
    o["count"] = countMode;
    o["period"] = period;
    o["periods"] = periodsN;
    o["period_text"] = periodText();
    o["last_period"] = period >= periodsN;
    o["tied"] = tied;
    o["low"] = countMode == "down" && remaining(now) < 60;
  }
  optional<string> status() const override {
    if (ended) return string("FINAL");
    if (tied) return string("TIED");
    return {};
  }
  string call() const override { return fmt("%d-%d", sc[0], sc[1]); }
  string serveText(JsonArrayConst) const override {
    return periodText() + " \xc2\xb7 clock " + (running ? "running" : "stopped");
  }
  optional<string> effect(int) const override { return {}; }
  string pointCaption(JsonObjectConst) const override {
    const string &name = cfg.preset;
    int nn = points_scored;
    if (name == "soccer" || name == "hockey") return "GOAL!";
    if (name == "football") {
      if (nn == 6) return "TD!";
      if (nn == 3) return "FG!";
    }
    return fmt("+%d", nn);
  }
  void adjustSpec(JsonArray out) const override { specPair(out, "s", "Score", sc[0], sc[1]); }

 protected:
  void rally(int) override {}
  string scoreEvent(JsonObject e) override {
    bool ok = true;
    long nn = pyval::hasKey(e, "n") ? pyval::toInt(e["n"], ok) : 1;
    if (!ok || std::find(btns.begin(), btns.end(), (int)nn) == btns.end()) {
      string list;
      for (size_t i = 0; i < btns.size(); i++) list += (i ? ", " : "") + fmt("%d", btns[i]);
      return "points must be one of " + list;
    }
    int t = e["tm"].as<int>();
    sc[t] += (int)nn;
    scored = t;
    points_scored = (int)nn;
    tied = false;
    return "";
  }
  void end() {
    ended = true;
    running = false;
    winner = leader(sc[0], sc[1]);
  }
  string other(JsonObject e) override {
    string k = e["k"] | "";
    double t = e["t"].as<double>();
    if (k == "cend") {
      if (ended) return "game is over";
      if (running) used = played(t);
      end();
      return "";
    }
    if (ended) return "game is over";
    if (k == "cs") {
      if (running) return "";
      if (played(t) >= length()) return "this period is over; start the next one";
      running = true;
      ref_t = t;
    } else if (k == "cp") {
      if (running) {
        used = played(t);
        running = false;
      }
    } else if (k == "cset") {
      bool ok;
      double secs = pyval::toFloat(e["secs"], ok);
      secs = std::max(0.0, std::min(length(), secs));
      used = countMode == "down" ? length() - secs : secs;
      running = false;
    } else if (k == "cexp") {
      used = length();
      running = false;
      if (period >= periodsN) {
        if (leader(sc[0], sc[1]) < 0)
          tied = true;
        else
          end();
      }
    } else if (k == "cper") {
      if (period >= periodsN) return "that was the last period";
      period++;
      used = 0.0;
      running = false;
    } else if (k == "cot") {
      periodsN++;
      period = periodsN;
      used = 0.0;
      running = false;
      tied = false;
    } else {
      return "unknown event";
    }
    return "";
  }
  string adjust(JsonObject e, bool &bad) override {
    int s0 = clampInt(idx(e, "s", 0, bad), 0, 999, bad);
    if (bad) return "";
    int s1 = clampInt(idx(e, "s", 1, bad), 0, 999, bad);
    if (bad) return "";
    sc[0] = s0;
    sc[1] = s1;
    tied = false;
    return "";
  }

};

std::unique_ptr<Game> makeGame(const Cfg &cfg, bool fg, double start_t, int sv, int r0, int r1) {
  std::unique_ptr<Game> g;
  const string &s = cfg.sport;
  if (s == "tennis")
    g = std::make_unique<TennisSet>(cfg, fg, start_t);
  else if (s == "badminton")
    g = std::make_unique<BadmintonGame>(cfg, fg, start_t);
  else if (s == "pingpong")
    g = std::make_unique<PingPongGame>(cfg, fg, start_t);
  else if (s == "volleyball")
    g = std::make_unique<VolleyballGame>(cfg, fg, start_t);
  else if (s == "racquetball")
    g = std::make_unique<RacquetballGame>(cfg, fg, start_t);
  else if (s == "foosball")
    g = std::make_unique<FoosballGame>(cfg, fg, start_t);
  else if (s == "airhockey")
    g = std::make_unique<AirHockeyGame>(cfg, fg, start_t);
  else if (s == "shuffleboard")
    g = std::make_unique<ShuffleboardGame>(cfg, fg, start_t);
  else if (s == "timed")
    g = std::make_unique<TimedGame>(cfg, fg, start_t);
  else
    g = std::make_unique<PickleballGame>(cfg, fg, start_t);
  g->init(sv, r0, r1);
  return g;
}

static const char *classVerb(const string &sport) {
  if (sport == "pickleball" || sport == "badminton" || sport == "racquetball" || sport == "volleyball")
    return "won rally";
  if (sport == "foosball" || sport == "airhockey" || sport == "shuffleboard" || sport == "timed") return "scored";
  if (knownSport(sport.c_str())) return "won point";
  return "won rally";  // unknown: PickleballGame
}

string describe(JsonObjectConst e, JsonArrayConst teams, const Cfg &cfg) {
  string k = e["k"] | "";
  if (k == "r") {
    string name = pyval::str(teams[e["tm"].as<int>()]["name"]);
    if (cfg.sport == "shuffleboard" || cfg.sport == "timed") {
      bool ok = true;
      long nn = pyval::hasKey(e, "n") ? pyval::toInt(e["n"], ok) : 1;
      return fmt("%s %s%ld", name.c_str(), nn > 0 ? "+" : "", nn);
    }
    string x = !pyval::hasKey(e, "x") ? "" : (e["x"].isNull() ? "None" : pyval::str(e["x"]));
    return name + " " + classVerb(cfg.sport) + ": " + x;
  }
  if (k == "pos") return "Starting server/positions set";
  if (k == "adj") return "Score corrected";
  if (k == "u") return "Undo: " + (!pyval::hasKey(e, "ud") ? string("") : pyval::str(e["ud"]));
  if (k == "fin" || k == "cend") return "Game ended";
  if (k == "cs") return "Clock started";
  if (k == "cp") return "Clock stopped";
  if (k == "cset") {
    bool ok = true;
    int secs = pyval::hasKey(e, "secs") ? (int)pyval::toFloat(e["secs"], ok) : 0;
    return fmt("Clock set to %d:%02d", secs / 60, secs % 60);
  }
  if (k == "cexp") return "Period ended";
  if (k == "cper") return "Next period";
  if (k == "cot") return "Overtime";
  return k;
}

// ---------------------------------------------------------------- match

static bool isClock(const string &k) {
  return k == "cs" || k == "cp" || k == "cset" || k == "cexp" || k == "cper" || k == "cot";
}

Match::Match(JsonDocument &&doc) : d(std::move(doc)) {
  JsonObject c = d["cfg"].as<JsonObject>();
  if (c.isNull()) return;
  if (c["sport"].isNull()) c["sport"] = "pickleball";
  if (!Cfg::parse(c, cfg)) return;
  valid = rebuild();
}

std::unique_ptr<Match> Match::create(long match_id, long game_id, JsonVariantConst rawCfg, JsonVariantConst rawTeams,
                                     int first, double now) {
  JsonDocument doc;
  doc["id"] = match_id;
  JsonObject c = doc["cfg"].to<JsonObject>();
  cleanCfg(rawCfg, c);
  Cfg parsed;
  Cfg::parse(c, parsed);
  cleanTeams(rawTeams, parsed, doc["teams"].to<JsonArray>());
  doc["start"] = now;
  doc["games"].to<JsonArray>();
  JsonObject cur = doc["cur"].to<JsonObject>();
  cur["id"] = game_id;
  cur["n"] = 1;
  cur["start"] = now;
  cur["sv"] = first ? 1 : 0;
  cur["events"].to<JsonArray>();
  return std::make_unique<Match>(std::move(doc));
}

std::vector<JsonObject> Match::effective() {
  std::vector<JsonObject> eff;
  JsonArray events = d["cur"]["events"].as<JsonArray>();
  for (JsonObject e : events) {
    if (string(e["k"] | "") == "u") {
      for (int i = (int)eff.size() - 1; i >= 0; i--) {
        if (!isClock(eff[i]["k"] | "")) {
          eff.erase(eff.begin() + i);
          break;
        }
      }
    } else {
      eff.push_back(e);
    }
  }
  return eff;
}

JsonObject Match::lastUndoable() {
  auto eff = effective();
  for (int i = (int)eff.size() - 1; i >= 0; i--)
    if (!isClock(eff[i]["k"] | "")) return eff[i];
  return JsonObject();
}

bool Match::rebuild() {
  JsonObject c = cur();
  if (c.isNull() || !c["n"].is<int>() || !c["events"].is<JsonArray>()) return false;
  bool fg = c["n"].as<int>() == cfg.games;
  int r0 = 0, r1 = 0;
  if (c["rt"].is<JsonArray>()) {
    r0 = c["rt"][0] | 0;
    r1 = c["rt"][1] | 0;
  }
  game = makeGame(cfg, fg, c["start"].as<double>(), c["sv"] | 0, r0, r1);
  for (JsonObject e : effective()) game->apply(e);
  game->switch_now = false;
  game->scored = -1;
  game->level = "";
  return true;
}

void Match::gamesWon(int out[2]) {
  out[0] = out[1] = 0;
  for (JsonObject g : d["games"].as<JsonArray>()) {
    if (g["winner"].is<int>()) {
      int w = g["winner"].as<int>();
      if (w == 0 || w == 1) out[w]++;
    }
  }
  if (game->winner >= 0) out[game->winner]++;
}

bool Match::matchOver() {
  if (cfg.games == 1) return game->over();
  return matchWinner() >= 0;
}

int Match::matchWinner() {
  if (cfg.games == 1) return game->winner;
  int won[2];
  gamesWon(won);
  for (int t = 0; t < 2; t++)
    if (won[t] >= need()) return t;
  return -1;
}

optional<string> Match::undoLabel() {
  JsonObject e = lastUndoable();
  if (e.isNull()) return {};
  return describe(e, teams(), cfg);
}

optional<string> Match::badge(int t) {
  Game &g = *game;
  if (g.over() || string(g.layout()) != "standard" || g.hasButtons()) return {};
  Game::Sim s = g.sim(t);
  if (s.winner == t) {
    int won[2];
    gamesWon(won);
    if (won[t] + 1 >= need()) return string("MATCH POINT");
    return string(g.unit()) + " POINT";
  }
  if (s.level == "game" && t != g.serving) return string("BREAK POINT");
  return {};
}

bool Match::point(int &team, string &what) {
  int sv = game->serving;
  int order[2] = {sv, 1 - sv};
  if (sv != 0 && sv != 1) order[0] = 0, order[1] = 1;
  for (int t : order) {
    auto b = badge(t);
    if (b) {
      team = t;
      what = *b;
      return true;
    }
  }
  return false;
}

string Match::callsub() {
  Game &g = *game;
  if (g.over()) {
    if (string(g.layout()) != "standard") return "Final";
    string u = g.unit();
    return fmt("Final \xc2\xb7 %c%s %d", u[0], pyval::lower(u.substr(1)).c_str(), d["cur"]["n"].as<int>());
  }
  return g.serveText(teams());
}

string Match::act(JsonObject e) {
  string k = e["k"] | "";
  JsonArray events = d["cur"]["events"].as<JsonArray>();
  JsonObject stored;
  if (k == "u") {
    JsonObject last = lastUndoable();
    if (last.isNull()) return "nothing to undo";
    e["ud"] = describe(last, teams(), cfg);
    stored = events.add<JsonObject>();
    stored.set(e);
    rebuild();
  } else {
    if (k == "r") {
      if (!e["tm"].is<int>() || e["tm"].as<int>() < 0 || e["tm"].as<int>() >= nTeams()) return "bad team";
      if (!game->hasButtons()) {
        auto x = game->effect(e["tm"].as<int>());
        if (x)
          e["x"] = *x;
        else
          e["x"] = nullptr;
      }
    }
    string err = game->apply(e);
    if (!err.empty()) {
      rebuild();
      return err;
    }
    stored = events.add<JsonObject>();
    stored.set(e);
  }
  JsonArray s = stored["s"].to<JsonArray>();
  game->unitScore(s);
  stored["c"] = game->call();
  e["s"] = stored["s"];
  e["c"] = stored["c"];
  return "";
}

string Match::nextGame(long game_id, double now) {
  Game &g = *game;
  if (!g.over()) return pyval::lower(g.unit()) + " is not over";
  if (matchOver()) return "match is over";
  JsonObject c = cur();
  JsonObject rec = d["games"].as<JsonArray>().add<JsonObject>();
  rec["id"] = c["id"];
  rec["n"] = c["n"];
  g.unitScore(rec["score"].to<JsonArray>());
  if (g.winner >= 0)
    rec["winner"] = g.winner;
  else
    rec["winner"] = nullptr;
  rec["start"] = c["start"];
  int n = c["n"].as<int>() + 1;
  int sv = g.nextFirst();
  JsonObject nc = d["cur"].to<JsonObject>();
  nc["id"] = game_id;
  nc["n"] = n;
  nc["start"] = now;
  nc["sv"] = sv;
  nc["events"].to<JsonArray>();
  rebuild();
  return "";
}

void Match::view(double now, JsonObject out) {
  Game &g = *game;
  out["layout"] = g.layout();
  JsonArray big = out["big"].to<JsonArray>(), mid = out["mid"].to<JsonArray>();
  for (int t = 0; t < 2; t++) {
    big.add(g.big(t));
    auto m = g.mid(t);
    if (m)
      mid.add(*m);
    else
      mid.add(nullptr);
  }
  int won[2];
  gamesWon(won);
  out["need"] = cfg.games > 1 ? need() : 0;
  JsonArray w = out["won"].to<JsonArray>();
  w.add(won[0]);
  w.add(won[1]);
  if (g.over() || !g.show_server) {
    out["server"] = nullptr;
  } else {
    JsonArray s = out["server"].to<JsonArray>();
    s.add(g.serving);
    s.add(g.server_idx);
    s.add(g.server_num);
  }
  if (g.over() || string(g.layout()) != "standard")
    out["serving"] = nullptr;
  else
    out["serving"] = g.serving;
  JsonArray names = out["names"].to<JsonArray>(), pl = out["players"].to<JsonArray>();
  for (JsonObjectConst t : teams()) {
    names.add(t["name"]);
    pl.add(t["players"]);
  }
  out["courts"] = nullptr;
  if (g.courts())
    g.positions(out["courts"]);
  else
    out["courts"] = nullptr;
  out["doubles"] = g.doubles;
  auto st = g.status();
  if (st)
    out["status"] = *st;
  else
    out["status"] = nullptr;
  int pt;
  string what;
  if (point(pt, what)) {
    JsonArray p = out["point"].to<JsonArray>();
    p.add(pt);
    p.add(what);
  } else {
    out["point"] = nullptr;
  }
  out["over"] = g.over();
  if (g.winner >= 0)
    out["winner"] = g.winner;
  else
    out["winner"] = nullptr;
  out["unit"] = g.unit();
  out["match_over"] = matchOver();
  out["last_t"] = g.last_t;
  out["clock"] = nullptr;
  g.clock(now, out["clock"]);
}

}  // namespace sports
