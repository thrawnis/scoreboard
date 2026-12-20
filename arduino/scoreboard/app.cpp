// C++ port of scoreapp.py: see app.h. Each part follows the Python it replaces, in the same order.
#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "pyval.h"

namespace app {

using pyval::fmt;
using pyval::hasKey;
using sports::Match;

// ---------------------------------------------------------------- colours (colors.py)

static const char *const PALETTE[][2] = {{"Red", "FF3000"},  {"Orange", "FF7000"}, {"Yellow", "FFD000"},
                                         {"Green", "30FF30"}, {"Cyan", "00E0FF"},   {"Blue", "0090FF"},
                                         {"Purple", "A060FF"}, {"Pink", "FF40FF"}};
static const char *const DEFAULTS[2] = {"FF3000", "0090FF"};

bool colorValid(JsonVariantConst v) {
  if (!v.is<const char *>()) return false;
  string up = pyval::upper(v.as<const char *>());
  for (auto &c : PALETTE)
    if (up == c[1]) return true;
  return false;
}

void colorsEffective(JsonVariantConst raw, JsonArray out) {
  for (int i = 0; i < 2; i++) {
    JsonVariantConst pick = raw.is<JsonArrayConst>() && i < (int)raw.size() ? raw[i] : JsonVariantConst();
    if (colorValid(pick))
      out.add(pyval::upper(pick.as<const char *>()));
    else
      out.add(DEFAULTS[i]);
  }
}

uint32_t colorAt(JsonVariantConst raw, int team) {
  JsonDocument d;
  colorsEffective(raw, d.to<JsonArray>());
  return (uint32_t)strtoul(d[team].as<const char *>(), nullptr, 16);
}

// ---------------------------------------------------------------- replies

struct StringSink : Sink {
  string s;
  void write(const char *data, size_t len) override { s.append(data, len); }
};

// ArduinoJson writes through this into a Sink, in pieces: the JSON text is never held whole.
struct SinkWriter {
  Sink &sink;
  char buf[512];
  size_t n = 0;
  explicit SinkWriter(Sink &s) : sink(s) {}
  size_t write(uint8_t c) {
    buf[n++] = (char)c;
    if (n == sizeof(buf)) flush();
    return 1;
  }
  size_t write(const uint8_t *s, size_t len) {
    for (size_t i = 0; i < len; i++) write(s[i]);
    return len;
  }
  void flush() {
    if (n) sink.write(buf, n);
    n = 0;
  }
};

struct JsonBody : Body {
  JsonDocument doc;
  void emit(Sink &sink) override {
    SinkWriter w(sink);
    fullPrecision(doc.as<JsonVariant>());  // timestamps to the millisecond (json.h)
    serializeJson(doc, w);
    w.flush();
  }
};

struct TextBody : Body {
  string text;
  explicit TextBody(string t) : text(std::move(t)) {}
  void emit(Sink &sink) override { sink.write(text.data(), text.size()); }
};

struct FileBody : Body {
  Fs &fs;
  string path;
  FileBody(Fs &f, string p) : fs(f), path(std::move(p)) {}
  void emit(Sink &sink) override { fs.streamFile(path, sink); }
};

// GET /api/history: {"max": N, "games": [summary, ...]}, sent from the summary files one at a time.
struct HistoryBody : Body {
  App &app;
  explicit HistoryBody(App &a) : app(a) {}
  void emit(Sink &sink) override {
    string head = fmt("{\"max\":%d,\"games\":[", App::HISTORY_MAX);
    sink.write(head.data(), head.size());
    bool first = true;
    std::vector<long> ids = app.ids;
    for (long gid : ids) {
      string path = app.summaryPath(gid);
      if (!app.fs.exists(path)) continue;
      if (!first) sink.write(",", 1);
      first = false;
      app.fs.streamFile(path, sink);
    }
    sink.write("]}", 2);
  }
};

string Reply::text() const {
  StringSink s;
  if (body) body->emit(s);
  return s.s;
}

static std::unique_ptr<JsonBody> jsonBody() { return std::make_unique<JsonBody>(); }

// ---------------------------------------------------------------- set-up

App::App(Fs &f, const string &dataDir, std::function<double()> clk, std::function<double()> monotonic,
         std::function<void(double)> setClk, std::function<void(JsonObject)> net, std::function<void()> reboot)
    : clock(std::move(clk)), fs(f), mono(std::move(monotonic)), setClock(std::move(setClk)), netInfo(std::move(net)),
      rebootFn(std::move(reboot)) {
  dir = dataDir;
  while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
  synced = !setClock;  // host clocks are already right
  for (const string &d : {dir, dir + "/games"}) {
    if (!fs.exists(d) && !fs.mkdir(d)) writable = false;
  }
  if (!readJson(p("meta.json"), meta) || !meta.is<JsonObject>() || meta.as<JsonObject>().size() == 0) {
    meta.clear();
    meta["next_id"] = 1;
    meta["brightness"] = 100;
  }
  ids = loadHistory();
  trimHistory();  // e.g. a board updated from when 100 games were kept
  JsonDocument cur;
  if (readJson(p("current.json"), cur) && cur.is<JsonObject>() && cur.as<JsonObject>().size()) {
    JsonVariantConst sport = cur["cfg"]["sport"];
    if (cur["cfg"].is<JsonObject>() && !sport.isNull() && !sports::knownSport(sport.as<const char *>())) {
      // a match from a sport that has since been removed (e.g. the 2-6 team scorer)
    } else {
      auto m = std::make_unique<Match>(std::move(cur));
      if (m->valid) match = std::move(m);
    }
  }
  JsonDocument r;
  if (readJson(p("roster.json"), r) && r.is<JsonArray>()) {
    for (JsonVariantConst v : r.as<JsonArrayConst>())
      if (v.is<const char *>()) roster.push_back(v.as<const char *>());
  } else {
    seedRoster();
  }
  // Never hand out an id that's already used, even if meta.json was lost: a new game would otherwise
  // overwrite an old one in the history.
  long next = meta["next_id"] | 1L;
  for (long i : ids) next = std::max(next, i + 1);
  if (match) {
    next = std::max(next, match->d["id"].as<long>() + 1);
    next = std::max(next, match->d["cur"]["id"].as<long>() + 1);
  }
  meta["next_id"] = next;
  saveMeta();
}

// ---------------------------------------------------------------- storage

string App::gamePath(long gid) const { return p(fmt("games/g%05ld.json", gid)); }
string App::summaryPath(long gid) const { return p(fmt("games/s%05ld.json", gid)); }

bool App::readJson(const string &path, JsonDocument &doc) {
  // write() removes the old file before renaming the new one into place (FAT/LittleFS may not rename over
  // a file). If the power went in between, only the .tmp copy is left, and it is complete: use it.
  for (const string &q : {path, path + ".tmp"}) {
    doc.clear();
    if (fs.exists(q) && fs.parseJson(q, doc)) return true;
  }
  doc.clear();
  return false;
}

void App::write(const string &path, const JsonDocument &doc) {
  // How long saves take (a flash write that stalls the board long enough restarts it: see status)
  struct Timer {
    App &a;
    const string &path;
    double t0;
    ~Timer() {
      double ms = (a.mono() - t0) * 1000;
      a.saveStats.n++;
      a.saveStats.lastMs = ms;
      if (ms > a.saveStats.maxMs) {
        a.saveStats.maxMs = ms;
        a.saveStats.maxPath = path;
      }
    }
  } timer{*this, path, mono()};
  string tmp = path + ".tmp";
  JsonDocument out(doc);  // a copy: the timestamps become text (json.h); the original stays numbers
  fullPrecision(out.as<JsonVariant>());
  if (!fs.writeJson(tmp, out)) {
    writable = false;
    return;
  }
  fs.remove(path);
  writable = fs.rename(tmp, path);
}

void App::removeFile(const string &path) { fs.remove(path); }

void App::saveMeta() { write(p("meta.json"), meta); }

// ---------------------------------------------------------------- remembered player names

void App::seedRoster() {
  // First start with this feature: begin with the names already used in the current match and history.
  std::vector<string> found;
  auto consider = [&](JsonArrayConst teams) {
    for (JsonObjectConst t : teams) {
      for (JsonVariantConst pl : t["players"].as<JsonArrayConst>()) {
        if (!pl.is<const char *>() || sports::playerError(pl)) continue;
        string up = pyval::upper(pl.as<const char *>());
        if (up == "P1" || up == "P2") continue;
        bool seen = false;
        for (auto &f : found)
          if (pyval::upper(f) == up) seen = true;
        if (!seen) found.push_back(pl.as<const char *>());
      }
    }
  };
  if (match) consider(match->teams());
  for (long gid : ids) {
    JsonDocument s;
    if (readJson(summaryPath(gid), s)) consider(s["teams"].as<JsonArrayConst>());
  }
  if (found.size() > (size_t)ROSTER_MAX) found.resize(ROSTER_MAX);
  roster = found;
}

void App::saveRoster() {
  JsonDocument d;
  JsonArray a = d.to<JsonArray>();
  for (auto &n : roster) a.add(n);
  write(p("roster.json"), d);
}

void App::remember(const std::vector<string> &names) {
  // Add player names to the front of the remembered list (most recently used first).
  std::vector<string> keep = roster;
  for (auto it = names.rbegin(); it != names.rend(); ++it) {
    string name = pyval::upper(pyval::strip(*it));  // names are shown and stored upper-case everywhere else
    JsonDocument tmp;
    tmp.set(name);
    if (sports::playerError(tmp.as<JsonVariantConst>()) || name == "P1" || name == "P2") continue;
    std::vector<string> nk{name};
    for (auto &k : keep)
      if (pyval::upper(k) != name) nk.push_back(k);
    keep = nk;
  }
  if (keep.size() > (size_t)ROSTER_MAX) keep.resize(ROSTER_MAX);
  if (keep != roster) {
    roster = keep;
    saveRoster();
  }
}

void App::forget(const string &name) {
  string gone = pyval::upper(pyval::strip(name));
  std::vector<string> keep;
  for (auto &k : roster)
    if (pyval::upper(k) != gone) keep.push_back(k);
  if (keep != roster) {
    roster = keep;
    saveRoster();
  }
}

long App::newId() {
  long gid = meta["next_id"].as<long>();
  meta["next_id"] = gid + 1;
  saveMeta();
  return gid;
}

std::vector<long> App::loadHistory() {
  // The saved games' ids, newest first, from the files in games/. A game without its summary file (saved
  // by older code, which kept every summary in index.json) gets one made from its record.
  std::vector<long> games, summaries;
  for (const string &name : fs.list(p("games"))) {
    if (name.size() < 7 || name.substr(name.size() - 5) != ".json" || (name[0] != 'g' && name[0] != 's')) continue;
    string num = name.substr(1, name.size() - 6);
    if (num.empty() || num.find_first_not_of("0123456789") != string::npos) continue;
    (name[0] == 'g' ? games : summaries).push_back(atol(num.c_str()));
  }
  auto has = [](const std::vector<long> &v, long x) { return std::find(v.begin(), v.end(), x) != v.end(); };
  for (long gid : summaries)
    if (!has(games, gid)) removeFile(summaryPath(gid));
  std::sort(games.begin(), games.end());
  std::vector<long> keep;
  for (long gid : games) {
    if (has(summaries, gid)) {
      keep.push_back(gid);
      continue;
    }
    JsonDocument rec;
    if (readJson(gamePath(gid), rec)) {
      JsonDocument s;
      summary(rec.as<JsonObjectConst>(), s.to<JsonObject>());
      write(summaryPath(gid), s);
      keep.push_back(gid);
    }
  }
  removeFile(p("index.json"));
  removeFile(p("index.json.tmp"));
  std::sort(keep.rbegin(), keep.rend());
  return keep;
}

void App::summary(JsonObjectConst rec, JsonObject out) {
  JsonObjectConst cfg = rec["cfg"];
  out["id"] = rec["id"];
  if (cfg["sport"].isNull())
    out["sport"] = "pickleball";
  else
    out["sport"] = cfg["sport"];
  out["preset"] = cfg["preset"];
  out["variant"] = cfg["variant"];
  out["match"] = rec["match"];
  out["n"] = rec["n"];
  out["games"] = cfg["games"];
  out["mode"] = cfg["mode"];
  out["scoring"] = cfg["scoring"];
  out["teams"] = rec["teams"];
  out["start"] = rec["start"];
  out["end"] = rec["end"];
  out["score"] = rec["score"];
  out["winner"] = rec["winner"];
  out["status"] = rec["status"];
  out["changes"] = rec["events"].size();
}

void App::saveRecord(const char *status) {
  Match &m = *match;
  JsonObject cur = m.cur();
  sports::Game &g = *m.game;
  JsonDocument rec;
  rec["id"] = cur["id"];
  rec["match"] = m.d["id"];
  rec["n"] = cur["n"];
  rec["cfg"] = m.d["cfg"];
  rec["teams"] = m.d["teams"];
  rec["start"] = cur["start"];
  rec["end"] = clock();
  g.unitScore(rec["score"].to<JsonArray>());
  if (g.winner >= 0)
    rec["winner"] = g.winner;
  else
    rec["winner"] = nullptr;
  rec["first_serving"] = g.first_serving;
  rec["status"] = status;
  rec["events"] = cur["events"];
  long id = rec["id"].as<long>();
  write(gamePath(id), rec);
  JsonDocument s;
  summary(rec.as<JsonObjectConst>(), s.to<JsonObject>());
  write(summaryPath(id), s);
  if (!synced) unsyncedIds.push_back(id);
  ids.erase(std::remove(ids.begin(), ids.end(), id), ids.end());
  ids.push_back(id);
  std::sort(ids.rbegin(), ids.rend());
  trimHistory();
}

void App::trimHistory() {
  // Keep only the newest HISTORY_MAX games, deleting the older files.
  for (size_t i = HISTORY_MAX; i < ids.size(); i++) {
    removeFile(gamePath(ids[i]));
    removeFile(summaryPath(ids[i]));
  }
  if (ids.size() > (size_t)HISTORY_MAX) ids.resize(HISTORY_MAX);
}

void App::deleteRecord(long gid) {
  removeFile(gamePath(gid));
  removeFile(summaryPath(gid));
  ids.erase(std::remove(ids.begin(), ids.end(), gid), ids.end());
}

void App::changed(bool saveNow) {
  version++;
  if (saveNow)
    flush();
  else
    saveDue = mono() + SAVE_DELAY;
}

void App::flush() {
  saveDue = -1;
  if (match)
    write(p("current.json"), match->d);
  else
    removeFile(p("current.json"));
}

void App::tick() {
  if (saveDue >= 0 && mono() >= saveDue) flush();
  if (match && string(match->game->layout()) == "timed" && match->game->expired(clock())) {
    JsonDocument e;
    e["k"] = "cexp";  // the period's clock ran out
    event(e);
  }
  if (alert.on && clock() >= alert.until) {
    alert.on = false;
    version++;
  }
  if (rebootDue >= 0 && mono() >= rebootDue) {
    rebootDue = -1;
    flush();
    if (rebootFn) rebootFn();
  }
}

// ---------------------------------------------------------------- time

void App::syncTime(JsonVariantConst nowv) {
  // Adopt a client's clock when ours is unset (the Pico has no RTC battery).
  bool ok;
  double now = pyval::toFloat(nowv, ok);
  if (!ok || now < 1.6e9 || !setClock) return;
  double delta = now - clock();
  if (std::fabs(delta) < 3) {
    synced = true;
    return;
  }
  bool wasUnset = clock() < 1.6e9;
  setClock(now);
  if (wasUnset && !synced && match) {
    // Times logged before the first sync used the unset clock; shift them. Times restored from an
    // earlier, synced boot are already right.
    JsonObject cur = match->cur();
    if (cur["start"].as<double>() < 1.6e9) cur["start"] = cur["start"].as<double>() + delta;
    for (JsonObject e : cur["events"].as<JsonArray>())
      if (e["t"].as<double>() < 1.6e9) e["t"] = e["t"].as<double>() + delta;
    match->rebuild();
  }
  if (wasUnset && !synced) {
    shiftRecords(delta);
    version++;
  }
  if (alert.on) {
    alert.until += delta;
    version++;  // phones that only fetch changes must see the alert's new end time
  }
  synced = true;
}

void App::shiftRecords(double delta) {
  for (long gid : unsyncedIds) {
    JsonDocument rec;
    if (!readJson(gamePath(gid), rec)) continue;
    rec["start"] = rec["start"].as<double>() + delta;
    rec["end"] = rec["end"].as<double>() + delta;
    for (JsonObject e : rec["events"].as<JsonArray>()) e["t"] = e["t"].as<double>() + delta;
    write(gamePath(gid), rec);
    JsonDocument s;
    summary(rec.as<JsonObjectConst>(), s.to<JsonObject>());
    write(summaryPath(gid), s);
  }
  unsyncedIds.clear();
}

// ---------------------------------------------------------------- actions

App::Err App::needMatch() {
  if (!match) return {400, "no match in progress"};
  return {};
}

App::Err App::team(JsonObjectConst body, int &out) {
  JsonVariantConst t = body["team"];
  int n = match ? match->nTeams() : 2;
  long team = -1;
  bool known = false;
  if (t.is<const char *>()) {
    string low = pyval::lower(t.as<const char *>());
    if (low == "a" || low == "b") {
      team = low == "a" ? 0 : 1;
      known = true;
    } else if (!low.empty() && low.find_first_not_of("0123456789") == string::npos) {
      team = atol(low.c_str());
      known = true;
    }
  } else if (t.is<bool>()) {
    team = t.as<bool>() ? 1 : 0;
    known = true;
  } else if (t.is<long long>()) {
    team = (long)t.as<long long>();
    known = true;
  } else if (t.is<double>()) {
    double d = t.as<double>();
    if (d == std::floor(d)) {
      team = (long)d;
      known = true;
    }
  }
  if (known && team >= 0 && team < n) {
    out = (int)team;
    return {};
  }
  return {400, fmt("team must be 0-%d", n - 1)};
}

App::Err App::event(JsonDocument &doc) {
  Err e0 = needMatch();
  if (e0.code) return e0;
  Match &m = *match;
  bool wasOver = m.game->over();
  int wasServing = m.game->serving;
  doc["t"] = clock();
  JsonObject e = doc.as<JsonObject>();
  string err = m.act(e);
  if (!err.empty()) return {400, err};
  bool nowOver = m.game->over();
  sports::Game &g = *m.game;
  string k = e["k"] | "";
  if (k == "r" && g.scored >= 0) {
    string level = g.level;
    if (level == "unit" && m.matchOver()) level = "match";
    string text;
    if (level == "point")
      text = g.pointCaption(e);
    else if (level == "game")
      text = "GAME";
    else if (level == "unit")
      text = g.unit();
    else
      text = "MATCH";
    celebrate.n++;
    celebrate.tm = g.scored;
    celebrate.level = level;
    celebrate.text = text;
  } else if (k == "r" && !g.over() && string(g.layout()) == "standard") {
    // Side-out scoring: the rally only moved the serve. Easy to miss on the board, so it says so.
    celebrate.n++;
    celebrate.tm = g.serving;
    celebrate.level = "serve";
    celebrate.text = g.serving != wasServing ? "SIDE OUT" : "2ND SERVER";
  }
  if (k == "u") undone++;  // the board stops celebrating what was undone
  if (g.switch_now && !m.matchOver()) {  // no reminder once the match is decided
    alert.on = true;
    alert.k = "switch";
    alert.until = e["t"].as<double>() + 8;
  } else if (alert.on && alert.k == "switch" && (k == "r" || k == "u" || k == "adj")) {
    // The reminder is out of date: the point that called for it was undone or corrected, or play has
    // already gone on. Don't keep the score hidden behind it.
    alert.on = false;
  }
  if (nowOver && !wasOver)
    saveRecord("final");
  else if (wasOver && !nowOver)
    deleteRecord(m.cur()["id"].as<long>());
  changed(nowOver != wasOver);
  return {};
}

void App::abandon() {
  if (match && !match->game->over() && !match->effective().empty()) saveRecord("abandoned");
}

App::Err App::newMatch(JsonObjectConst body) {
  JsonDocument cfgDoc;
  string cerr;
  if (!sports::cleanCfgChecked(body["cfg"], cfgDoc.to<JsonObject>(), cerr))
    return {400, "bad request (ValueError: " + cerr + ")"};
  sports::Cfg cfg;
  sports::Cfg::parse(cfgDoc.as<JsonObjectConst>(), cfg);
  auto terr = sports::teamsError(body["teams"], cfg);
  if (terr) return {400, *terr};  // before abandoning the current game
  abandon();
  long matchId = newId();
  long gameId = newId();
  JsonVariantConst fs = body["first_serving"];
  int first = 0;
  if ((fs.is<long long>() || fs.is<double>() || fs.is<bool>()) &&
      (fs.is<bool>() ? fs.as<bool>() : fs.as<double>() == 1.0))
    first = 1;
  if (fs.is<const char *>()) {
    string s = fs.as<const char *>();
    if (s == "1" || s == "b" || s == "B") first = 1;
  }
  match = Match::create(matchId, gameId, body["cfg"], body["teams"], first, clock());
  // Each sport's settings as last played, for the new-match form to start from (C++ version only)
  string sport = match->d["cfg"]["sport"] | "pickleball";
  meta["last_cfg"][sport] = match->d["cfg"];
  saveMeta();
  alert.on = false;
  changed(true);
  // From the match's cleaned teams (upper-case, placeholders like P1 already filled in), not the raw
  // request: a malformed request can't break anything here, and the list matches what's on the board.
  std::vector<string> names;
  for (JsonObjectConst t : match->teams())
    for (JsonVariantConst pl : t["players"].as<JsonArrayConst>()) names.push_back(pl.as<const char *>());
  remember(names);
  return {};
}

string App::clickerContinue() {
  if (!match || !match->game->over()) return "";
  backDoc.set(match->d);  // the finished match: holding the button first thing in the next setup goes back
  backGame = -1;
  if (!match->matchOver()) {
    if (nextGame().code) return "";
    backGame = match->cur()["id"].as<long>();
    return pyval::upper(match->game->unit()) + " " + std::to_string(match->cur()["n"].as<int>());
  }
  // A rematch: the same sport, settings and players; the first team serves first, as in a new match.
  JsonDocument body;
  body["cfg"] = match->d["cfg"];
  body["teams"] = match->d["teams"];
  body["first_serving"] = 0;
  if (newMatch(body.as<JsonObjectConst>()).code) return "";
  backGame = match->cur()["id"].as<long>();
  return "REMATCH";
}

bool App::clickerBack() {
  // Back from a next game or rematch the clicker started, before anything in its setup was touched: the
  // finished match as it was, with its final point undone.
  if (backGame < 0 || !match || match->cur()["id"].as<long>() != backGame || setupTouched) return false;
  backGame = -1;
  JsonDocument doc;
  doc.set(backDoc);
  backDoc.clear();
  auto m = std::make_unique<sports::Match>(std::move(doc));
  if (!m->valid) return false;
  match = std::move(m);
  alert.on = false;
  JsonDocument ev;
  ev["k"] = "u";
  event(ev);  // the final point undone (and the game's saved result with it)
  changed(true);
  boardNote("UNDO");
  return true;
}

bool App::clickerSetup() { return setupStage() != 0; }

int App::setupStage() {
  if (!match || match->game->over() || !match->game->courts()) return 0;
  const sports::Game &g = *match->game;
  if (g.rallies || g.score(0) || g.score(1)) return 0;
  long gid = match->cur()["id"].as<long>();
  if (gid == setupDone) return 0;
  if (gid != setupGame) {  // a new game's setup: the players as they are now, the first option
    setupGame = gid;
    setupOpt = 0;
    setupTouched = false;
    setupPlayers.clear();
    for (JsonVariantConst t : match->teams())
      for (JsonVariantConst p : t["players"].as<JsonArrayConst>()) setupPlayers.push_back(p | "");
    static const int RIGHT[4][2] = {{0, 0}, {0, 1}, {1, 1}, {1, 0}};
    for (int c = 0; c < 4 && g.doubles; c++)  // start from the courts as they are
      if (RIGHT[c][0] == g.right[0] && RIGHT[c][1] == g.right[1]) setupOpt = c;
    setupAt = setupOptions() > 1 ? 1 : 2;
  }
  return setupAt;
}

int App::setupLineups() {
  // Team line-ups (who plays with whom, at which end), before the match's first game only: doubles, the 3
  // pairings at both ends (6); singles, both ends (2). Later games keep the teams (1).
  if (match->cur()["n"].as<int>() != 1) return 1;
  JsonArrayConst t = match->teams();
  int per = match->game->doubles ? 2 : 1;
  if (t.size() != 2 || (int)t[0]["players"].size() != per || (int)t[1]["players"].size() != per ||
      (int)setupPlayers.size() != 2 * per)
    return 1;
  return per == 2 ? 6 : 2;
}

int App::setupOptions() { return setupLineups() * (match->game->doubles ? 4 : 1); }

void App::setupShow() {
  // Player option setupOpt: the line-up (setupOpt / 4 in doubles), then who starts in each right court,
  // in an order where each step changes one thing. The serving team stays as it is.
  bool dbl = match->game->doubles;
  int lineups = setupLineups(), courts = dbl ? 4 : 1;
  int lineup = setupOpt / courts, c = setupOpt % courts;
  if (lineups > 1) {
    // the pairings of the players (A's, then B's, as they were), as team A's and team B's; odd: ends swapped
    static const int PAIRS[3][4] = {{0, 1, 2, 3}, {0, 2, 3, 1}, {0, 3, 1, 2}};
    static const int ONE[4] = {0, 1, 0, 0};
    const int *q = dbl ? PAIRS[lineup / 2] : ONE;
    bool swapEnds = lineup % 2 == 1;
    JsonArray t = match->d["teams"].as<JsonArray>();
    JsonArray first = t[swapEnds ? 1 : 0]["players"].as<JsonArray>();
    JsonArray second = t[swapEnds ? 0 : 1]["players"].as<JsonArray>();
    int per = dbl ? 2 : 1;
    for (int i = 0; i < per; i++) {
      first[i] = setupPlayers[q[i]];
      second[i] = setupPlayers[q[per + i]];
    }
  }
  static const int RIGHT[4][2] = {{0, 0}, {0, 1}, {1, 1}, {1, 0}};
  setupPos(match->game->serving, RIGHT[c][0], RIGHT[c][1]);
}

void App::setupPos(int sv, int r0, int r1) {
  // One entry in the game's log for the whole setup: replace the arrangement the last press set.
  JsonArray events = match->d["cur"]["events"].as<JsonArray>();
  if (events.size() && string(events[events.size() - 1]["k"] | "") == "pos") {
    events.remove(events.size() - 1);
    match->rebuild();
  }
  JsonDocument ev;
  ev["k"] = "pos";
  ev["sv"] = sv;
  JsonArray rt = ev["rt"].to<JsonArray>();
  rt.add(r0);
  rt.add(r1);
  event(ev);
}

void App::clickerPress(const char *pattern) {
  poke++;  // wakes a board dimmed for being idle
  // A single press acts at once; a second press right after it makes it a double press ("redouble"): take
  // back what the single did, then do the double press.
  int took = lastSingle;
  lastSingle = SINGLE_NONE;
  if (!strcmp(pattern, "redouble")) {
    if (took == SINGLE_POINT) {
      JsonDocument q;
      q.to<JsonObject>();
      handle("POST", "/api/w/undo", q.as<JsonObjectConst>(), "");
    } else if (took == SINGLE_OPTION) {
      int n = setupOptions();
      setupOpt = (setupOpt + n - 1) % n;
      setupShow();
    } else if (took == SINGLE_SERVE) {
      setupPos(1 - match->game->serving, match->game->right[0], match->game->right[1]);
    } else if (took == SINGLE_CONTINUE) {
      return;  // the single started the next game (or a rematch): a double press does the same
    }
    pattern = "double";
  }
  bool single = !strcmp(pattern, "single"), dbl = !strcmp(pattern, "double"), hold = !strcmp(pattern, "long");
  int stage = setupStage();
  if (stage && hold && clickerBack()) return;
  if (stage) setupTouched = true;
  if (stage == 1) {  // the players' places: press for the next option, hold for the one before, double: next step
    int n = setupOptions();
    if (single || hold) {
      setupOpt = (setupOpt + (single ? 1 : n - 1)) % n;
      setupShow();
      if (single) lastSingle = SINGLE_OPTION;
    } else if (dbl) {
      setupAt = 2;
      version++;
    }
    return;
  }
  if (stage == 2) {  // the serving team: press to swap, double to play, hold: back to the players
    const sports::Game &g = *match->game;
    if (single) {
      setupPos(1 - g.serving, g.right[0], g.right[1]);
      lastSingle = SINGLE_SERVE;
    } else if (dbl) {
      setupDone = setupGame;
      version++;
      boardNote("PLAY");
    } else if (hold && setupOptions() > 1) {
      setupAt = 1;
      version++;
    }
    return;
  }
  // The board says what happened when it isn't plain from the score: UNDO, REMATCH, GAME 2, NO MATCH.
  string action = clickerAction(pattern);
  if (action == "none") return;
  if (action == "undo" && match && match->game->courts() && !match->game->over() && !match->game->rallies &&
      match->cur()["id"].as<long>() == setupDone) {
    setupDone = -1;  // held before the first rally: back to the setup's serve step, keeping the arrangement
    setupAt = 2;
    version++;
    return;
  }
  if (action != "undo") {
    string did = clickerContinue();  // game or match over: carry on
    if (!did.empty()) {
      boardNote(did);
      if (single) lastSingle = SINGLE_CONTINUE;
      return;
    }
  }
  JsonDocument q;
  q.to<JsonObject>();
  Reply r = handle("POST", "/api/w/" + clickerEndpoint(action), q.as<JsonObjectConst>(), "");
  if (single && r.code == 200) lastSingle = SINGLE_POINT;
  if (r.code == 200 && action == "undo")
    boardNote("UNDO");
  else if (r.code != 200 && !match)
    boardNote("NO", "MATCH");
}

App::Err App::nextGame() {
  Err e0 = needMatch();
  if (e0.code) return e0;
  Match &m = *match;
  // Check before allocating an id so a refused request doesn't burn one.
  if (!m.game->over()) return {400, pyval::lower(m.game->unit()) + " is not over"};
  if (m.matchOver()) return {400, "match is over"};
  string err = m.nextGame(newId(), clock());
  if (!err.empty()) return {400, err};
  if (alert.on && alert.k != "switch") alert.on = false;  // a set that ended on an odd game: still switch
  changed(true);
  return {};
}

// ---------------------------------------------------------------- views

int App::remoteTeam() {
  JsonVariantConst v = meta["remote_team"];
  if (v.isNull()) return 1;
  return pyval::truthy(v) ? 1 : 0;
}

string App::clickerAction(const char *pattern) {
  // What a clicker press pattern does (fixed): one press, a point for the serving team; a double press, for
  // the receiving team; holding the button undoes.
  if (!strcmp(pattern, "single")) return "serving";
  if (!strcmp(pattern, "double")) return "receiving";
  if (!strcmp(pattern, "long")) return "undo";
  return "none";
}

string App::clickerEndpoint(const string &action) {
  // "serving" / "receiving" as the team's /api/w/ action ("a" or "b") for the game as it stands. Games
  // without a serve (the timed ones) use the remote's team as the "serving" one.
  if (action != "serving" && action != "receiving") return action;
  int t = remoteTeam();
  if (match && string(match->game->layout()) != "timed") t = match->game->serving;
  if (action == "receiving") t = 1 - t;
  return t ? "b" : "a";
}

void App::buildState(JsonObject out) {
  double now = clock();
  JsonObject ck = out["clicker"].to<JsonObject>();
  ck["connected"] = clickerCount > 0;
  ck["count"] = clickerCount;
  ck["known"] = (int)clickers.size();
  ck["pairing"] = clickerPairing;
  JsonArray list = ck["list"].to<JsonArray>();  // the paired clickers: {id (for removing), name, connected}
  for (const ClickerInfo &c : clickers) {
    JsonObject o = list.add<JsonObject>();
    o["id"] = c.id;
    o["name"] = c.name;
    o["connected"] = c.up;
  }
  out["captive"] = captive();
  out["remote_setup"] = setupStage();  // the clicker's setup step: 0 (none), 1 players, 2 serve (C++ only)
  out["last_cfg"] = meta["last_cfg"];  // each sport's settings as last played (null before any match)
  out["v"] = version;
  out["now"] = now;
  out["synced"] = synced;
  out["storage"] = writable;
  if (meta["brightness"].isNull())
    out["brightness"] = 100;
  else
    out["brightness"] = meta["brightness"];
  if (meta["serpentine"].isNull())
    out["serpentine"] = true;
  else
    out["serpentine"] = meta["serpentine"];
  if (meta["court"].isNull())
    out["court"] = "over";
  else
    out["court"] = meta["court"];
  colorsEffective(meta["colors"], out["colors"].to<JsonArray>());
  out["remote_team"] = remoteTeam();
  if (meta["animations"].isNull())
    out["animations"] = true;
  else
    out["animations"] = meta["animations"];
  if (alert.on) {
    JsonObject a = out["alert"].to<JsonObject>();
    a["k"] = alert.k;
    a["until"] = alert.until;
  } else {
    out["alert"] = nullptr;
  }
  if (!match) {
    out["match"] = nullptr;
    return;
  }
  Match &m = *match;
  sports::Game &g = *m.game;
  JsonObject cur = m.cur();
  JsonObject mo = out["match"].to<JsonObject>();
  mo["id"] = m.d["id"];
  mo["cfg"] = m.d["cfg"];
  mo["teams"] = m.d["teams"];
  mo["games"] = m.d["games"];
  mo["n"] = cur["n"];
  int won[2];
  m.gamesWon(won);
  JsonArray w = mo["won"].to<JsonArray>();
  w.add(won[0]);
  w.add(won[1]);
  mo["need"] = m.need();
  int mw = m.matchWinner();
  if (mw >= 0)
    mo["winner"] = mw;
  else
    mo["winner"] = nullptr;
  mo["over"] = m.matchOver();
  mo["sport"] = m.sport();
  JsonObject go = mo["game"].to<JsonObject>();
  go["id"] = cur["id"];
  go["start"] = cur["start"];
  go["unit"] = g.unit();
  go["verb"] = g.verb();
  g.unitScore(go["scores"].to<JsonArray>());
  go["layout"] = g.layout();
  if (g.hasButtons()) {
    JsonArray b = go["buttons"].to<JsonArray>();
    for (int x : g.buttons()) b.add(x);
  } else {
    go["buttons"] = nullptr;
  }
  go["allow_minus"] = false;
  JsonArray big = go["big"].to<JsonArray>(), mid = go["mid"].to<JsonArray>();
  for (int t = 0; t < m.nTeams(); t++) {
    big.add(g.big(t));
    auto mm = g.mid(t);
    if (mm)
      mid.add(*mm);
    else
      mid.add(nullptr);
  }
  auto st = g.status();
  if (st)
    go["status"] = *st;
  else
    go["status"] = nullptr;
  go["serving"] = g.serving;
  go["first_serving"] = g.first_serving;
  go["server_idx"] = g.server_idx;
  go["server_num"] = g.server_num;
  go["show_server"] = g.show_server;
  auto sd = g.side();
  if (sd)
    go["side"] = *sd;
  else
    go["side"] = nullptr;
  JsonArray r = go["right"].to<JsonArray>();
  r.add(g.right[0]);
  r.add(g.right[1]);
  go["positions"] = nullptr;  // (replaced below where the game has positions)
  g.positions(go["positions"]);
  go["call"] = g.call();
  go["callsub"] = m.callsub();
  if (g.winner >= 0)
    go["winner"] = g.winner;
  else
    go["winner"] = nullptr;
  go["over"] = g.over();
  go["clock"] = nullptr;
  g.clock(now, go["clock"]);
  go["last_t"] = g.last_t;
  go["rallies"] = g.rallies;
  go["can_setup"] = g.rallies == 0 && g.score(0) == 0 && g.score(1) == 0;
  auto sl = g.setupLabel();
  if (sl)
    go["setup_label"] = *sl;
  else
    go["setup_label"] = nullptr;
  JsonArray eff = go["effect"].to<JsonArray>(), badge = go["badge"].to<JsonArray>();
  for (int t = 0; t < m.nTeams(); t++) {
    auto x = g.effect(t);
    if (x)
      eff.add(*x);
    else
      eff.add(nullptr);
    auto b = m.badge(t);
    if (b)
      badge.add(*b);
    else
      badge.add(nullptr);
  }
  g.adjustSpec(go["adjust"].to<JsonArray>());
  auto ul = m.undoLabel();
  if (ul)
    go["undo"] = *ul;
  else
    go["undo"] = nullptr;
  go["changes"] = cur["events"].size();
}

string App::watchText() {
  if (!match) return "No match in progress";
  Match &m = *match;
  sports::Game &g = *m.game;
  JsonArrayConst t = m.teams();
  std::vector<string> lines;
  lines.push_back(pyval::str(t[0]["name"]) + " " + g.big(0) + " - " + g.big(1) + " " + pyval::str(t[1]["name"]));
  if (g.mid(0)) lines.push_back("Games " + *g.mid(0) + "-" + *g.mid(1));
  JsonDocument clk;
  g.clock(clock(), clk.to<JsonVariant>());
  bool hasClock = !clk.isNull();
  if (hasClock && !g.over())
    lines.push_back(string(clk["period_text"] | "") + " " + (clk["text"] | "") +
                    (clk["running"].as<bool>() ? "" : " (stopped)"));
  if (g.over()) {
    if (g.winner < 0)
      lines.push_back("Final: tie");
    else
      lines.push_back(pyval::str(t[g.winner]["name"]) + " wins the " +
                      (m.matchOver() ? string("match") : pyval::lower(g.unit())));
  } else if (!hasClock) {
    lines.push_back(g.call() + "  " + m.callsub());
  }
  string out;
  for (size_t i = 0; i < lines.size(); i++) out += (i ? "\n" : "") + lines[i];
  return out;
}

// ---------------------------------------------------------------- HTTP

Reply App::error(int code, const string &msg) {
  // An error reply, with the current state: as in the Python version, a phone gets the state back
  // with every error.
  Reply r;
  r.code = code;
  auto b = jsonBody();
  b->doc["error"] = msg;
  buildState(b->doc["state"].to<JsonObject>());
  r.body = std::move(b);
  return r;
}

Reply App::handle(const string &method, const string &path0, JsonObjectConst query, const string &rawBody) {
  JsonDocument bodyDoc;
  if (!rawBody.empty()) {
    DeserializationError de = deserializeJson(bodyDoc, rawBody);
    if (de) {
      Reply r;
      r.code = 400;
      auto b = jsonBody();
      b->doc["error"] = "invalid JSON";
      r.body = std::move(b);
      return r;
    }
  }
  if (!bodyDoc.is<JsonObject>()) bodyDoc.to<JsonObject>();
  JsonObjectConst body = bodyDoc.as<JsonObjectConst>();
  JsonVariantConst now = pyval::truthy(body["now"]) ? body["now"] : query["now"];
  if (pyval::truthy(now)) syncTime(now);
  string path = path0;
  while (!path.empty() && path.back() == '/') path.pop_back();
  Reply reply;
  Err err = route(method, path, body, query, reply);
  if (err.code) return error(err.code, err.msg);
  return reply;
}

static bool strIn(JsonVariantConst v, std::initializer_list<const char *> list) {
  if (!v.is<const char *>()) return false;
  for (const char *s : list)
    if (!strcmp(v.as<const char *>(), s)) return true;
  return false;
}

App::Err App::route(const string &method, const string &path, JsonObjectConst body, JsonObjectConst query,
                    Reply &reply) {
  auto json = [&](std::unique_ptr<JsonBody> b) {
    reply.ctype = "application/json";
    reply.body = std::move(b);
  };
  if (path.rfind("/api/w/", 0) == 0 && (method == "POST" || path == "/api/w/point" || path == "/api/w/loss")) {
    // Minimal endpoints for Apple Watch / Siri Shortcuts: plain-text reply.
    string what = path.substr(7);
    Err e{};
    if (what == "point" || what == "loss") {
      // For a one- or two-button remote: "point" is a rally won by the remote's team (the Settings
      // choice), "loss" a rally won by the other team. (GET works too, for simple button apps.)
      e = needMatch();
      if (!e.code && string(match->game->layout()) != "standard") e = {400, "the remote needs a two-team rally game"};
      if (!e.code) {
        int mine = remoteTeam();
        JsonDocument ev;
        ev["k"] = "r";
        ev["tm"] = what == "point" ? mine : 1 - mine;
        e = event(ev);
      }
    } else if (what == "undo") {
      JsonDocument ev;
      ev["k"] = "u";
      e = event(ev);
    } else if (what == "clock") {
      e = needMatch();
      if (!e.code && string(match->game->layout()) != "timed") e = {400, "no game clock in this sport"};
      if (!e.code) {
        JsonDocument ev;
        ev["k"] = match->game->isRunning() ? "cp" : "cs";
        e = event(ev);
      }
    } else if (what.rfind("a", 0) == 0 || what.rfind("b", 0) == 0) {
      string first = what.substr(0, what.find('/'));
      if (first != "a" && first != "b") {
        e = {404, "unknown action"};
      } else {
        // /api/w/a scores the first button's value; /api/w/a/3 scores 3
        JsonDocument tb;
        tb["team"] = first;
        int tm = 0;
        e = team(tb.as<JsonObjectConst>(), tm);
        JsonDocument ev;
        ev["k"] = "r";
        ev["tm"] = tm;
        if (!e.code) e = needMatch();
        if (!e.code && match->game->hasButtons()) {
          size_t slash = what.find('/');
          if (slash != string::npos) {
            JsonDocument nv;
            nv.set(what.substr(slash + 1));
            bool ok;
            long nn = pyval::toInt(nv.as<JsonVariantConst>(), ok);
            if (!ok) return {400, "bad request (ValueError: invalid literal for int())"};
            ev["n"] = nn;
          } else {
            ev["n"] = match->game->buttons()[0];
          }
        }
        if (!e.code) e = event(ev);
      }
    } else if (what != "score") {
      e = {404, "unknown action"};
    }
    reply.ctype = "text/plain";
    string text = e.code ? e.msg + "\n" + watchText() : watchText();
    reply.body = std::make_unique<TextBody>(text);
    return {};
  }

  if (method == "GET" && path == "/api/state") {
    // Phones ask every second. When nothing changed since the version they have, a few bytes say so
    // instead of the whole state (it was 2-3 KB a second per phone).
    bool ok = false;
    long have = pyval::truthy(query["v"]) ? pyval::toInt(query["v"], ok) : 0;
    if (!ok) have = 0;
    auto b = jsonBody();
    if (have && have == version) {
      b->doc["v"] = version;
      b->doc["now"] = clock();
      b->doc["same"] = true;
    } else {
      buildState(b->doc.to<JsonObject>());
    }
    json(std::move(b));
    return {};
  }

  if (method == "POST") {
    if (hasKey(body, "v")) {
      JsonVariantConst v = body["v"];
      bool same = (v.is<long long>() || v.is<double>()) && v.as<double>() == (double)version;
      if (!same) return {409, "the score changed on another device; check it and try again"};
    }
    if (path == "/api/rally") {
      int tm;
      Err e = team(body, tm);
      if (e.code) return e;
      JsonDocument ev;
      ev["k"] = "r";
      ev["tm"] = tm;
      if (hasKey(body, "n")) {
        bool ok;
        long nn = pyval::toInt(body["n"], ok);
        if (!ok) return {400, "bad request (ValueError: n)"};
        ev["n"] = nn;
      }
      e = event(ev);
      if (e.code) return e;
    } else if (path == "/api/clock") {
      Err e = needMatch();
      if (e.code) return e;
      string action = body["action"].is<const char *>() ? body["action"].as<const char *>() : "";
      if (action == "toggle") action = match->game->isRunning() ? "stop" : "start";
      const char *kind = action == "start" ? "cs"
                         : action == "stop" ? "cp"
                         : action == "set"  ? "cset"
                         : action == "next" ? "cper"
                         : action == "ot"   ? "cot"
                         : action == "end"  ? "cend"
                                            : nullptr;
      if (string(match->game->layout()) != "timed" || !kind) return {400, "unknown clock action"};
      JsonDocument ev;
      ev["k"] = kind;
      if (action == "set") {
        bool ok = true;
        double secs = hasKey(body, "secs") ? pyval::toFloat(body["secs"], ok) : 0.0;
        if (!ok) return {400, "bad request (ValueError: secs)"};
        ev["secs"] = secs;
      }
      e = event(ev);
      if (e.code) return e;
    } else if (path == "/api/undo") {
      JsonDocument ev;
      ev["k"] = "u";
      Err e = event(ev);
      if (e.code) return e;
    } else if (path == "/api/positions") {
      JsonVariantConst right = pyval::truthy(body["right"]) ? body["right"] : JsonVariantConst();
      int r0 = 0, r1 = 0;
      if (!right.isNull()) {
        if (!right.is<JsonArrayConst>() || right.size() < 2) return {400, "bad request (TypeError: right)"};
        r0 = pyval::truthy(right[0]) ? 1 : 0;
        r1 = pyval::truthy(right[1]) ? 1 : 0;
      }
      JsonDocument ev;
      ev["k"] = "pos";
      ev["sv"] = pyval::truthy(body["serving"]) ? 1 : 0;
      JsonArray rt = ev["rt"].to<JsonArray>();
      rt.add(r0);
      rt.add(r1);
      Err e = event(ev);
      if (e.code) return e;
    } else if (path == "/api/adjust") {
      JsonDocument ev;
      ev["k"] = "adj";
      ev["sv"] = 0;
      ev["si"] = 0;
      ev["sn"] = 1;
      JsonArray rt = ev["rt"].to<JsonArray>();
      rt.add(0);
      rt.add(0);
      for (const char *key : {"s", "g", "p", "sv", "si", "sn", "rt"})
        if (hasKey(body, key)) ev[key] = body[key];
      Err e = event(ev);
      if (e.code) return e;
    } else if (path == "/api/next_game") {
      Err e = nextGame();
      if (e.code) return e;
    } else if (path == "/api/match") {
      Err e = newMatch(body);
      if (e.code) return e;
    } else if (path == "/api/end_match") {
      abandon();
      match.reset();
      alert.on = false;
      changed(true);
    } else if (path == "/api/settings") {
      if (hasKey(body, "brightness")) {
        bool ok;
        long b = pyval::toInt(body["brightness"], ok);
        if (!ok) return {400, "bad request (TypeError: brightness)"};
        meta["brightness"] = std::max(5L, std::min(100L, b));
        saveMeta();
        settingsChanged();
      }
      if (hasKey(body, "animations")) {
        meta["animations"] = pyval::truthy(body["animations"]);
        saveMeta();
        settingsChanged();
      }
      JsonVariantConst rtv = body["remote_team"];
      double rtd = rtv.is<bool>() ? (rtv.as<bool>() ? 1 : 0) : rtv.as<double>();
      bool rtNum = (rtv.is<long long>() || rtv.is<double>() || rtv.is<bool>()) && (rtd == 0 || rtd == 1);
      if (rtNum || strIn(rtv, {"a", "b", "A", "B"})) {
        meta["remote_team"] = (rtNum ? rtd == 1 : strIn(rtv, {"b", "B"})) ? 1 : 0;
        saveMeta();
        settingsChanged();
      }
      if (hasKey(body, "colors")) {
        // Team colours: a list of up to 2 palette colours ("RRGGBB"), or null for red and blue
        JsonVariantConst picked = body["colors"];
        if (picked.isNull()) {
          meta.remove("colors");
        } else if (picked.is<JsonArrayConst>() && picked.size() <= 2) {
          for (JsonVariantConst c : picked.as<JsonArrayConst>())
            if (!colorValid(c)) return {400, "team colours must come from the palette"};
          colorsEffective(picked, meta["colors"].to<JsonArray>());
        } else {
          return {400, "team colours must come from the palette"};
        }
        saveMeta();
        settingsChanged();
      }
      if (strIn(body["court"], {"over", "mirror", "same"})) {
        meta["court"] = body["court"];  // court diagram orientation; applies at once
        saveMeta();
        settingsChanged();
      }
      if (hasKey(body, "serpentine")) {
        bool want = pyval::truthy(body["serpentine"]);
        bool have = meta["serpentine"].isNull() ? true : pyval::truthy(meta["serpentine"]);
        if (want != have) {
          // Is the bottom panel of the stacked board mounted upside-down? Also applied at start-up.
          meta["serpentine"] = want;
          saveMeta();
          settingsChanged();
          rebootDue = mono() + 1.5;
        }
      }
      if (pyval::truthy(body["clicker_pair"])) clickerPairReq = true;  // listen for another clicker
      if (body["clicker_forget"].is<int>()) clickerForgetReq = body["clicker_forget"].as<int>();  // remove one
      if (hasKey(body, "captive")) {  // open the app by itself when a phone joins (applies at once)
        meta["captive"] = pyval::truthy(body["captive"]);
        saveMeta();
        settingsChanged();
      }
    } else if (path == "/api/wifi") {
      string ssid = pyval::strip(hasKey(body, "ssid") ? pyval::str(body["ssid"]) : "");
      if (!ssid.empty()) {
        string password = pyval::truthy(body["password"]) ? pyval::str(body["password"]) : "";
        if (password.empty() && !pyval::truthy(body["open"])) {
          // An empty box keeps the saved password of the same network (the page never shows it, so
          // saving again used to wipe it). {"open": true} is a network without one.
          JsonDocument saved;
          readJson(p("wifi.json"), saved);
          if (saved["ssid"].is<const char *>() && ssid == saved["ssid"].as<const char *>())
            password = pyval::truthy(saved["password"]) ? pyval::str(saved["password"]) : "";
        }
        JsonDocument w;
        w["ssid"] = ssid;
        w["password"] = password;
        write(p("wifi.json"), w);
      } else {
        removeFile(p("wifi.json"));
      }
      auto b = jsonBody();
      b->doc["ok"] = true;
      b->doc["saved"] = writable;
      json(std::move(b));
      return {};
    } else if (path == "/api/roster") {
      // {"add": "NAME"} and/or {"remove": "NAME"} on the remembered player names
      if (hasKey(body, "add")) {
        auto perr = sports::playerError(body["add"]);
        if (perr) return {400, *perr};
        remember({body["add"].as<const char *>()});
      }
      if (hasKey(body, "remove")) forget(pyval::str(body["remove"]));
      auto b = jsonBody();
      JsonArray a = b->doc["names"].to<JsonArray>();
      for (auto &n : roster) a.add(n);
      json(std::move(b));
      return {};
    } else if (path == "/api/reboot") {
      flush();
      if (rebootFn) rebootFn();
      auto b = jsonBody();
      b->doc["ok"] = true;
      json(std::move(b));
      return {};
    } else {
      return {404, "not found"};
    }
    auto b = jsonBody();
    buildState(b->doc.to<JsonObject>());
    json(std::move(b));
    return {};
  }

  if (method == "GET" && path == "/api/roster") {
    auto b = jsonBody();
    JsonArray a = b->doc["names"].to<JsonArray>();
    for (auto &n : roster) a.add(n);
    json(std::move(b));
    return {};
  }
  if (method == "GET" && path == "/api/history") {
    reply.ctype = "application/json";
    reply.body = std::make_unique<HistoryBody>(*this);
    return {};
  }
  if (path.rfind("/api/history/", 0) == 0) {
    string num = path.substr(13);
    string stripped = pyval::strip(num);
    if (stripped.empty() || stripped.find_first_not_of("0123456789+-") != string::npos) return {404, "not found"};
    long gid = atol(stripped.c_str());
    if (method == "GET") {
      if (!fs.exists(gamePath(gid))) return {404, "game not found"};
      reply.ctype = "application/json";
      reply.body = std::make_unique<FileBody>(fs, gamePath(gid));  // sent in pieces, as saved
      return {};
    }
    if (method == "DELETE") {
      deleteRecord(gid);
      auto b = jsonBody();
      b->doc["ok"] = true;
      json(std::move(b));
      return {};
    }
  }
  if (method == "GET" && path == "/api/info") {
    JsonDocument w;
    readJson(p("wifi.json"), w);
    auto b = jsonBody();
    b->doc["storage"] = writable;
    b->doc["synced"] = synced;
    b->doc["wifi_ssid"] = w["ssid"].is<const char *>() ? w["ssid"].as<const char *>() : "";
    if (netInfo) netInfo(b->doc.as<JsonObject>());
    json(std::move(b));
    return {};
  }
  return {404, "not found"};
}

}  // namespace app
