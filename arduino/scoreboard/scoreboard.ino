// Scoreboard: Raspberry Pi Pico 2 W + Seengreat RGB matrix adapter + two 64x32 HUB75 panels stacked into
// 64x64. The Arduino version: the same web app and API as the CircuitPython one, plus a Bluetooth clicker.
//
//   core 0: Wi-Fi, the web server, the app (app.cpp), drawing (display.cpp), the serial console
//   core 1: the panels' refresh interrupt (Adafruit Protomatter), and connecting the clicker
//
// Build: board "Raspberry Pi Pico 2W", IP/Bluetooth stack "IPv4 + Bluetooth", Flash Size "4MB (Sketch: 3MB,
// FS: 1MB)", CPU Speed 150 MHz. (Not faster: at 200 MHz the panel driver clocks data out faster than
// these panels take it, which shows as static.) Generated files (fonts.h, www.h, src/hidm): arduino/tools/*.py.

#include <DNSServer.h>
#include <LEAmDNS.h>
#include <LittleFS.h>
#include <WebServer.h>
#include <WiFi.h>
#include <pico/multicore.h>

#include "app.h"
#include "clicker.h"
#include "display.h"
#include "json.h"
#include "lfs_fs.h"
#include "src/protomatter/Adafruit_Protomatter.h"  // a copy with its refresh interrupt in RAM
#include "www.h"

// Seengreat RGB Matrix Adapter V3.9 and later: RGB GP2-GP7, address GP8-GP11, clock 13, latch 14, OE 15
static uint8_t RGB_PINS[] = {2, 3, 4, 5, 6, 7};
static uint8_t ADDR_PINS[] = {8, 9, 10, 11};
static const char *AP_SSID = "Scoreboard", *AP_PASSWORD = "pickleball";

static Adafruit_Protomatter *matrix = nullptr;
static volatile bool configReady = false, panelsReady = false, serpentine = true;
static volatile int panelStatus = -1;

static LfsFs flashFs;  // ("fs" is the core's namespace)
static app::App *theApp = nullptr;
static Display display;
static Canvas canvas;
static NetInfo net;
static Clicker clicker;
static WebServer server(80);

// ---------------------------------------------------------------- time

// No battery clock: the wall clock starts at 2000-01-01 (as CircuitPython's) until a phone sets it.
static double wallBase = 946684800.0;
static double monotonic() { return millis() / 1000.0; }
static double wallNow() { return wallBase + monotonic(); }
static void setWall(double t) { wallBase = t - monotonic(); }

// ---------------------------------------------------------------- panels (core 1)
//
// Core 1 only refreshes the panels, from an interrupt whose code is in RAM (src/protomatter). It is
// started with the SDK's multicore_launch_core1(), not Arduino's setup1()/loop1(): with those, every
// flash write (saving a game) stops core 1, interrupts and all, and the refresh stopped mid-row: a flash
// on the panels after each point. Launched this way the Arduino core doesn't stop it, and it never
// touches flash: after starting the panels it waits in RAM.

// noinline: inlined into core1Main() (in flash) it would wait in flash, and a save then stalled both
// cores until the watchdog restarted the board.
static void __attribute__((noinline)) __not_in_flash_func(core1Idle)() {
  while (true) __wfi();  // the refresh interrupt wakes it; nothing else to do
}

static void core1Main() {
  // Started from this core, the refresh interrupt runs here, where Wi-Fi and Bluetooth (core 0) can't
  // hold it up. Two panels chained, the second upside down (tile -2).
  matrix = new Adafruit_Protomatter(64, 5, 1, RGB_PINS, 4, ADDR_PINS, 13, 14, 15, true, serpentine ? -2 : 2);
  panelStatus = (int)matrix->begin();
  panelsReady = true;
  core1Idle();
}

static uint16_t shown[64 * 64];
static bool shownOnce = false;

static void showCanvas() {
  // Only a frame that changed goes to the panels: show() re-encodes the whole frame for them.
  if (!panelsReady || (shownOnce && !memcmp(shown, canvas.px, sizeof(shown)))) return;
  memcpy(shown, canvas.px, sizeof(shown));
  shownOnce = true;
  memcpy(matrix->getBuffer(), canvas.px, sizeof(canvas.px));
  matrix->show();
}

// ---------------------------------------------------------------- web server

struct ChunkSink : app::Sink {
  void write(const char *data, size_t len) override { server.sendContent(data, len); }
};

