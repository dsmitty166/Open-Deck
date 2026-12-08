// Bambuddy (https://bambuddy.cool), a print farm server in the home network.
// Plate-clear button: the touchscreen version of the BamButton
// (https://wiki.bambuddy.cool/community/bambutton/). After a print Bambuddy holds that printer's
// queue until somebody confirms that the build plate is empty. While it waits, the card shows a
// blinking "Plate cleared" button; a tap tells Bambuddy, which then starts the next queued print.
// Queue: what Bambuddy prints next on each printer (ui_queue.cpp shows it).
//   GET  /api/v1/printers/                    id + serial number (-> which card; every minute)
//   GET  /api/v1/printers/{id}/status         "awaiting_plate_clear" (every 4 s)
//   POST /api/v1/printers/{id}/clear-plate    the button
//   GET  /api/v1/queue/?printer_id={id}&status=pending   the queue (every 20 s)
// Login: an API key as "X-Api-Key" (needs "Read Status" and "Control Printer"); none when
// Bambuddy runs without a login. Plain HTTP only.
// The live camera (camera.cpp) uses the same server.
// Runs in its own task because every request blocks for a moment.
#include "model.h"
#include "http_util.h"
#include <WiFi.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <freertos/idf_additions.h>

#define DEFAULT_PORT     8000
#define BODY_MAX         (48 * 1024)
#define LIST_MS          60000
#define POLL_MS          4000
#define POLL_PRINTING_MS 30000    // nothing to confirm while a print is running
#define QUEUE_MS         20000
#define RETRY_MS         15000
#define GIVE_UP          3        // errors in a row until the buttons disappear

#define ERR_NOT_BAMBUDDY (-3)     // an answer, but not the expected one

enum BbConn : uint8_t { BB_OFF, BB_CONNECTING, BB_OK, BB_OFFLINE, BB_AUTH, BB_OTHER };
enum BbResult : uint8_t { RES_NONE, RES_OK, RES_OFFLINE, RES_REFUSED, RES_UNKNOWN, RES_FAILED };

// ---- shared with the UI (LOCK) ----
static char     cfgHost[64] = "", cfgKey[65] = "";
static uint16_t cfgPort = DEFAULT_PORT;
static uint8_t  cfgGen = 0;                  // increases when the settings change
static BbConn   conn = BB_OFF;
static uint8_t  nBambu = 0, nFound = 0;      // Bambu Lab printers on the display / known to Bambuddy
static BbResult result[MAX_PRINTERS];        // answer to a press, until the UI has taken it
static QueueItem* queues = nullptr;          // QUEUE_MAX per slot
static bool     queueAsk[MAX_PRINTERS];      // the UI wants the queue now

// ---- only used by the task ----
static char     host[64], key[65];
static uint16_t port;
static uint8_t  gen;
static uint8_t* body = nullptr;
static int      ids[MAX_PRINTERS];           // Bambuddy's printer id, -1: not known there
static char     serials[MAX_PRINTERS][24];   // serial number the id belongs to
static uint32_t lastPoll[MAX_PRINTERS], lastQueue[MAX_PRINTERS];
static bool     wasActive[MAX_PRINTERS];     // was printing in the last round
static QueueItem* newQueue = nullptr;        // the queue that is being read, QUEUE_MAX
static bool     listDue = true;
static uint32_t lastList = 0, failedAt = 0;
static int      fails = 0;                   // errors in a row

struct Press { uint8_t slot; char serial[24]; };
static QueueHandle_t pressQ = nullptr;

// "http://192.168.1.20:8000/" -> "192.168.1.20", 8000. False: no usable address (also https).
bool bambuddy_parse(const char* in, char* h, size_t n, uint16_t& p) {
  while (*in == ' ') in++;
  if (!strncasecmp(in, "http://", 7)) in += 7;
  size_t i = 0;
  while (*in && (isalnum((unsigned char)*in) || *in == '.' || *in == '-')) {
    if (i + 1 >= n) return false;
    h[i++] = *in++;
  }
  h[i] = 0;
  if (!i) return false;
  p = DEFAULT_PORT;
  if (*in == ':') {
    char* end;
    long v = strtol(in + 1, &end, 10);
    if (end == in + 1 || v < 1 || v > 65535) return false;   // also "https://..."
    p = (uint16_t)v;
    in = end;
  }
  if (*in == '/') return true;   // "/" or "/api/v1" of a pasted link
  while (*in == ' ') in++;
  return !*in;
}

