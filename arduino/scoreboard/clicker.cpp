// Bluetooth clickers: see clicker.h. The Bluetooth callbacks run in the Bluetooth stack's context; the
// main loop (Clicker::loop) turns presses into patterns and takes the stack's lock (BluetoothLock) for
// its own calls into it.
#include "clicker.h"

#include <Arduino.h>
#include <BluetoothHCI.h>
#include <BluetoothLock.h>
#include <LittleFS.h>
#include <btstack.h>
#include <stdarg.h>

#include "json.h"

static Clicker *self = nullptr;
static BluetoothHCI hci;  // the core's start-up of the Bluetooth chip
static btstack_packet_callback_registration_t hciReg, smReg;
static uint8_t descriptors[Clicker::MAX * 300];  // the HID clients' report descriptors (shared)

// A log of Bluetooth events, written in the Bluetooth context and printed on serial by the main loop
static char logLines[16][80];
static volatile uint32_t logHead = 0;
static uint32_t logShown = 0;
static void blog(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(logLines[logHead % 16], sizeof(logLines[0]), fmt, ap);
  va_end(ap);
  logHead++;
}

static int byHandle(uint16_t h) {
  for (int i = 0; i < Clicker::MAX; i++)
    if (self->remotes[i].used && self->remotes[i].handle == h) return i;
  return -1;
}

static int byCid(uint16_t cid) {
  for (int i = 0; i < Clicker::MAX; i++)
    if (self->remotes[i].used && self->remotes[i].cid == cid && cid) return i;
  return -1;
}

static int byAddr(const uint8_t *a) {
  for (int i = 0; i < Clicker::MAX; i++)
    if (self->remotes[i].used && !memcmp(self->remotes[i].addr, a, 6)) return i;
  return -1;
}

// ---------------------------------------------------------------- Bluetooth events (Bluetooth context)

static void gattEvent(uint8_t, uint16_t, uint8_t *packet, uint16_t) {
  if (hci_event_packet_get_type(packet) != HCI_EVENT_GATTSERVICE_META) return;
  switch (hci_event_gattservice_meta_get_subevent_code(packet)) {
    case GATTSERVICE_SUBEVENT_HID_SERVICE_CONNECTED: {
      int i = byCid(gattservice_subevent_hid_service_connected_get_hids_cid(packet));
      if (i < 0) return;
      blog("clicker %d: HID service status %d", i, gattservice_subevent_hid_service_connected_get_status(packet));
      if (gattservice_subevent_hid_service_connected_get_status(packet) == ERROR_CODE_SUCCESS) {
        self->remotes[i].up = true;
      } else {
        self->remotes[i].cid = 0;
        gap_disconnect(self->remotes[i].handle);  // the auto connection tries again
      }
      self->statusDue = true;
      break;
    }
    case GATTSERVICE_SUBEVENT_HID_REPORT: {
      uint16_t cid = gattservice_subevent_hid_report_get_hids_cid(packet);
      int i = byCid(cid);
      if (i < 0) return;
      int idx = gattservice_subevent_hid_report_get_service_index(packet);
      btstack_hid_parser_t parser;
      btstack_hid_parser_init(&parser, hids_host_descriptor_storage_get_descriptor_data(cid, idx),
                              hids_host_descriptor_storage_get_descriptor_len(cid, idx), HID_REPORT_TYPE_INPUT,
                              gattservice_subevent_hid_report_get_report(packet),
                              gattservice_subevent_hid_report_get_report_len(packet));
      // Down while the report holds any key: the AB Shutter3 sends a "consumer" report (page 0x0C), usage
      // 1 while a button is down and 0 on release; keyboards (page 7) list the keys held.
      bool any = false;
      while (btstack_hid_parser_has_more(&parser)) {
        uint16_t page, usage;
        int32_t value;
        btstack_hid_parser_get_field(&parser, &page, &usage, &value);
        if ((page == 0x0C || page == 0x07) && usage && value) any = true;
      }
      if (any)
        self->pressed(i, millis());
      else
        self->released(i, millis());
      break;
    }
    default:
      break;
  }
}

static void startHid(uint16_t handle) {
  int i = byHandle(handle);
  if (i < 0 || self->remotes[i].cid) return;
  uint16_t cid = 0;
  uint8_t st = hids_host_connect(handle, gattEvent, HID_PROTOCOL_MODE_REPORT, &cid);
  blog("clicker %d: HID connect %d", i, st);
  if (st == ERROR_CODE_SUCCESS) self->remotes[i].cid = cid;
}

