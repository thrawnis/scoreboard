// The Bluetooth LE clicker (a camera remote such as the "AB Shutter3", or any small Bluetooth keyboard).
//
// The board pairs with the first such device it hears and remembers its address (/data/clicker.json),
// so it reconnects to the same clicker after it sleeps or the board restarts. The library doesn't notice a
// BLE link dropping, so the board follows the disconnect event itself.
//
// The AB Shutter3's two buttons send the same key, so presses are told apart by pattern: a single press,
// a double press (two within DOUBLE_MS) and a long press (held LONG_MS). Each does what Settings says
// (App::clickerAction), through the same actions as the /api/w/ shortcuts.
#pragma once

#include <stdint.h>

#include <functional>
#include <string>

class Clicker {
 public:
  static const unsigned long DOUBLE_MS = 400, LONG_MS = 700;
  // `act` is called with "single", "double" or "long"
  void begin(std::function<void(const char *)> act, std::function<void(bool, const std::string &)> status);
  void loop();    // call from the main loop: turns presses into patterns
  void btLoop();  // call from the second core's loop: connects (the library's connect waits)
  bool connected() const { return linkUp; }
  void forget();  // pair with the next clicker found instead

  // (the Bluetooth callbacks)
  void pressed(unsigned long now);
  void released(unsigned long now);
  void linkLost();
  void linkMade();
  void seen(const uint8_t *addr, int type, const char *name);

 private:
  std::function<void(const char *)> act;
  std::function<void(bool, const std::string &)> status;
  volatile bool linkUp = false, known = false, seenOne = false, statusDue = false, leConnected = false;
  bool reported = false;
  uint8_t addr[6] = {0};
  int addrType = 0;
  std::string name;
  unsigned long lastTry = 0, stateAt = 0;
  volatile unsigned long downSince = 0;  // when the clicker was last lost (0: since start-up)
  enum { IDLE, SCANNING, CONNECTING } state = IDLE;
  void connectStep();
  // press pattern
  volatile bool down = false, longSent = false;
  volatile int presses = 0;
  volatile unsigned long downAt = 0, upAt = 0;
  void load();
  void save();
};
