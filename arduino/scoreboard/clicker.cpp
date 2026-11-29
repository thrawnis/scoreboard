// The Bluetooth clicker: see clicker.h. Connecting is done from the second core (Clicker::btLoop), as the
// library's connect waits up to 5 s; presses arrive from the Bluetooth stack and are turned into
// patterns in Clicker::loop on the main core.
#include "clicker.h"

#include <Arduino.h>
#include <LittleFS.h>
#include <btstack.h>

#include <BluetoothLock.h>

#include "json.h"
#include "src/hidm/BluetoothHIDMaster.h"

static BluetoothHIDMaster hid;
static Clicker *self = nullptr;
static btstack_packet_callback_registration_t hciReg;
static volatile bool btReady = false;

// ---------------------------------------------------------------- Bluetooth events (Bluetooth context)

static void onRaw(void *, uint16_t page, uint16_t usage, int32_t value) {
  // The AB Shutter3 sends a "consumer" report: usage 1 while a button is down, usage 0 when released.
  if (page != 0x0C || !self) return;
  if (usage && value)
    self->pressed(millis());
  else if (!usage)
    self->released(millis());
}
static void onKeyDown(void *, int) {
  if (self) self->pressed(millis());
}
static void onKeyUp(void *, int) {
  if (self) self->released(millis());
}

static void hciEvent(uint8_t type, uint16_t, uint8_t *packet, uint16_t) {
  if (type != HCI_EVENT_PACKET || !self) return;
  uint8_t ev = hci_event_packet_get_type(packet);
  if (ev == HCI_EVENT_DISCONNECTION_COMPLETE) {
    self->linkLost();  // the library keeps saying "connected" after a BLE link drops
    return;
  }
  if (ev == HCI_EVENT_LE_META && hci_event_le_meta_get_subevent_code(packet) == HCI_SUBEVENT_LE_CONNECTION_COMPLETE) {
    if (hci_subevent_le_connection_complete_get_status(packet) == ERROR_CODE_SUCCESS) self->linkMade();
    return;
  }
  if (ev != GAP_EVENT_ADVERTISING_REPORT) return;
  // A device advertising the HID service (keyboards, remotes): the clicker to pair with
  uint8_t len = gap_event_advertising_report_get_data_length(packet);
  const uint8_t *data = gap_event_advertising_report_get_data(packet);
  ad_context_t c;
  bool hidService = false;
  char name[32] = "";
  for (ad_iterator_init(&c, len, (uint8_t *)data); ad_iterator_has_more(&c); ad_iterator_next(&c)) {
    uint8_t t = ad_iterator_get_data_type(&c), n = ad_iterator_get_data_len(&c);
    const uint8_t *d = ad_iterator_get_data(&c);
    if (t == BLUETOOTH_DATA_TYPE_COMPLETE_LIST_OF_16_BIT_SERVICE_CLASS_UUIDS ||
        t == BLUETOOTH_DATA_TYPE_INCOMPLETE_LIST_OF_16_BIT_SERVICE_CLASS_UUIDS) {
      for (int i = 0; i + 1 < n; i += 2)
        if (little_endian_read_16(d, i) == 0x1812) hidService = true;
    }
    if ((t == BLUETOOTH_DATA_TYPE_COMPLETE_LOCAL_NAME || t == BLUETOOTH_DATA_TYPE_SHORTENED_LOCAL_NAME) &&
        n < sizeof(name)) {
      memcpy(name, d, n);
      name[n] = 0;
    }
  }
  if (hidService) {
    bd_addr_t a;
    gap_event_advertising_report_get_address(packet, a);
    self->seen(a, gap_event_advertising_report_get_address_type(packet), name);
  }
}

// ---------------------------------------------------------------- set-up

void Clicker::begin(std::function<void(const char *)> a, std::function<void(bool, const std::string &)> s) {
  act = a;
  status = s;
  self = this;
  load();
  hid.onRaw(onRaw);
  hid.onKeyDown(onKeyDown);
  hid.onKeyUp(onKeyUp);
  hid.begin(true);  // Bluetooth LE
  hciReg.callback = &hciEvent;
  hci_add_event_handler(&hciReg);
  btReady = true;
}

void Clicker::load() {
  File f = LittleFS.open("/data/clicker.json", "r");
  if (!f) return;
  JsonDocument d;
  if (!deserializeJson(d, f) && d["addr"].is<JsonArray>() && d["addr"].size() == 6) {
    for (int i = 0; i < 6; i++) addr[i] = d["addr"][i].as<int>();
    addrType = d["type"] | 0;
    name = d["name"] | "";
    known = true;
  }
  f.close();
}