// take over g_set.bbAddr / bbKey (at start and after a change in the settings)
void bambuddy_apply() {
  char h[sizeof(cfgHost)];
  uint16_t p;
  if (!bambuddy_parse(g_set.bbAddr, h, sizeof(h), p)) h[0] = 0;
  LOCK();
  strlcpy(cfgHost, h, sizeof(cfgHost));
  strlcpy(cfgKey, g_set.bbKey, sizeof(cfgKey));
  cfgPort = h[0] ? p : DEFAULT_PORT;
  conn = h[0] ? BB_CONNECTING : BB_OFF;
  cfgGen++;
  UNLOCK();
}

// the server, for the camera (camera.cpp). False: not set up.
bool bambuddy_server(char* h, size_t n, uint16_t& p, char* k, size_t kn) {
  LOCK();
  strlcpy(h, cfgHost, n);
  strlcpy(k, cfgKey, kn);
  p = cfgPort;
  UNLOCK();
  return h[0];
}

void bambuddy_info(char* out, size_t n) {
  LOCK();
  BbConn c = conn;
  uint8_t all = nBambu, found = nFound;
  UNLOCK();
  if (c != BB_OFF && g_demo) { strlcpy(out, "Paused in test mode", n); return; }
  switch (c) {
    case BB_CONNECTING: snprintf(out, n, "Connecting to %s ...", g_set.bbAddr); break;
    case BB_OK:         snprintf(out, n, "Connected to %s   \xC2\xB7   %u of %u Bambu Lab printers found there", g_set.bbAddr, found, all); break;
    case BB_OFFLINE:    snprintf(out, n, "%s does not answer - check the address", g_set.bbAddr); break;
    case BB_AUTH:       snprintf(out, n, "%s refuses the API key (it needs \"Read Status\")", g_set.bbAddr); break;
    case BB_OTHER:      snprintf(out, n, "%s answers, but not like Bambuddy - check the port", g_set.bbAddr); break;
    default:            strlcpy(out, "Not set up (needed for the camera of Bambu Lab X1, H2 and P2S)", n);
  }
}

// =====================================================================
//  The button (UI task)
// =====================================================================
void bambuddy_plate_clear(uint8_t slot) {
  if (slot >= MAX_PRINTERS) return;
  Press p;
  p.slot = slot;
  bool go = false;
  LOCK();
  PrinterState& s = g_state[slot];
  if (g_slots[slot].used && s.plate == PLATE_WAITING) {   // pressed twice: only once
    strlcpy(p.serial, g_slots[slot].cfg.serial, sizeof(p.serial));
    s.plate = g_demo ? PLATE_OK : PLATE_SENDING;
    if (g_demo) result[slot] = RES_OK;
    s.version++;
    go = !g_demo;
  }
  UNLOCK();
  if (!go || (pressQ && xQueueSend(pressQ, &p, 0) == pdTRUE)) return;
  LOCK();
  g_state[slot].plate = PLATE_WAITING;
  g_state[slot].version++;
  result[slot] = RES_FAILED;
  UNLOCK();
}

// true once after a press: ok, or why it did not work
bool bambuddy_result(uint8_t slot, bool& ok, const char*& msg) {
  LOCK();
  BbResult r = result[slot];
  result[slot] = RES_NONE;
  UNLOCK();
  if (r == RES_NONE) return false;
  ok = r == RES_OK;
  switch (r) {
    case RES_OK:      msg = "plate cleared"; break;
    case RES_OFFLINE: msg = "not confirmed - Bambuddy does not answer"; break;
    case RES_REFUSED: msg = "not confirmed - the API key needs \"Control Printer\""; break;
    case RES_UNKNOWN: msg = "not confirmed - Bambuddy does not know this printer"; break;
    default:          msg = "not confirmed - please try again"; break;
  }
  return true;
}

