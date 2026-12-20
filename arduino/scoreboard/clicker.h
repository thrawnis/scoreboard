// Bluetooth LE clickers (camera remotes such as the "AB Shutter3", or any small Bluetooth keyboard): up to
// MAX connected at once, all doing the same thing.
//
// The board remembers each clicker's address (/data/clicker.json) and hands the list to the Bluetooth
// chip, which connects any of them as soon as it wakes up and advertises (BTstack's "auto connection",
// a whitelist). With no clicker known it pairs with the first device it hears that advertises the HID
// service; more are added with pair() (Settings > "Add a clicker"), which listens for PAIR_MS.
//
// The core's HID library handles one device, so this talks to BTstack directly: pairing (Just Works),
// then BTstack's HID-over-GATT client per connection, reports parsed with its HID parser. The core's
// Bluetooth library is rebuilt with room for MAX devices (arduino/tools/btstack_pools.py).
//
// The AB Shutter3's two buttons send the same key, so presses are told apart by pattern, per clicker: a
// single press, a double press (two within DOUBLE_MS) and a long press (held LONG_MS): a point for the
// serving team, for the receiving team, and undo (App::clickerAction, fixed), through the /api/w/ actions.
#pragma once

#include <stdint.h>

#include <functional>
#include <string>

class Clicker {
 public:
  static const int MAX = 4;
  static const unsigned long DOUBLE_MS = 400, LONG_MS = 700, PAIR_MS = 60000, NEW_MS = 30000;
  // `act` is called with "single", "double" or "long"; `status` with how many are connected and their
  // names (", " between them)
  void begin(std::function<void(const char *)> act, std::function<void(int, const std::string &)> status);
  void loop();  // call from the main loop: pairing, press patterns, status
  int connected() const;
  int known() const;
  bool pairing() const { return pairUntil != 0; }
  void pair();    // listen for another clicker for PAIR_MS
  void forget();       // forget every clicker (the next one heard is paired)
  void forget(int i);  // forget the clicker in slot i

  // (the Bluetooth callbacks; `i` is the clicker's slot)
  struct Remote {
    bool used = false;
    uint8_t addr[6] = {0};
    int type = 0;
    std::string name;
    volatile uint16_t handle = 0xFFFF;  // the LE connection, or invalid
    volatile uint16_t cid = 0;          // BTstack's HID client for it (0: none yet)
    volatile bool up = false;           // its HID reports are coming in
    bool saved = false;
    unsigned long addedAt = 0;  // a new one: dropped if it doesn't connect within NEW_MS
    volatile unsigned long linkedAt = 0;  // when its link came up (0: not waiting for its HID service)
    // press pattern
    volatile bool down = false, longSent = false;
    bool singleSent = false;  // the first press of a possible double has been acted on already
    volatile int presses = 0;
    volatile unsigned long downAt = 0, upAt = 0;
  } remotes[MAX];
  void seen(const uint8_t *addr, int type, const char *name);
  void pressed(int i, unsigned long now);
  void released(int i, unsigned long now);
  volatile bool statusDue = false;
  volatile bool rewatch = false;  // a connection came or went: restart connecting to the missing clickers

 private:
  std::function<void(const char *)> act;
  std::function<void(int, const std::string &)> status;
  bool ready = false, scanning = false;
  unsigned long pairUntil = 0, scanAt = 0;
  volatile bool newOne = false;  // seen() added a clicker: start connecting to it, save it
  int reported = -1;
  void watch(int i);  // hand a clicker to the chip's auto connection
  void scanStep();
  void load();
  void save();
};