void Clicker::save() {
  JsonDocument d;
  JsonArray a = d["addr"].to<JsonArray>();
  for (int i = 0; i < 6; i++) a.add(addr[i]);
  d["type"] = addrType;
  d["name"] = name;
  File f = LittleFS.open("/data/clicker.json", "w");
  if (!f) return;
  serializeJson(d, f);
  f.close();
}

void Clicker::forget() {
  known = false;
  seenOne = false;
  LittleFS.remove("/data/clicker.json");
}

// ---------------------------------------------------------------- connecting (second core)

void Clicker::seen(const uint8_t *a, int type, const char *n) {
  if (known || seenOne) return;  // paired already: only that clicker
  memcpy(addr, a, 6);
  addrType = type;
  name = n && *n ? n : "clicker";
  seenOne = true;
}

void Clicker::linkLost() {
  if (linkUp) downSince = millis();
  linkUp = false;
  leConnected = false;
  statusDue = true;
}

void Clicker::linkMade() { leConnected = true; }

void Clicker::btLoop() {}  // (connecting moved to connectStep(): see there)

// Connecting, one step per main-loop pass, never waiting: the library's connectBLE() waits up to 5 s,
// and run from the second core its Bluetooth locks held up the panels' refresh (flicker). The library
// finishes a connection by itself (pairing, the HID service, reports); this only starts it, by address,
// and watches for it. Without a known clicker it scans, and hciEvent() notes one advertising HID.
void Clicker::connectStep() {
  unsigned long now = millis();
  if (!btReady || linkUp) return;
  // Listening for the clicker non-stop (100% of the time) made the radio draw current in bursts, which
  // showed as a periodic flicker on the panels. So it listens 30 ms of every 300 ms (a waking clicker
  // repeats itself, so it is still heard within a second or two), and after a minute without one, it
  // tries every 10 s instead of every second.
  unsigned long gap = (now - downSince > 60000) ? 10000 : 1000;
  switch (state) {
    case IDLE:
      if (now - lastTry < gap) return;
      lastTry = now;
      if (known || seenOne) {
        BluetoothLock l;
        leConnected = false;
        gap_set_connection_parameters(0x01E0, 0x0030, 6, 12, 0, 400, 2, 30);  // listen 30 of 300 ms
        gap_connect(addr, (bd_addr_type_t)addrType);
        state = CONNECTING;
      } else {
        BluetoothLock l;
        gap_set_scan_params(1, 0x01E0, 0x0030, 0);  // active scan, 30 ms of every 300 ms
        gap_start_scan();
        state = SCANNING;
      }
      stateAt = now;
      break;
    case SCANNING:
      if (seenOne || now - stateAt > 10000) {
        BluetoothLock l;
        gap_stop_scan();
        state = IDLE;
        lastTry = 0;  // connect at once if one was seen
      }
      break;
    case CONNECTING:
      if (leConnected) {  // the link is up; the library sets up pairing and the reports on its own
        state = IDLE;
        linkUp = true;
        if (!known) {
          known = true;
          save();
        }
        statusDue = true;
      } else if (now - stateAt > 6000) {  // asleep or away: try again in a moment
        BluetoothLock l;
        gap_connect_cancel();
        state = IDLE;
        if (!known) seenOne = false;  // never connected yet: look again
      }
      break;
  }
}

// ---------------------------------------------------------------- presses (main core)

void Clicker::pressed(unsigned long now) {
  if (down) return;  // a held button may repeat its report
  down = true;
  longSent = false;
  downAt = now;
}

void Clicker::released(unsigned long now) {
  if (!down) return;
  down = false;
  if (longSent) {
    presses = 0;
    return;
  }
  presses++;
  upAt = now;
}

void Clicker::loop() {
  connectStep();
  unsigned long now = millis();
  if (statusDue || linkUp != reported) {
    statusDue = false;
    reported = linkUp;
    if (status) status(linkUp, name);
  }
  if (down && !longSent && now - downAt >= LONG_MS) {
    longSent = true;
    presses = 0;
    if (act) act("long");
  }
  if (down && now - downAt > 5000) down = false;  // a release that never came
  if (!down && presses > 0 && now - upAt >= DOUBLE_MS) {
    const char *what = presses >= 2 ? "double" : "single";
    presses = 0;
    if (act) act(what);
  }
}