static void smEvent(uint8_t type, uint16_t, uint8_t *packet, uint16_t) {
  if (type != HCI_EVENT_PACKET) return;
  switch (hci_event_packet_get_type(packet)) {
    case SM_EVENT_JUST_WORKS_REQUEST:
      sm_just_works_confirm(sm_event_just_works_request_get_handle(packet));
      break;
    case SM_EVENT_NUMERIC_COMPARISON_REQUEST:
      sm_numeric_comparison_confirm(sm_event_numeric_comparison_request_get_handle(packet));
      break;
    case SM_EVENT_PAIRING_COMPLETE: {  // a first pairing: find its HID service
      uint16_t h = sm_event_pairing_complete_get_handle(packet);
      uint8_t st = sm_event_pairing_complete_get_status(packet);
      blog("clicker %d: pairing status %d reason %d", byHandle(h), st, sm_event_pairing_complete_get_reason(packet));
      if (st == ERROR_CODE_SUCCESS)
        startHid(h);
      else
        gap_disconnect(h);  // the auto connection tries again
      break;
    }
    case SM_EVENT_REENCRYPTION_COMPLETE: {  // a known clicker back: the same
      uint16_t h = sm_event_reencryption_complete_get_handle(packet);
      uint8_t st = sm_event_reencryption_complete_get_status(packet);
      int i = byHandle(h);
      blog("clicker %d: re-encryption status %d", i, st);
      if (st == ERROR_CODE_SUCCESS) {
        startHid(h);
      } else if (i >= 0) {
        // The keys from the last pairing don't work (one side lost them): forget them, so the next
        // connection pairs afresh, and let the auto connection try again.
        gap_delete_bonding((bd_addr_type_t)self->remotes[i].type, self->remotes[i].addr);
        gap_disconnect(h);
      }
      break;
    }
    default:
      break;
  }
}

static void hciEvent(uint8_t type, uint16_t, uint8_t *packet, uint16_t) {
  if (type != HCI_EVENT_PACKET || !self) return;
  uint8_t ev = hci_event_packet_get_type(packet);
  if (ev == HCI_EVENT_DISCONNECTION_COMPLETE) {
    int i = byHandle(hci_event_disconnection_complete_get_connection_handle(packet));
    if (i >= 0) blog("clicker %d: disconnected, reason 0x%02x", i, hci_event_disconnection_complete_get_reason(packet));
    if (i >= 0) {
      Clicker::Remote &r = self->remotes[i];
      r.handle = 0xFFFF;
      r.cid = 0;
      r.up = false;
      r.down = false;
      self->statusDue = true;
      self->rewatch = true;  // BTstack stopped connecting: look for it (and any other missing one) again
    }
    return;
  }
  if (ev == HCI_EVENT_META_GAP && hci_event_gap_meta_get_subevent_code(packet) == GAP_SUBEVENT_LE_CONNECTION_COMPLETE) {
    uint8_t st = gap_subevent_le_connection_complete_get_status(packet);
    if (st != ERROR_CODE_SUCCESS) {
      blog("connection failed, status 0x%02x", st);
      self->rewatch = true;
      return;
    }
    bd_addr_t a;
    gap_subevent_le_connection_complete_get_peer_address(packet, a);
    int i = byAddr(a);
    blog("clicker %d: connected (%s)", i, bd_addr_to_str(a));
    if (i < 0) return;
    hci_con_handle_t h = gap_subevent_le_connection_complete_get_connection_handle(packet);
    self->remotes[i].handle = h;
    self->remotes[i].linkedAt = millis();
    self->rewatch = true;  // BTstack stops connecting after any connection: the other clickers still need it
    sm_request_pairing(h);  // pairs a new clicker, re-encrypts a known one; smEvent goes on from there
    return;
  }
  if (ev != GAP_EVENT_ADVERTISING_REPORT) return;
  // A device advertising the HID service (keyboards, remotes): a clicker to pair with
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
    static uint8_t logged[8][6];  // each advertiser logged once (the last 8)
    static int nLogged = 0;
    bool fresh = true;
    for (int k = 0; k < 8 && k < nLogged; k++) fresh &= memcmp(logged[k], a, 6) != 0;
    if (fresh) {
      memcpy(logged[nLogged++ % 8], a, 6);
      int known = byAddr(a);
      blog("heard %s (%s, type %d)%s", name[0] ? name : "?", bd_addr_to_str(a),
           gap_event_advertising_report_get_address_type(packet), known >= 0 ? " = a known clicker" : "");
    }
    self->seen(a, gap_event_advertising_report_get_address_type(packet), name);
  }
}

// ---------------------------------------------------------------- set-up