// =====================================================================
//  The queue (UI task)
// =====================================================================
int bambuddy_queue(uint8_t slot, QueueItem* out, int& total) {
  if (g_demo) return demo_queue(slot, out, total);
  LOCK();
  total = g_state[slot].queued;
  int n = queues ? constrain(total, 0, QUEUE_MAX) : 0;
  if (n) memcpy(out, queues + slot * QUEUE_MAX, n * sizeof(QueueItem));
  UNLOCK();
  return n;
}

void bambuddy_queue_ask(uint8_t slot) {
  LOCK();
  queueAsk[slot] = true;
  UNLOCK();
}

// Bambuddy passes over prints that wait for a start by hand or for their time
int queue_next(const QueueItem* q, int n) {
  time_t now = time(nullptr);
  for (int i = 0; i < n; i++)
    if (!q[i].manual && (time_t)q[i].at <= now) return i;
  return -1;
}

// =====================================================================
//  Requests (Bambuddy task)
// =====================================================================
static int call(const char* method, const char* path, const JsonDocument* filter, JsonDocument* doc) {
  size_t n = 0;
  int st = http_request(host, port, method, path, "", key, body, BODY_MAX, &n, nullptr, 0, 4000);
  if (st == 200 && doc && deserializeJson(*doc, (const char*)body, n, DeserializationOption::Filter(*filter)))
    return ERR_NOT_BAMBUDDY;
  return st;
}

// no button and no queue for any printer (settings changed, or the server is gone)
static void clearAll() {
  LOCK();
  for (uint8_t i = 0; i < MAX_PRINTERS; i++) {
    PrinterState& s = g_state[i];
    if (s.plate == PLATE_OK && s.queued < 0) continue;
    s.plate = PLATE_OK;
    s.queued = -1;
    s.next[0] = 0;
    s.version++;
  }
  UNLOCK();
}

// Connection state for the settings page. After an error the server gets a break; when it stays
// away the buttons and queues go, so that "Finished" can be dismissed without it.
static void note(int st) {
  BbConn c = st == 200 ? BB_OK : (st == 401 || st == 403) ? BB_AUTH : (st < 0 && st != ERR_NOT_BAMBUDDY) ? BB_OFFLINE : BB_OTHER;
  fails = c == BB_OK ? 0 : min(fails + 1, 100);
  failedAt = millis();
  if (fails == GIVE_UP) {
    clearAll();
    for (uint8_t i = 0; i < MAX_PRINTERS; i++) lastQueue[i] = millis() - QUEUE_MS;   // again when it is back
  }
  LOCK();
  bool changed = cfgGen == gen && conn != c;   // settings changed meanwhile: not our server any more
  if (changed) conn = c;
  UNLOCK();
  if (changed) Serial.printf("[bambuddy] %s:%u %s (%d)\n", host, port, c == BB_OK ? "connected" : "not usable", st);
}

// serial number of the Bambu Lab printer in this slot, "" = none
static void slotSerial(uint8_t i, char* out, size_t n) {   // under LOCK
  strlcpy(out, g_slots[i].used && g_slots[i].brand == BRAND_BAMBU ? g_slots[i].cfg.serial : "", n);
}

// What the server says. It only counts if the slot still holds the same printer, the settings
// are the same and no press is on its way.
static void setPlate(uint8_t i, const char* serial, PlateState p) {
  char cur[24];
  LOCK();
  slotSerial(i, cur, sizeof(cur));
  PrinterState& s = g_state[i];
  if (cfgGen == gen && !strcmp(cur, serial) && s.plate != p && s.plate != PLATE_SENDING) {
    s.plate = p;
    s.version++;
  }
  UNLOCK();
}

// The same for the queue. n: number of waiting prints (the first QUEUE_MAX are in newQueue), -1: not known
static void setQueue(uint8_t i, const char* serial, int n) {
  char cur[24];
  const int kept = constrain(n, 0, QUEUE_MAX);
  const char* next = kept ? newQueue[max(0, queue_next(newQueue, kept))].name : "";
  LOCK();
  slotSerial(i, cur, sizeof(cur));
  PrinterState& s = g_state[i];
  if (cfgGen == gen && !strcmp(cur, serial) &&
      (s.queued != n || strcmp(s.next, next) ||
       (kept && memcmp(queues + i * QUEUE_MAX, newQueue, kept * sizeof(QueueItem))))) {
    if (kept) memcpy(queues + i * QUEUE_MAX, newQueue, kept * sizeof(QueueItem));
    s.queued = n;
    strlcpy(s.next, next, sizeof(s.next));
    s.version++;
  }
  UNLOCK();
}

