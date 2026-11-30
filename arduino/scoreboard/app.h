// Scoreboard application: match state, game history storage and the HTTP API. A C++ port of scoreapp.py
// (the CircuitPython version) with the same files on flash and the same API, so the web app is unchanged
// and a board's saved games carry over. Plain C++ and ArduinoJson only: storage, the clock and network
// details come in through small interfaces, so the same code runs on the computer for tests.
//
// Files under the data directory (as before):
//   current.json      match in progress (Match.d)
//   games/g<id>.json  full game record with its change history
//   games/s<id>.json  that game's summary, for the history list (only the ids are kept in RAM)
//   meta.json         id counter and board settings
//   roster.json       remembered player names, most recently used first
//   wifi.json         Wi-Fi network to join
#pragma once

#include "json.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "sports.h"

namespace app {

using std::string;

// Where replies go, piece by piece (the web server's chunked reply, or a string in tests).
struct Sink {
  virtual ~Sink() {}
  virtual void write(const char *data, size_t len) = 0;
};

// Files: LittleFS on the board, the computer's disk in tests.
struct Fs {
  virtual ~Fs() {}
  virtual bool exists(const string &path) = 0;
  virtual bool readAll(const string &path, string &out) = 0;
  virtual bool parseJson(const string &path, JsonDocument &doc) = 0;  // straight from the file
  virtual bool writeJson(const string &path, const JsonDocument &doc) = 0;  // streamed into the file
  virtual bool remove(const string &path) = 0;
  virtual bool rename(const string &from, const string &to) = 0;
  virtual bool mkdir(const string &path) = 0;
  virtual std::vector<string> list(const string &dir) = 0;  // file names
  virtual void streamFile(const string &path, Sink &sink) = 0;  // in pieces of about 512 bytes
};

struct Body {
  virtual ~Body() {}
  virtual void emit(Sink &sink) = 0;
};

struct Reply {
  int code = 200;
  string ctype = "application/json";
  std::unique_ptr<Body> body;
  string text() const;  // the whole reply (tests, the serial console)
};

struct Celebrate {
  int n = 0;  // counts scoring events; the display plays each new one once
  int tm = -1;
  string level, text;  // "point", "game", "unit", "match" or "serve"
};

struct Alert {
  bool on = false;
  string k;  // "switch"
  double until = 0;
};

class App {
 public:
  static const int HISTORY_MAX = 20, ROSTER_MAX = 30;
  static constexpr double SAVE_DELAY = 2;

  App(Fs &fs, const string &dataDir, std::function<double()> clock, std::function<double()> monotonic,
      std::function<void(double)> setClock = nullptr, std::function<void(JsonObject)> netInfo = nullptr,
      std::function<void()> reboot = nullptr);

  Reply handle(const string &method, const string &path, JsonObjectConst query, const string &rawBody);
  void tick();
  void flush();
  string watchText();

  // for the display and the clicker
  long version = 1;
  Celebrate celebrate;
  Alert alert;
  std::unique_ptr<sports::Match> match;
  JsonDocument meta;
  bool writable = true, synced = false;
  std::function<double()> clock;
  string dir;
  int remoteTeam();
  // The Bluetooth clickers (the sketch sets these from clicker.h; the state shows them): how many are
  // connected, the paired ones, and whether the board is listening for another one
  struct ClickerInfo {
    int id;  // its slot (what {"clicker_forget": id} removes)
    string name;
    bool up;
  };
  std::vector<ClickerInfo> clickers;
  int clickerCount = 0;
  bool clickerPairing = false;
  // Requests from Settings ({"clicker_pair": true}, {"clicker_forget": id}) for the main loop to carry out
  bool clickerPairReq = false;
  int clickerForgetReq = -1;
  string clickerAction(const char *pattern);  // what "single", "double" or "long" does (fixed)
  string clickerEndpoint(const string &action);  // the /api/w/ action for it now ("serving" -> "a" or "b")
  // A clicker press (other than undo) once a game is over: the next game, or once the match is over, a new
  // match with the same sport, settings and players (changing them is in the web app). True if it did.
  // What clickerContinue() did, for the board to say: "REMATCH", "GAME 2"..., or "" (nothing)
  string clickerContinue();
  // A short full-screen note on the board (the clicker's undo, rematch, next game), and "something
  // happened" for the idle dimming (a clicker press). Neither is part of the API (C++ version only).
  struct Note {
    int n = 0;
    string top, bottom;
  } note;
  int poke = 0;
  void boardNote(const string &top, const string &bottom = "") {
    note.n++;
    note.top = top;
    note.bottom = bottom;
  }
  // Open the app by itself when a phone joins the board's own Wi-Fi (a captive portal): on unless turned off
  bool captive() { return meta["captive"].isNull() ? true : meta["captive"].as<bool>(); }

  Fs &fs;
  std::vector<long> ids;  // saved games, newest first
  std::vector<string> roster;
  void buildState(JsonObject out);

 private:
  std::function<double()> mono;
  std::function<void(double)> setClock;
  std::function<void(JsonObject)> netInfo;
  std::function<void()> rebootFn;
  double saveDue = -1, rebootDue = -1;
  std::vector<long> unsyncedIds;

  string p(const string &name) const { return dir + "/" + name; }
  string gamePath(long gid) const;
  string summaryPath(long gid) const;
  bool readJson(const string &path, JsonDocument &doc);
  void write(const string &path, const JsonDocument &doc);
  void removeFile(const string &path);
  void saveMeta();
  std::vector<long> loadHistory();
  static void summary(JsonObjectConst rec, JsonObject out);
  void saveRecord(const char *status);
  void trimHistory();
  void deleteRecord(long gid);
  void seedRoster();
  void remember(const std::vector<string> &names);
  void forget(const string &name);
  void saveRoster();
  long newId();
  void changed(bool saveNow = false);
  void settingsChanged() { version++; }
  void syncTime(JsonVariantConst now);
  void shiftRecords(double delta);

  struct Err {
    int code = 0;  // 0: no error
    string msg;
  };
  Err needMatch();
  Err team(JsonObjectConst body, int &out);
  Err event(JsonDocument &e);
  void abandon();
  Err newMatch(JsonObjectConst body);
  Err nextGame();
  Err route(const string &method, const string &path, JsonObjectConst body, JsonObjectConst query, Reply &reply);
  Reply error(int code, const string &msg);
  friend struct HistoryBody;
};

// Team colours: the palette (colors.py)
bool colorValid(JsonVariantConst v);
void colorsEffective(JsonVariantConst raw, JsonArray out);
uint32_t colorAt(JsonVariantConst raw, int team);

}  // namespace app