// ---------------------------------------------------------------- captive portal
//
// On the board's own network (and unless turned off in Settings): every name a phone looks up gets the
// board's address, and a request for any name but the board's is redirected to the scoreboard. A phone
// checks for internet as it joins (Apple: captive.apple.com, Android: connectivitycheck.gstatic.com), gets
// the redirect, takes the network for a sign-in page and opens it: the app, at once (iPhone), or from a
// "Sign in to network" notification (most Android phones).

static DNSServer dns;
static bool dnsOn = false;

static void captiveLoop() {
  bool want = theApp->captive() && net.mode == "ap";
  if (want && !dnsOn) {
    dnsOn = dns.start(53, "*", WiFi.softAPIP());
  } else if (!want && dnsOn) {
    dns.stop();
    dnsOn = false;
  }
  if (dnsOn) dns.processNextRequest();
}

// What the phone's sign-in window shows: a link and the address to open the scoreboard in the phone's own
// browser (the sign-in window is a small browser of its own: it forgets settings, closes when you switch
// apps, and on iPhone kept scrolling to text boxes). On iPhone a link there can't open Safari, so the
// page also says how to get there.
static const char WELCOME[] = R"(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1"><title>Scoreboard</title><style>
body{font:17px/1.4 -apple-system,system-ui,sans-serif;margin:0;padding:24px 20px;background:#0b0f14;color:#f3f4f6;text-align:center}
h1{font-size:22px;margin:4px 0 18px}.url{font:700 28px ui-monospace,Menlo,monospace;margin:6px 0 14px;user-select:all}
a.go{display:block;background:#f3f4f6;color:#0b0f14;border-radius:14px;padding:15px;font-weight:700;text-decoration:none;margin:10px 0}
button{font:inherit;border:0;border-radius:12px;padding:10px 16px;background:#243040;color:#f3f4f6}
p{color:#9aa4b2;font-size:15px}.here{color:#9aa4b2;font-size:14px}</style></head><body>
<h1>Scoreboard</h1><p>You're connected. Open the scoreboard in your browser at</p>
<div class="url" id="u">http://%IP%</div><button onclick="navigator.clipboard&&navigator.clipboard.writeText('http://%IP%');this.textContent='Copied'">Copy</button>
%OPEN%<a class="go" href="http://%IP%/portal-done">Continue</a>
<p>Then open %BROWSER% and go to <b>%IP%</b>. (Add it to your Home Screen once and it opens like an app.)</p>
<p><a class="here" href="http://%IP%/">or use the scoreboard here instead</a></p></body></html>)";

// After Continue: the phone's internet check is answered "online", so the sign-in window offers Done and
// closes, and the phone stays on the network without a "no internet" warning.
static const char DONE_PAGE[] = R"(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1"><title>Scoreboard</title><style>
body{font:17px/1.4 -apple-system,system-ui,sans-serif;margin:0;padding:24px 20px;background:#0b0f14;color:#f3f4f6;text-align:center}
.url{font:700 28px ui-monospace,Menlo,monospace;margin:10px 0;user-select:all}p{color:#9aa4b2}</style></head><body>
<h1>All set</h1><p>Tap <b>Done</b> at the top, then open %BROWSER% and go to</p><div class="url">http://%IP%</div></body></html>)";

static IPAddress accepted[16];  // phones that tapped Continue (until the board restarts)
static int acceptedCount = 0;

static bool isAccepted(const IPAddress &ip) {
  for (int i = 0; i < acceptedCount; i++)
    if (accepted[i] == ip) return true;
  return false;
}

static bool isIphone() {
  String ua = server.header("User-Agent");
  return ua.indexOf("iPhone") >= 0 || ua.indexOf("iPad") >= 0 || ua.indexOf("CaptiveNetworkSupport") >= 0;
}

static String portalPage(const char *tmpl) {
  String page = tmpl;
  bool apple = isIphone();
  // A link out of the sign-in window works on most Android phones; an iPhone's never opens Safari.
  page.replace("%OPEN%", apple ? "" : "<a class=\"go\" href=\"http://%IP%/\" target=\"_blank\">Open in your browser</a>");
  page.replace("%BROWSER%", apple ? "Safari" : "your browser");
  page.replace("%IP%", net.ip.c_str());
  return page;
}

static bool redirectedToPortal() {
  if (!dnsOn) return false;
  String host = server.hostHeader();
  int colon = host.indexOf(':');
  if (colon >= 0) host = host.substring(0, colon);
  host.toLowerCase();
  if (host.isEmpty() || host == net.ip.c_str() || host == "scoreboard.local" || host == "scoreboard") return false;
  server.sendHeader("Cache-Control", "no-store");
  if (isAccepted(server.client().remoteIP())) {
    // This phone tapped Continue: answer its internet checks "online" (Apple's page says Success, Android's
    // check wants 204), so its sign-in window closes and the network counts as connected.
    String uri = server.uri();
    if (uri.indexOf("generate_204") >= 0 || uri.indexOf("gen_204") >= 0) {
      server.send(204, "text/plain", "");
    } else {
      server.send(200, "text/html", "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>");
    }
    return true;
  }
  // Any other site (the phone's internet check included): the welcome page. Not "Success", not 204, so the
  // phone takes the network for a sign-in page and shows this.
  server.send(200, "text/html", portalPage(WELCOME));
  return true;
}

static bool portalDone() {
  if (server.uri() != "/portal-done") return false;
  IPAddress ip = server.client().remoteIP();
  if (!isAccepted(ip)) {
    if (acceptedCount < 16)
      accepted[acceptedCount++] = ip;
    else
      accepted[15] = ip;
  }
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "text/html", portalPage(DONE_PAGE));
  return true;
}

static void handleRequest() {
  if (redirectedToPortal() || portalDone()) return;
  String uri = server.uri();
  if (uri.startsWith("/api/")) {
    HTTPMethod m = server.method();
    const char *method = m == HTTP_GET ? "GET" : m == HTTP_POST ? "POST" : m == HTTP_DELETE ? "DELETE" : "OTHER";
    JsonDocument query;
    query.to<JsonObject>();
    for (int i = 0; i < server.args(); i++)
      if (server.argName(i) != "plain") query[server.argName(i).c_str()] = server.arg(i).c_str();
    std::string body = server.hasArg("plain") ? server.arg("plain").c_str() : "";
    app::Reply r = theApp->handle(method, uri.c_str(), query.as<JsonObjectConst>(), body);
    // Sent in pieces (chunked): no reply is ever built whole in RAM
    server.sendHeader("Cache-Control", "no-store");
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(r.code, r.ctype.c_str(), "");
    ChunkSink sink;
    if (r.body) r.body->emit(sink);
    server.sendContent("");
    return;
  }
  for (const WwwFile &f : WWW_FILES)
    if (uri == f.path) {
      server.send(200, f.type, f.data, f.size);
      return;
    }
  server.send(404, "text/plain", "not found");
}

// ---------------------------------------------------------------- Wi-Fi

static void startNetwork() {
  JsonDocument w;
  File f = LittleFS.open("/data/wifi.json", "r");
  if (f) {
    deserializeJson(w, f);
    f.close();
  }
  std::string ssid = w["ssid"] | "", password = w["password"] | "";
  if (!ssid.empty()) {
    Serial.printf("joining Wi-Fi %s\n", ssid.c_str());
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid.c_str(), password.empty() ? nullptr : password.c_str());
    unsigned long t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) {
      delay(100);
      rp2040.wdt_reset();
    }
    if (WiFi.status() == WL_CONNECTED) {
      net.mode = "station";
      net.ssid = ssid;
      net.ip = WiFi.localIP().toString().c_str();
    } else {
      Serial.printf("couldn't join %s\n", ssid.c_str());
    }
  }
  if (net.mode != "station") {
    WiFi.disconnect();
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASSWORD);
    net.mode = "ap";
    net.ap_ssid = AP_SSID;
    net.ap_password = AP_PASSWORD;
    net.ip = WiFi.softAPIP().toString().c_str();
  }
  if (MDNS.begin("scoreboard")) {
    MDNS.addService("http", "tcp", 80);
    net.host = "scoreboard.local";
  }
  Serial.printf("network: %s %s %s\n", net.mode.c_str(), net.ip.c_str(), net.host.c_str());
}

static void netInfo(JsonObject out) {
  out["mode"] = net.mode;
  out["ip"] = net.ip;
  out["host"] = net.host;
  out["ssid"] = net.ssid;
  out["ap_ssid"] = net.ap_ssid;
  out["ap_password"] = net.ap_password;
}

// ---------------------------------------------------------------- serial console

static const char *HELP =
    "Commands:\n"
    "  status               score, network, clicker, free RAM\n"
    "  a | b                team A / B won the rally\n"
    "  point | loss         the remote's team / the other team won the rally\n"
    "  u                    undo\n"
    "  api METHOD PATH [JSON]   call the web API, e.g. api GET /api/state\n"
    "  snap                 dump the frame buffer (RGB565 hex rows)\n"
    "  fill RRGGBB [secs]   one colour on every LED, default 15 s\n"
    "  pair                 listen for another clicker (up to 4) for a minute\n"
    "  forget               forget every clicker (the next one heard is paired)\n"
    "  press P              act as a clicker press: single, double or long\n"
    "  reboot | bootloader  restart (into the firmware-update drive)";

struct SerialSink : app::Sink {
  void write(const char *data, size_t len) override { Serial.write((const uint8_t *)data, len); }
};

static void apiPrint(const char *method, const std::string &path, const std::string &body) {
  JsonDocument q;
  q.to<JsonObject>();
  app::Reply r = theApp->handle(method, path, q.as<JsonObjectConst>(), body);
  Serial.printf("%d ", r.code);
  SerialSink s;
  if (r.body) r.body->emit(s);
  Serial.print("\r\n");
}

// A clicker press pattern ("single", "double", "long"): do what Settings says.
// The board says what happened when it isn't plain from the score: UNDO, REMATCH, GAME 2, NO MATCH.
static void clickerPress(const char *pattern) {
  theApp->poke++;  // wakes a board dimmed for being idle
  std::string action = theApp->clickerAction(pattern);
  if (action == "none") return;
  if (action != "undo") {
    std::string did = theApp->clickerContinue();  // game or match over: carry on
    if (!did.empty()) {
      theApp->boardNote(did);
      return;
    }
  }
  JsonDocument q;
  q.to<JsonObject>();
  app::Reply r = theApp->handle("POST", "/api/w/" + theApp->clickerEndpoint(action), q.as<JsonObjectConst>(), "");
  if (r.code == 200 && action == "undo")
    theApp->boardNote("UNDO");
  else if (r.code != 200 && !theApp->match)
    theApp->boardNote("NO", "MATCH");
}

static void command(String line) {
  line.trim();
  int sp = line.indexOf(' ');
  String cmd = sp < 0 ? line : line.substring(0, sp), arg = sp < 0 ? "" : line.substring(sp + 1);
  cmd.toLowerCase();
  if (cmd == "help" || cmd == "?") {
    Serial.println(HELP);
  } else if (cmd == "status") {
    static const char *REASONS[] = {"unknown", "power on", "reset pin", "software", "watchdog", "debugger",
                                    "glitch", "brownout"};
    int why = (int)rp2040.getResetReason();
    Serial.printf("%s\nnet %s %s %s  storage=%s  clicker=%s  free RAM %d  up %lus  last restart: %s  "
                  "panel frames %lu\n",
                  theApp->watchText().c_str(), net.mode.c_str(), net.ip.c_str(), net.host.c_str(),
                  theApp->writable ? "ok" : "read-only",
                  (std::to_string(clicker.connected()) + " of " + std::to_string(clicker.known()) + " connected" +
                   (clicker.pairing() ? ", pairing" : "")).c_str(),
                  rp2040.getFreeHeap(), millis() / 1000, why >= 0 && why < 8 ? REASONS[why] : "?",
                  panelsReady ? (unsigned long)matrix->getFrameCount() : 0UL);
  } else if (cmd == "a" || cmd == "b" || cmd == "point" || cmd == "loss" || cmd == "u") {
    apiPrint("POST", cmd == "u" ? "/api/w/undo" : ("/api/w/" + std::string(cmd.c_str())), "");
  } else if (cmd == "api") {
    int s1 = arg.indexOf(' ');
    if (s1 < 0) {
      Serial.println("usage: api METHOD PATH [JSON]");
      return;
    }
    String method = arg.substring(0, s1), rest = arg.substring(s1 + 1);
    int s2 = rest.indexOf(' ');
    String path = s2 < 0 ? rest : rest.substring(0, s2), body = s2 < 0 ? "" : rest.substring(s2 + 1);
    method.toUpperCase();
    apiPrint(method.c_str(), path.c_str(), body.c_str());
  } else if (cmd == "snap") {
    Serial.println("SNAP 64 64");
    for (int y = 0; y < 64; y++) {
      char row[64 * 4 + 1];
      for (int x = 0; x < 64; x++) {
        uint16_t v = canvas.px[y * 64 + x];
        snprintf(row + x * 4, 5, "%02x%02x", v & 0xFF, v >> 8);  // little-endian, as CircuitPython's snap
      }
      Serial.println(row);
    }
    Serial.println("END");
  } else if (cmd == "fill") {
    int s1 = arg.indexOf(' ');
    uint32_t rgb = strtoul((s1 < 0 ? arg : arg.substring(0, s1)).c_str(), nullptr, 16);
    double secs = s1 < 0 ? 15 : atof(arg.substring(s1 + 1).c_str());
    display.testFill(rgb, monotonic() + secs);
    Serial.println("OK showing the colour; the scoreboard returns afterwards");
  } else if (cmd == "press") {  // as a clicker press: press single|double|long
    clickerPress(arg.c_str());
    Serial.println("OK");
  } else if (cmd == "forget") {
    clicker.forget();
    Serial.println("OK: every clicker forgotten; the next one found will be paired");
  } else if (cmd == "pair") {
    clicker.pair();
    Serial.println("OK: listening for another clicker for a minute");
  } else if (cmd == "reboot") {
    theApp->flush();
    rp2040.reboot();
  } else if (cmd == "bootloader") {
    theApp->flush();
    rp2040.rebootToBootloader();
  } else if (cmd.length()) {
    Serial.println("ERR unknown command (try help)");
  }
}

static String lineBuf;

static void serialLoop() {
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\r' || ch == '\n') {
      if (lineBuf.length()) {
        Serial.print("\r\n");
        command(lineBuf);
        lineBuf = "";
      }
    } else if ((ch == 8 || ch == 127) && lineBuf.length()) {
      lineBuf.remove(lineBuf.length() - 1);
    } else if (ch >= ' ' && ch <= '~' && lineBuf.length() < 300) {
      lineBuf += ch;
    }
  }
}