// which of our printers are known to Bambuddy, by serial number
static int readList() {
  JsonDocument filter, doc;
  filter[0]["id"] = true;
  filter[0]["serial_number"] = true;
  int st = call("GET", "/api/v1/printers/", &filter, &doc);
  if (st == 200 && !doc.is<JsonArray>()) st = ERR_NOT_BAMBUDDY;
  note(st);
  if (st != 200) return st;
  listDue = false;
  lastList = millis();
  uint8_t all = 0, found = 0;
  for (uint8_t i = 0; i < MAX_PRINTERS; i++) {
    char ser[24];
    LOCK();
    slotSerial(i, ser, sizeof(ser));
    UNLOCK();
    int id = -1;
    if (ser[0]) {
      all++;
      for (JsonObjectConst p : doc.as<JsonArrayConst>())
        if (!strcasecmp(p["serial_number"] | "", ser)) { id = p["id"] | -1; break; }
      if (id >= 0) found++;
    }
    bool other = id != ids[i] || strcmp(ser, serials[i]);
    if (other) {   // ask right away
      lastPoll[i] = millis() - POLL_PRINTING_MS;
      lastQueue[i] = millis() - QUEUE_MS;
    }
    ids[i] = id;
    strlcpy(serials[i], ser, sizeof(serials[i]));
    if (id < 0) setPlate(i, ser, PLATE_OK);
    if (id < 0 || other) setQueue(i, ser, -1);
  }
  LOCK();
  nBambu = all;
  nFound = found;
  UNLOCK();
  return st;
}

// 1 = Bambuddy waits for the plate, 0 = it does not, -1 = no answer (st says why)
static int readPlate(int id, int& st) {
  char path[48];
  snprintf(path, sizeof(path), "/api/v1/printers/%d/status", id);
  JsonDocument filter, doc;
  filter["awaiting_plate_clear"] = true;
  st = call("GET", path, &filter, &doc);
  if (st != 200) return -1;
  JsonVariantConst v = doc["awaiting_plate_clear"];
  if (!v.is<bool>()) { st = ERR_NOT_BAMBUDDY; return -1; }   // or a very old version
  return v.as<bool>() ? 1 : 0;
}

static void poll(uint8_t i) {
  int st;
  int w = readPlate(ids[i], st);
  if (st == 404) { listDue = true; return; }   // removed in Bambuddy
  note(st);
  if (w >= 0) setPlate(i, serials[i], w ? PLATE_WAITING : PLATE_OK);
}

// The answer, read while it arrives: a long queue does not fit into the buffer (2 KB per print)
struct BodyReader {
  HttpAnswer a;
  int n = 0, pos = 0;
  int peek() {
    while (pos >= n) {
      if (millis() >= a.deadline) return -1;
      pos = 0;
      n = http_read(a, body, BODY_MAX);
      if (n < 0) return -1;
      if (!n) delay(2);
    }
    return body[pos];
  }
  int read() {
    int c = peek();
    if (c >= 0) pos++;
    return c;
  }
  size_t readBytes(char* out, size_t len) {   // for ArduinoJson
    size_t i = 0;
    for (int c; i < len && (c = read()) >= 0; i++) out[i] = (char)c;
    return i;
  }
};