void Clicker::begin(std::function<void(const char *)> a, std::function<void(int, const std::string &)> s) {
  act = a;
  status = s;
  self = this;
  load();
  {
    BluetoothLock l;
    hci.setBLEName("PICO");
    l2cap_init();
    smReg.callback = &smEvent;
    sm_add_event_handler(&smReg);
    sm_init();
    sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    sm_set_authentication_requirements(SM_AUTHREQ_BONDING);
    gatt_client_init();
    hids_host_init(descriptors, sizeof(descriptors));
    hciReg.callback = &hciEvent;
    hci_add_event_handler(&hciReg);
    hci.install();
  }
  hci.begin();
  {
    BluetoothLock l;
    // Connecting (only while a paired clicker isn't connected) listens 60 ms of every 300 ms: listening
    // non-stop made the radio draw current in bursts, which showed as a flicker on the panels. 30 ms in 300
    // was tried first; twice that halves the wait for a waking clicker (back to 0x0030 if it flickers).
    gap_set_connection_parameters(0x01E0, 0x0060, 6, 12, 0, 400, 2, 30);
  }
  for (int i = 0; i < MAX; i++)
    if (remotes[i].used) watch(i);
  ready = true;
}

void Clicker::watch(int i) {
  blog("clicker %d: waiting for %s (%s)", i, remotes[i].name.c_str(), bd_addr_to_str(remotes[i].addr));
  BluetoothLock l;
  gap_auto_connection_start((bd_addr_type_t)remotes[i].type, remotes[i].addr);
}

void Clicker::load() {
  File f = LittleFS.open("/data/clicker.json", "r");
  if (!f) return;
  JsonDocument d;
  if (!deserializeJson(d, f)) {
    // {"clickers": [{"addr": [...], "type": n, "name": "..."}, ...]}; earlier, one clicker at the top level
    JsonArray list = d["clickers"].as<JsonArray>();
    JsonDocument one;
    if (list.isNull()) {
      one.add(d.as<JsonObject>());
      list = one.as<JsonArray>();
    }
    int i = 0;
    for (JsonObject c : list) {
      if (i >= MAX || !c["addr"].is<JsonArray>() || c["addr"].size() != 6) continue;
      Remote &r = remotes[i++];
      for (int k = 0; k < 6; k++) r.addr[k] = c["addr"][k].as<int>();
      r.type = c["type"] | 0;
      r.name = c["name"] | "clicker";
      r.used = r.saved = true;
    }
  }
  f.close();
}

void Clicker::save() {
  JsonDocument d;
  JsonArray list = d["clickers"].to<JsonArray>();
  for (Remote &r : remotes) {
    if (!r.used) continue;
    JsonObject c = list.add<JsonObject>();
    JsonArray a = c["addr"].to<JsonArray>();
    for (int k = 0; k < 6; k++) a.add(r.addr[k]);
    c["type"] = r.type;
    c["name"] = r.name;
    r.saved = true;
  }
  File f = LittleFS.open("/data/clicker.json", "w");
  if (!f) return;
  serializeJson(d, f);
  f.close();
}

int Clicker::connected() const {
  int n = 0;
  for (const Remote &r : remotes) n += r.used && r.up;
  return n;
}

int Clicker::known() const {
  int n = 0;
  for (const Remote &r : remotes) n += r.used;
  return n;
}

void Clicker::pair() { pairUntil = millis() | 1; }

void Clicker::forget() {
  {
    BluetoothLock l;
    gap_auto_connection_stop_all();
    for (Remote &r : remotes)
      if (r.used && r.handle != 0xFFFF) gap_disconnect(r.handle);
  }
  for (Remote &r : remotes) r = Remote();
  LittleFS.remove("/data/clicker.json");
  statusDue = true;
}

void Clicker::forget(int i) {
  if (i < 0 || i >= MAX || !remotes[i].used) return;
  Remote &r = remotes[i];
  {
    BluetoothLock l;
    gap_auto_connection_stop((bd_addr_type_t)r.type, r.addr);
    if (r.handle != 0xFFFF) gap_disconnect(r.handle);
  }
  r = Remote();
  if (known())
    save();
  else
    LittleFS.remove("/data/clicker.json");
  statusDue = true;
}

// ---------------------------------------------------------------- pairing

void Clicker::seen(const uint8_t *a, int type, const char *n) {
  // Only while listening for a new clicker, and only one at a time (its connection then pairs it)
  if (!scanning || newOne || byAddr(a) >= 0) return;
  for (Remote &r : remotes) {
    if (r.used) continue;
    r = Remote();
    memcpy(r.addr, a, 6);
    r.type = type;
    r.name = n && *n ? n : "clicker";
    r.used = true;
    newOne = true;
    return;
  }
}