// ---------------------------------------------------------------- start-up

void setup() {
  Serial.begin(115200);
  LittleFS.begin();
  JsonDocument meta;
  File f = LittleFS.open("/data/meta.json", "r");
  if (f) {
    deserializeJson(meta, f);
    f.close();
  }
  serpentine = meta["serpentine"].isNull() ? true : meta["serpentine"].as<bool>();
  display.pct = meta["brightness"].is<int>() ? std::max(5, std::min(100, meta["brightness"].as<int>())) : 100;
  configReady = true;
  multicore_launch_core1(core1Main);
  while (!panelsReady) delay(1);
  canvas.clear();
  display.message(canvas, "STARTING", "", "", "WI-FI...", 0xFFFFFF, 0xFFFFFF);
  showCanvas();
  rp2040.wdt_begin(8000);  // a hang restarts the board (the match is saved and resumes)

  theApp = new app::App(flashFs, "/data", wallNow, monotonic, setWall, netInfo, [] { rp2040.reboot(); });
  startNetwork();
  server.onNotFound(handleRequest);
  server.collectHeaders("User-Agent");  // the welcome page tells iPhones (no link out of its window) apart
  server.begin();
  clicker.begin(
      clickerPress,
      [](int n, const std::string &names) {  // how many are connected: shown as dots
        theApp->clickerCount = n;
        theApp->version++;
        Serial.printf("clickers connected: %d %s\n", n, names.c_str());
      });
  Serial.printf("panels: Protomatter status %d\r\n", panelStatus);
  Serial.println("Scoreboard ready. Type 'help'.");
}