// "2026-12-08T14:30:00Z" (always UTC) -> seconds since 1970, 0 = none
static uint32_t utcTime(const char* s) {
  int y, m, d, hh, mm;
  if (sscanf(s, "%d-%d-%dT%d:%d", &y, &m, &d, &hh, &mm) != 5 || y < 1970 || m < 1 || m > 12) return 0;
  static const uint16_t BEFORE[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
  int ly = y - (m < 3);   // the last year whose leap day has passed
  uint32_t days = (y - 1970) * 365 + (ly / 4 - ly / 100 + ly / 400) - (1969 / 4 - 1969 / 100 + 1969 / 400) + BEFORE[m - 1] + d - 1;
  return days * 86400 + hh * 3600 + mm * 60;
}

static void readItem(JsonObjectConst j, QueueItem& q) {
  memset(&q, 0, sizeof(q));   // compared with memcmp
  const char* t = j["archive_name"] | "";
  if (!*t) t = j["library_file_name"] | "";
  if (!*t) t = j["variants"][0]["filename"] | "";   // one print as several files, for different printers
  cleanModelName(*t ? t : "Unnamed", q.name, sizeof(q.name));
  strlcpy(q.type, j["filament_type"] | "", sizeof(q.type));
  t = j["filament_color"] | "";   // "#FFFFFF" or "#FFFFFF,#FF8800"
  while (q.colorCount < 4 && (t = strchr(t, '#'))) {
    char* end;
    uint32_t rgb = strtoul(t + 1, &end, 16);
    q.colors[q.colorCount++] = end - t > 7 ? rgb >> 8 : rgb;   // "#RRGGBBAA"
    t = end;
  }
  if (j["printer_id"].isNull()) {
    const char* where = j["target_location"] | "";
    snprintf(q.any, sizeof(q.any), "Any %s%s%s", j["target_model"] | "printer", *where ? " in " : "", where);
  }
  t = j["waiting_reason"] | "";
  if (strncmp(t, "Busy:", 5)) strlcpy(q.why, t, sizeof(q.why));   // busy: the display shows that anyway
  if (!q.why[0] && (j["filament_short"] | false)) strlcpy(q.why, "Not enough filament left on the spool", sizeof(q.why));
  q.at = utcTime(j["scheduled_time"] | "");
  int sec = j["print_time_seconds"] | 0;
  q.minutes = sec > 0 ? (sec + 30) / 60 : -1;
  q.grams = (uint16_t)constrain(lroundf(j["filament_used_grams"] | 0.0f), 0L, 65535L);
  q.plate = (uint8_t)constrain(j["plate_id"] | 0, 0, 255);
  q.manual = j["manual_start"] | false;
}

// into newQueue; the number of waiting prints, -1: no (complete) answer
static int readItems(BodyReader& r) {
  JsonDocument filter, doc;
  static const char* const FIELDS[] = { "archive_name", "library_file_name", "filament_type", "filament_color", "printer_id",
                                        "target_model", "target_location", "waiting_reason", "filament_short", "scheduled_time",
                                        "print_time_seconds", "filament_used_grams", "plate_id", "manual_start" };
  for (const char* f : FIELDS) filter[f] = true;
  filter["variants"][0]["filename"] = true;
  if (r.read() != '[') return -1;
  for (int total = 0;;) {
    int c = r.peek();
    if (c < 0) return -1;
    if (c == ']') return total;
    if (c != '{') { r.read(); continue; }   // "," between two prints
    if (deserializeJson(doc, r, DeserializationOption::Filter(filter))) return -1;
    if (total < QUEUE_MAX) readItem(doc.as<JsonObjectConst>(), newQueue[total]);
    total++;
  }
}

// Bambuddy's answer is in the order in which it will print. Trouble with the queue alone (a key
// that may not read it, a very old version) does not count as a lost connection.
static void pollQueue(uint8_t i) {
  char path[72];
  snprintf(path, sizeof(path), "/api/v1/queue/?printer_id=%d&status=pending", ids[i]);
  BodyReader r;
  int st = http_open(r.a, host, port, "GET", path, "", key, 4000);
  int n = st == 200 ? readItems(r) : -1;
  r.a.c.stop();
  if (st < 0) note(st);
  else if (n >= 0 || (st >= 400 && st < 500)) setQueue(i, serials[i], n);
}

static BbResult press(const Press& p) {
  if (!host[0]) return RES_OFFLINE;
  // Read the list again first: Bambuddy gives the id of a deleted printer to the next new one,
  // and an old id would release the wrong printer - onto a plate that is not empty.
  int st = readList();
  if (st == 401 || st == 403) return RES_REFUSED;
  if (st != 200) return RES_OFFLINE;
  if (ids[p.slot] < 0 || strcmp(serials[p.slot], p.serial)) return RES_UNKNOWN;
  char path[56];
  snprintf(path, sizeof(path), "/api/v1/printers/%d/clear-plate", ids[p.slot]);
  st = call("POST", path, nullptr, nullptr);
  Serial.printf("[bambuddy] POST %s -> %d\n", path, st);
  if (st >= 200 && st < 300) return RES_OK;
  // No (good) answer: it may have worked anyway, or somebody else was faster. Ask.
  int st2;
  if (readPlate(ids[p.slot], st2) == 0) return RES_OK;
  if (st == 401 || st == 403) return RES_REFUSED;
  return st < 0 ? RES_OFFLINE : RES_FAILED;
}

// =====================================================================
static void reload() {
  LOCK();
  strlcpy(host, cfgHost, sizeof(host));
  strlcpy(key, cfgKey, sizeof(key));
  port = cfgPort;
  gen = cfgGen;
  nBambu = nFound = 0;
  UNLOCK();
  clearAll();
  for (uint8_t i = 0; i < MAX_PRINTERS; i++) {
    ids[i] = -1;
    serials[i][0] = 0;
  }
  listDue = true;
  fails = 0;
  if (host[0] && !body) body = (uint8_t*)heap_caps_malloc(BODY_MAX, MALLOC_CAP_SPIRAM);
  if (!host[0] && body) { free(body); body = nullptr; }
  if (host[0] && !newQueue) {   // the last one is for reading
    QueueItem* q = (QueueItem*)heap_caps_calloc((MAX_PRINTERS + 1) * QUEUE_MAX, sizeof(QueueItem), MALLOC_CAP_SPIRAM);
    LOCK();
    queues = q;
    UNLOCK();
    if (q) newQueue = q + MAX_PRINTERS * QUEUE_MAX;
  }
}

static void bambuddyTask(void*) {
  reload();
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(100));
    LOCK();
    bool changed = cfgGen != gen;
    UNLOCK();
    if (changed) reload();
    Press p;
    while (xQueueReceive(pressQ, &p, 0) == pdTRUE) {
      BbResult r = body ? press(p) : RES_FAILED;
      LOCK();
      PrinterState& s = g_state[p.slot];
      if (s.plate == PLATE_SENDING) {
        s.plate = r == RES_OK || r == RES_UNKNOWN ? PLATE_OK : PLATE_WAITING;
        s.version++;
      }
      result[p.slot] = r;
      UNLOCK();
    }
    if (!host[0] || !body || WiFi.status() != WL_CONNECTED) continue;
    if (fails && millis() - failedAt < RETRY_MS) continue;

    bool active[MAX_PRINTERS];
    LOCK();
    for (uint8_t i = 0; i < MAX_PRINTERS; i++) {
      char ser[24];
      slotSerial(i, ser, sizeof(ser));
      if (strcmp(ser, serials[i])) listDue = true;   // printer added, changed or removed
      active[i] = jobActive(g_state[i].state);
      if (queueAsk[i] || active[i] != wasActive[i]) lastQueue[i] = millis() - QUEUE_MS;   // a print left the queue
      queueAsk[i] = false;
      wasActive[i] = active[i];
    }
    UNLOCK();
    if (listDue || millis() - lastList > LIST_MS) {
      if (readList() != 200) continue;
    }
    // one printer's plate and one printer's queue per round: a press never waits for the whole farm
    for (uint8_t i = 0; i < MAX_PRINTERS; i++) {
      if (ids[i] < 0 || millis() - lastPoll[i] < (active[i] ? POLL_PRINTING_MS : POLL_MS)) continue;
      lastPoll[i] = millis();
      poll(i);
      break;
    }
    for (uint8_t i = 0; i < MAX_PRINTERS && newQueue && !fails; i++) {
      if (ids[i] < 0 || millis() - lastQueue[i] < QUEUE_MS) continue;
      lastQueue[i] = millis();
      pollQueue(i);
      break;
    }
  }
}

void bambuddy_start() {
  pressQ = xQueueCreate(MAX_PRINTERS, sizeof(Press));
  if (xTaskCreatePinnedToCoreWithCaps(bambuddyTask, "bambuddy", 8192, nullptr, 1, nullptr, 0, MALLOC_CAP_SPIRAM) != pdPASS)
    xTaskCreatePinnedToCore(bambuddyTask, "bambuddy", 8192, nullptr, 1, nullptr, 0);
}
