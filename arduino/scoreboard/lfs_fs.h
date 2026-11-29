// The app's file storage on the board: LittleFS in the Pico's flash (the 1 MB set aside by the build's
// "Flash Size" option). Replies and saves go through it in pieces (app.h's Fs).
#pragma once

#include <LittleFS.h>

#include "app.h"

struct FileWriter {  // ArduinoJson writes through this into a file
  File &f;
  size_t write(uint8_t c) { return f.write(c); }
  size_t write(const uint8_t *s, size_t n) { return f.write(s, n); }
};

struct LfsFs : app::Fs {
  bool exists(const std::string &p) override { return LittleFS.exists(p.c_str()); }
  bool readAll(const std::string &p, std::string &out) override {
    File f = LittleFS.open(p.c_str(), "r");
    if (!f) return false;
    out.clear();
    char buf[256];
    int n;
    while ((n = f.read((uint8_t *)buf, sizeof(buf))) > 0) out.append(buf, n);
    f.close();
    return true;
  }
  bool parseJson(const std::string &p, JsonDocument &doc) override {
    File f = LittleFS.open(p.c_str(), "r");
    if (!f) return false;
    DeserializationError e = deserializeJson(doc, f);  // straight from the file
    f.close();
    return !e;
  }
  bool writeJson(const std::string &p, const JsonDocument &doc) override {
    File f = LittleFS.open(p.c_str(), "w");
    if (!f) return false;
    FileWriter w{f};
    size_t n = serializeJson(doc, w);
    f.close();
    return n > 0;
  }
  bool remove(const std::string &p) override { return LittleFS.remove(p.c_str()); }
  bool rename(const std::string &a, const std::string &b) override { return LittleFS.rename(a.c_str(), b.c_str()); }
  bool mkdir(const std::string &p) override { return LittleFS.mkdir(p.c_str()); }
  std::vector<std::string> list(const std::string &dir) override {
    std::vector<std::string> out;
    Dir d = LittleFS.openDir(dir.c_str());
    while (d.next()) out.push_back(d.fileName().c_str());
    return out;
  }
  void streamFile(const std::string &p, app::Sink &sink) override {
    File f = LittleFS.open(p.c_str(), "r");
    if (!f) return;
    char buf[512];
    int n;
    while ((n = f.read((uint8_t *)buf, sizeof(buf))) > 0) sink.write(buf, n);
    f.close();
  }
};