// Listening for a new clicker: with none known (the first one heard is paired), or for PAIR_MS after
// pair(). Like connecting, it listens 30 ms of every 300 ms.
void Clicker::scanStep() {
  unsigned long now = millis();
  if (pairUntil && now - pairUntil > PAIR_MS) pairUntil = 0;
  bool want = (known() == 0 || pairUntil) && known() < MAX;
  if (newOne) {  // seen() took one: connect to it (the chip pairs it), stop listening
    newOne = false;
    for (int i = 0; i < MAX; i++)
      if (remotes[i].used && !remotes[i].saved && !remotes[i].addedAt) {
        remotes[i].addedAt = now | 1;
        watch(i);
      }
    pairUntil = 0;
    want = false;
  }
  for (Remote &r : remotes)  // a new one that never connected (asleep again, or not a clicker): drop it
    if (r.used && !r.saved && !r.up && r.addedAt && now - r.addedAt > NEW_MS) {
      {
        BluetoothLock l;
        gap_auto_connection_stop((bd_addr_type_t)r.type, r.addr);
        if (r.handle != 0xFFFF) gap_disconnect(r.handle);
      }
      r = Remote();
    }
  if (want && !scanning) {
    BluetoothLock l;
    gap_set_scan_params(1, 0x01E0, 0x0030, 0);
    gap_start_scan();
    scanning = true;
  } else if (!want && scanning) {
    BluetoothLock l;
    gap_stop_scan();
    scanning = false;
  }
}

// ---------------------------------------------------------------- presses

void Clicker::pressed(int i, unsigned long now) {
  Remote &r = remotes[i];
  if (r.down) return;  // a held button may repeat its report
  r.down = true;
  r.longSent = false;
  r.downAt = now;
}

void Clicker::released(int i, unsigned long now) {
  Remote &r = remotes[i];
  if (!r.down) return;
  r.down = false;
  if (r.longSent) {
    r.presses = 0;
    return;
  }
  r.presses++;
  r.upAt = now;
}

void Clicker::loop() {
  if (!ready) return;
  if (logHead - logShown > 16) logShown = logHead - 16;  // older lines were overwritten
  while (logShown != logHead) {
    Serial.printf("bt: %s\r\n", logLines[logShown % 16]);
    logShown++;
  }
  // BTstack's auto connection stops after every connection (hci.c: le_connecting_request = IDLE) and doesn't
  // restart after a disconnection: start it again for the saved clickers that aren't linked. Nothing to do
  // (no listening, no flicker risk) once every clicker is connected.
  if (rewatch) {
    rewatch = false;
    int n = 0;
    BluetoothLock l;
    for (int i = 0; i < MAX; i++)
      if (remotes[i].used && remotes[i].handle == 0xFFFF) {
        gap_auto_connection_start((bd_addr_type_t)remotes[i].type, remotes[i].addr);
        n++;
      }
    if (n) blog("looking for %d clicker%s", n, n == 1 ? "" : "s");
  }
  for (int i = 0; i < MAX; i++) {  // linked but not working after 10 s: drop it, the auto connection retries
    Remote &r = remotes[i];
    if (r.used && r.handle != 0xFFFF && !r.up && r.linkedAt && millis() - r.linkedAt > 10000) {
      r.linkedAt = 0;
      blog("clicker %d: linked but no HID after 10 s, dropping", i);
      BluetoothLock l;
      gap_disconnect(r.handle);
    }
  }
  scanStep();
  unsigned long now = millis();
  bool unsaved = false;
  for (Remote &r : remotes) unsaved |= r.used && r.up && !r.saved;
  if (unsaved) save();  // a new clicker works: keep it
  int n = connected();
  if (statusDue || n != reported) {
    statusDue = false;
    reported = n;
    std::string names;
    for (const Remote &r : remotes)
      if (r.used && r.up) names += (names.empty() ? "" : ", ") + r.name;
    if (status) status(n, names);
  }
  for (Remote &r : remotes) {
    if (!r.used) continue;
    if (r.down && !r.longSent && now - r.downAt >= LONG_MS) {
      r.longSent = true;
      r.presses = 0;
      r.singleSent = false;
      if (act) act("long");
    }
    if (r.down && now - r.downAt > 5000) r.down = false;  // a release that never came
    // A press acts at once on its release ("single"); a second release within DOUBLE_MS turns it into a
    // double press ("redouble": the app takes the single back and does the double press instead).
    if (r.presses == 1 && !r.singleSent) {
      r.singleSent = true;
      if (act) act("single");
    }
    if (r.presses >= 2) {
      bool undoFirst = r.singleSent;
      r.presses = 0;
      r.singleSent = false;
      if (act) act(undoFirst ? "redouble" : "double");
    }
    if (!r.down && r.presses == 1 && now - r.upAt >= DOUBLE_MS) {
      r.presses = 0;
      r.singleSent = false;
    }
  }
}
