// The C++ scoreboard app (app.cpp, sports.cpp) on the computer, for tests: reads one request per line on
// stdin (JSON), prints one reply per line. The clock is set by each line, so a test can run the Python
// and the C++ app through exactly the same moments.
//   {"op": "init", "dir": "...", "t": WALL, "m": MONO}
//   {"op": "req", "method": "POST", "path": "/api/rally", "query": {...}, "body": "raw text", "t": .., "m": ..}
//   {"op": "tick", "t": .., "m": ..}        {"op": "watch"}        {"op": "press", "p": "single"}
// Reply: {"code": 200, "ctype": "...", "text": "the reply's body"}
#include "../scoreboard/json.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "../scoreboard/app.h"
#include "../scoreboard/display.h"

namespace fsys = std::filesystem;

struct HostFs : app::Fs {
  bool exists(const std::string &p) override { return fsys::exists(p); }
  bool readAll(const std::string &p, std::string &out) override {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
  }
  bool parseJson(const std::string &p, JsonDocument &doc) override {
    std::string text;
    if (!readAll(p, text)) return false;
    return !deserializeJson(doc, text);
  }
  bool writeJson(const std::string &p, const JsonDocument &doc) override {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    serializeJson(doc, f);
    return (bool)f;
  }
  bool remove(const std::string &p) override {
    std::error_code ec;
    return fsys::remove(p, ec);
  }
  bool rename(const std::string &a, const std::string &b) override {
    std::error_code ec;
    fsys::rename(a, b, ec);
    return !ec;
  }
  bool mkdir(const std::string &p) override {
    std::error_code ec;
    return fsys::create_directory(p, ec);
  }
  std::vector<std::string> list(const std::string &dir) override {
    std::vector<std::string> out;
    std::error_code ec;
    for (auto &e : fsys::directory_iterator(dir, ec)) out.push_back(e.path().filename().string());
    return out;
  }
  void streamFile(const std::string &p, app::Sink &sink) override {
    std::ifstream f(p, std::ios::binary);
    char buf[512];
    while (f) {
      f.read(buf, sizeof(buf));
      if (f.gcount() > 0) sink.write(buf, (size_t)f.gcount());
    }
  }
};

int main() {
  HostFs fs;
  double wall = 0, mono = 0;
  std::unique_ptr<app::App> a;
  std::string line;
  while (std::getline(std::cin, line)) {
    JsonDocument in;
    if (deserializeJson(in, line)) {
      std::cout << "{\"error\":\"bad input line\"}" << std::endl;
      continue;
    }
    if (!in["t"].isNull()) wall = in["t"].as<double>();
    if (!in["m"].isNull()) mono = in["m"].as<double>();
    std::string op = in["op"] | "";
    JsonDocument out;
    if (op == "init") {
      a = std::make_unique<app::App>(
          fs, in["dir"].as<std::string>(), [&] { return wall; }, [&] { return mono; });
      out["ok"] = true;
    } else if (op == "req") {
      app::Reply r = a->handle(in["method"].as<std::string>(), in["path"].as<std::string>(),
                               in["query"].as<JsonObjectConst>(), in["body"] | std::string(""));
      out["code"] = r.code;
      out["ctype"] = r.ctype;
      out["text"] = r.text();
    } else if (op == "tick") {
      a->tick();
      out["ok"] = true;
    } else if (op == "watch") {
      out["text"] = a->watchText();
    } else if (op == "frame") {  // the LEDs at this moment: 64 rows of RGB565 (hex), frame-buffer order
      static Display disp;
      static Canvas cv;
      NetInfo net;
      net.mode = in["mode"] | "ap";
      net.ap_ssid = "scoreboard";  // as the board's own network (scoreboard.ino)
      net.ap_password = "scoreboard";
      net.ssid = "Home";
      net.ip = in["ip"] | "192.168.4.1";
      disp.render(*a, net, mono, cv);
      JsonArray rows = out["rows"].to<JsonArray>();
      for (int y = 0; y < 64; y++) {
        char hex[64 * 4 + 1];
        for (int x = 0; x < 64; x++) snprintf(hex + x * 4, 5, "%04x", cv.px[y * 64 + x]);
        rows.add(std::string(hex));
      }
      out["turn"] = disp.startTurn;
    } else if (op == "press") {  // a clicker press: {"op": "press", "p": "single" | "double" | "long"}
      a->clickerPress((in["p"] | std::string("single")).c_str());
      out["setup"] = a->clickerSetup();
      out["note"] = a->note.top;
    } else if (op == "setup") {
      out["setup"] = a->clickerSetup();
    } else if (op == "celebrate") {
      out["n"] = a->celebrate.n;
      out["tm"] = a->celebrate.tm;
      out["level"] = a->celebrate.level;
      out["text"] = a->celebrate.text;
    }
    serializeJson(out, std::cout);
    std::cout << std::endl;
  }
  return 0;
}