static unsigned long lastFrame = 0;

void loop() {
  rp2040.wdt_reset();
  server.handleClient();
  MDNS.update();
  captiveLoop();
  serialLoop();
  theApp->tick();
  clicker.loop();
  // Settings' "Add a clicker" and "Forget clickers", and what the app shows of them
  if (theApp->clickerPairReq) {
    theApp->clickerPairReq = false;
    clicker.pair();
  }
  if (theApp->clickerForgetReq >= 0) {
    clicker.forget(theApp->clickerForgetReq);
    theApp->clickerForgetReq = -1;
  }
  {  // the paired clickers, for Settings
    std::vector<app::App::ClickerInfo> list;
    for (int i = 0; i < Clicker::MAX; i++) {
      const Clicker::Remote &r = clicker.remotes[i];
      if (r.used && r.saved) list.push_back({i, r.name, r.up});
    }
    bool same = list.size() == theApp->clickers.size() && theApp->clickerPairing == clicker.pairing();
    for (size_t i = 0; same && i < list.size(); i++)
      same = list[i].id == theApp->clickers[i].id && list[i].up == theApp->clickers[i].up &&
             list[i].name == theApp->clickers[i].name;
    if (!same) {
      theApp->clickers = list;
      theApp->clickerPairing = clicker.pairing();
      theApp->version++;
    }
  }
  if (millis() - lastFrame >= 33) {  // about 30 frames a second
    lastFrame = millis();
    display.render(*theApp, net, monotonic(), canvas);
    showCanvas();
  }
}
