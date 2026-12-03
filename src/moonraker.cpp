// Snapmaker U1 (and other Klipper printers, incl. Elegoo Neptune 4) over Moonraker, the printer's local web API
// (BETA: written from the Moonraker documentation, not tested on a real U1 yet).
// The U1 runs Klipper with Snapmaker's fork of Moonraker. Stock firmware trusts clients on
// the home network, so no login is needed; if Moonraker asks for one ([authorization]), an
// API key can be entered (sent as "X-Api-Key").
//   GET  /printer/objects/list               which objects this printer has (once)
//   GET  /printer/objects/query?...          state, temperatures, progress (every 2 s)
//   GET  /server/files/metadata?filename=    slicer time estimate + thumbnails (new job)
//   GET  /printer/info                       host name (-> model)
//   POST /printer/print/pause | resume | cancel
//   POST /printer/gcode/script?script=M220 S100   print speed
// Port 7125 (Moonraker) first, then 80 (Moonraker behind nginx), whichever answers.
// Runs in its own task because every request blocks for a moment.
#include "model.h"
#include <WiFi.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <freertos/idf_additions.h>

#define BODY_MAX 16384

struct MrConn {
  uint8_t  gen = 0xFF;
  uint16_t port = 0;             // 0: not found yet
  uint32_t lastPoll = 0, retryMs = 0;
  char     query[420] = "";      // objects to ask for (from /printer/objects/list)
  char     file[128] = "";       // file whose metadata was read
  long     estimate = -1;        // slicer estimate of the whole print, s
  uint32_t jobStart = 0;         // start of the current job (Moonraker job history), epoch
  bool     infoRead = false;
  JobState lastJob = ST_UNKNOWN;
};
static MrConn mr[MAX_PRINTERS];

struct MrCmd { uint8_t slot; char cmd[16]; };
static QueueHandle_t mrQ;
static uint8_t* body;

uint16_t moonraker_port(uint8_t slot) { return slot < MAX_PRINTERS ? mr[slot].port : 0; }

void moonraker_command(uint8_t slot, const char* cmd) {
  MrCmd c;
  c.slot = slot;
  strlcpy(c.cmd, cmd, sizeof(c.cmd));
  if (mrQ) xQueueSend(mrQ, &c, 0);
}

static void setConn(uint8_t i, ConnState st) {
  LOCK();
  if (g_state[i].conn != st) { g_state[i].conn = st; g_state[i].version++; }
  UNLOCK();
}

// "a b/c.gcode" -> "a%20b/c.gcode"
void moonraker_url_encode(const char* in, char* out, size_t n) {
  static const char* hex = "0123456789ABCDEF";
  size_t o = 0;
  for (; *in && o + 4 < n; in++) {
    unsigned char ch = *in;
    if (isalnum(ch) || strchr("/-_.~", ch)) out[o++] = ch;
    else { out[o++] = '%'; out[o++] = hex[ch >> 4]; out[o++] = hex[ch & 15]; }
  }
  out[o] = 0;
}

static int request(uint8_t i, const PrinterConfig& pc, const char* secret, const char* method, const char* path,
                   JsonDocument* doc) {
  size_t n = 0;
  int st = http_request(pc.ip, mr[i].port, method, path, "", secret, body, BODY_MAX - 1, &n, nullptr, 0, 4000);
  if (st == 200 && doc) {
    body[n] = 0;
    if (deserializeJson(*doc, (const char*)body, n)) return -3;
  }
  return st;
}

// first contact: find the port and the objects this printer has
static int discover(uint8_t i, const PrinterConfig& pc, const char* secret) {
  MrConn& c = mr[i];
  int st = -1;
  JsonDocument doc;
  for (uint16_t port : { (uint16_t)7125, (uint16_t)80 }) {
    c.port = port;
    st = request(i, pc, secret, "GET", "/printer/objects/list", &doc);
    if (st == 200 || st == 401 || st == 403) break;
  }
  if (st != 200) { c.port = st == 401 || st == 403 ? c.port : 0; return st; }
  // always: state, progress, temperatures; extra: every extruder, a chamber sensor
  String q = "/printer/objects/query?webhooks&print_stats&virtual_sdcard&display_status&toolhead&heater_bed&fan&gcode_move";
  for (JsonVariantConst v : doc["result"]["objects"].as<JsonArrayConst>()) {
    const char* o = v | "";
    bool ext = !strncmp(o, "extruder", 8) && (o[8] == 0 || isdigit((unsigned char)o[8]));
    bool cham = (!strncmp(o, "temperature_sensor ", 19) || !strncmp(o, "heater_generic ", 15)) &&
                (strcasestr(o, "chamber") || strcasestr(o, "cavity"));
    if (!ext && !cham) continue;
    char enc[64];
    moonraker_url_encode(o, enc, sizeof(enc));
    if (q.length() + strlen(enc) + 2 >= sizeof(c.query)) break;
    q += '&';
    q += enc;
  }
  strlcpy(c.query, q.c_str(), sizeof(c.query));
  Serial.printf("[%s] Moonraker on port %u\n", pc.name, c.port);
  return 200;
}

static JobState mapState(const char* s, float printSecs) {
  if (!strcmp(s, "printing")) return printSecs > 0 ? ST_RUNNING : ST_PREPARE;   // heating, homing: no print time yet
  if (!strcmp(s, "paused")) return ST_PAUSE;
  if (!strcmp(s, "complete")) return ST_FINISH;
  if (!strcmp(s, "cancelled") || !strcmp(s, "error")) return ST_FAILED;
  return ST_IDLE;   // standby
}

// new job: slicer estimate and the biggest thumbnail (path for the preview task)
static void readMetadata(uint8_t i, const PrinterConfig& pc, const char* secret, const char* file, char* thumb,
                         size_t tn) {
  MrConn& c = mr[i];
  strlcpy(c.file, file, sizeof(c.file));
  c.estimate = -1;
  thumb[0] = 0;
  char enc[300], path[340];
  moonraker_url_encode(file, enc, sizeof(enc));
  snprintf(path, sizeof(path), "/server/files/metadata?filename=%s", enc);
  JsonDocument doc;
  if (request(i, pc, secret, "GET", path, &doc) != 200) {
    snprintf(thumb, tn, "gcode:%s", file);   // no metadata: read the preview from the G-code itself
    return;
  }
  JsonObjectConst r = doc["result"];
  c.estimate = r["estimated_time"].is<float>() ? (long)r["estimated_time"].as<float>() : -1;
  long best = 0;
  const char* rel = nullptr;
  for (JsonObjectConst t : r["thumbnails"].as<JsonArrayConst>()) {
    long a = (long)(t["width"] | 0) * (t["height"] | 0);
    if (a > best && a <= 512L * 512) { best = a; rel = t["relative_path"] | (const char*)nullptr; }
  }
  if (rel) {
    // relative to the folder of the G-code file
    char dir[128];
    strlcpy(dir, file, sizeof(dir));
    char* sl = strrchr(dir, '/');
    if (sl) sl[1] = 0; else dir[0] = 0;
    char full[256], e2[300];
    snprintf(full, sizeof(full), "%s%s", dir, rel);
    moonraker_url_encode(full, e2, sizeof(e2));
    snprintf(thumb, tn, "png:%s", e2);   // below /server/files/gcodes/ (kept short: 128 characters)
  } else {
    snprintf(thumb, tn, "gcode:%s", file);
  }
}

static void poll(uint8_t i, const PrinterConfig& pc, const char* secret) {
  MrConn& c = mr[i];
  int st = c.query[0] ? 200 : discover(i, pc, secret);
  JsonDocument doc;
  if (st == 200) st = request(i, pc, secret, "GET", c.query, &doc);
  if (st == 401 || st == 403) {
    if (g_state[i].conn != CONN_AUTH) Serial.printf("[%s] Moonraker wants a login - enter an API key\n", pc.name);
    setConn(i, CONN_AUTH);
    c.retryMs = 30000;
    return;
  }
  if (st != 200) {
    if (g_state[i].conn == CONN_ONLINE || g_state[i].conn == CONN_CONNECTING)
      Serial.printf("[%s] Moonraker not reachable (%d)\n", pc.name, st);
    setConn(i, CONN_OFFLINE);
    c.port = 0;   // search the port and the objects again next time
    c.query[0] = 0;
    c.retryMs = 10000;
    return;
  }
  c.retryMs = 2000;
  JsonObjectConst S = doc["result"]["status"];
  JsonObjectConst ps = S["print_stats"];
  const char* file = ps["filename"] | "";
  float printSecs = ps["print_duration"] | 0.0f, totalSecs = ps["total_duration"] | 0.0f;

  char thumb[128] = "";
  bool newFile = file[0] && strcmp(file, c.file);
  if (newFile) {
    readMetadata(i, pc, secret, file, thumb, sizeof(thumb));
    // exact start time of the job: the same value after a restart of the display
    c.jobStart = 0;
    JsonDocument h;
    if (request(i, pc, secret, "GET", "/server/history/list?limit=1&order=desc", &h) == 200) {
      JsonObjectConst j = h["result"]["jobs"][0];
      const char* hf = j["filename"] | "";
      if (!strcmp(hf, file) && j["start_time"].is<float>()) c.jobStart = (uint32_t)j["start_time"].as<double>();
    }
  }
  if (!file[0]) c.file[0] = 0;

  char model[16] = "";
  if (!c.infoRead && g_slots[i].brand == BRAND_SNAPMAKER) {   // Elegoo keeps its own model code
    JsonDocument inf;
    if (request(i, pc, secret, "GET", "/printer/info", &inf) == 200) {
      const char* h = inf["result"]["hostname"] | "";
      strlcpy(model, strcasestr(h, "snapmaker") || strcasestr(h, "u1") ? "U1" : "Klipper", sizeof(model));
    }
    c.infoRead = true;
  }

  HistoryEvent ev;
  bool ended = false;
  LOCK();
  PrinterState& s = g_state[i];
  auto setF = [&](JsonVariantConst v, float& f) { if (v.is<float>() || v.is<int>()) f = v.as<float>(); };
  // the active toolhead (U1: four of them; the others stay warm or cold)
  const char* ex = S["toolhead"]["extruder"] | "extruder";
  setF(S[ex]["temperature"], s.nozzle);
  setF(S[ex]["target"], s.nozzleTarget);
  setF(S["heater_bed"]["temperature"], s.bed);
  setF(S["heater_bed"]["target"], s.bedTarget);
  for (JsonPairConst kv : S) {
    if (strcasestr(kv.key().c_str(), "chamber") || strcasestr(kv.key().c_str(), "cavity")) {
      setF(kv.value()["temperature"], s.chamber);
      break;
    }
  }
  if (S["fan"]["speed"].is<float>()) s.fanPart = (int8_t)(S["fan"]["speed"].as<float>() * 100 + 0.5f);
  if (S["gcode_move"]["speed_factor"].is<float>()) {
    float f = S["gcode_move"]["speed_factor"].as<float>();
    s.speedLevel = f <= 0.6f ? 1 : f <= 1.1f ? 2 : f <= 1.4f ? 3 : 4;
  }
  JobState js = mapState(ps["state"] | "standby", printSecs);
  const char* klippy = S["webhooks"]["state"] | "ready";
  if (strcmp(klippy, "ready")) {   // Klipper shut down / starting: show it, not an old job
    js = !strcmp(klippy, "startup") ? ST_IDLE : ST_FAILED;
    s.printError = 1;
  } else {
    s.printError = 0;
  }
  if (js != ST_IDLE) {
    float p = S["display_status"]["progress"] | 0.0f;   // M73 from the slicer, else file position
    if (p <= 0) p = S["virtual_sdcard"]["progress"] | 0.0f;
    s.percent = (int16_t)constrain(p * 100 + 0.5f, 0.0f, 100.0f);
    long rem = -1;
    if (c.estimate > 0) rem = max(0L, c.estimate - (long)printSecs);
    else if (p > 0.02f) rem = (long)(printSecs / p - printSecs);
    s.remainingMin = rem >= 0 ? (int16_t)((rem + 59) / 60) : -1;
    s.layer = ps["info"]["current_layer"] | -1;
    s.totalLayers = ps["info"]["total_layer"] | -1;
    // start time once per job: computed again on every poll it would change the job key of
    // a finished print (total_duration stops, the clock goes on) and the dismissed
    // "Finished" would come back
    time_t now = time(nullptr);
    bool started = jobActive(js) && !jobActive(c.lastJob) && c.lastJob != ST_UNKNOWN;   // print (re)started
    if (newFile || started || !s.startTime) {
      if (c.jobStart && !started) s.startTime = c.jobStart;
      else if (totalSecs > 0 && now > 1700000000) s.startTime = (uint32_t)(now - (time_t)totalSecs);
    }
  } else {
    c.jobStart = 0;
  }
  if (newFile) {
    const char* base = strrchr(file, '/');
    base = base ? base + 1 : file;
    strlcpy(s.subtask, base, sizeof(s.subtask));
    cleanModelName(base, s.model, sizeof(s.model));
    strlcpy(s.gcodeFile, thumb, sizeof(s.gcodeFile));   // the preview task reads the thumbnail from here
  }
  if (js != s.state && (js == ST_FINISH || js == ST_FAILED)) s.finishedAt = time(nullptr);
  if (jobActive(c.lastJob) && (js == ST_FINISH || js == ST_FAILED)) {
    ended = true;
    ev.slot = i;
    ev.result = js == ST_FAILED ? 1 : 0;
    strlcpy(ev.name, s.model, sizeof(ev.name));
    strlcpy(ev.printer, g_slots[i].cfg.name, sizeof(ev.printer));
    ev.start = s.startTime;
    ev.end = (uint32_t)time(nullptr);
  }
  c.lastJob = js;
  s.state = js;
  s.hasData = true;
  if (s.conn != CONN_ONLINE) Serial.printf("[%s] connected (Moonraker)\n", pc.name);
  s.conn = CONN_ONLINE;
  s.version++;
  if (model[0] && strcmp(g_slots[i].cfg.model, model)) {
    strlcpy(g_slots[i].cfg.model, model, sizeof(g_slots[i].cfg.model));
    g_ipChanged = true;   // saves the config
  }
  UNLOCK();
  if (ended) history_queue(ev);
}

static void runCommand(const MrCmd& cmd) {
  PrinterConfig pc;
  char secret[48];
  LOCK();
  pc = g_slots[cmd.slot].cfg;
  strlcpy(secret, g_slots[cmd.slot].secret, sizeof(secret));
  UNLOCK();
  if (!mr[cmd.slot].port) { Serial.printf("[%s] not connected for '%s'\n", pc.name, cmd.cmd); return; }
  char path[64];
  if (!strncmp(cmd.cmd, "speed ", 6)) snprintf(path, sizeof(path), "/printer/gcode/script?script=M220%%20S%d", atoi(cmd.cmd + 6));
  else if (!strcmp(cmd.cmd, "stop")) strlcpy(path, "/printer/print/cancel", sizeof(path));
  else snprintf(path, sizeof(path), "/printer/print/%s", cmd.cmd);   // pause / resume
  int st = request(cmd.slot, pc, secret, "POST", path, nullptr);
  Serial.printf("[%s] Moonraker POST %s -> %d\n", pc.name, path, st);
  mr[cmd.slot].retryMs = 0;   // show the new state soon
}

static void mrTask(void*) {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(100));
    MrCmd cmd;
    while (xQueueReceive(mrQ, &cmd, 0) == pdTRUE)
      if (cmd.slot < MAX_PRINTERS) runCommand(cmd);
    if (WiFi.status() != WL_CONNECTED) continue;
    for (uint8_t i = 0; i < MAX_PRINTERS; i++) {
      PrinterConfig pc;
      char secret[48];
      bool used;
      uint8_t gen, brand;
      LOCK();
      used = g_slots[i].used;
      gen = g_slots[i].gen;
      brand = g_slots[i].brand;
      pc = g_slots[i].cfg;
      strlcpy(secret, g_slots[i].secret, sizeof(secret));
      UNLOCK();
      MrConn& c = mr[i];
      if (gen != c.gen) { c = MrConn(); c.gen = gen; }   // added / changed: start fresh
      if (!used || !uses_moonraker(brand, pc.model)) continue;   // Klipper, Elegoo Neptune 4
      if (millis() - c.lastPoll < c.retryMs) continue;
      c.lastPoll = millis();
      if (g_state[i].conn == CONN_NONE) setConn(i, CONN_CONNECTING);
      poll(i, pc, secret);
    }
  }
}

void moonraker_start() {
  mrQ = xQueueCreate(6, sizeof(MrCmd));
  body = (uint8_t*)heap_caps_malloc(BODY_MAX, MALLOC_CAP_SPIRAM);
  if (xTaskCreatePinnedToCoreWithCaps(mrTask, "moonraker", 8192, nullptr, 1, nullptr, 0, MALLOC_CAP_SPIRAM) != pdPASS)
    xTaskCreatePinnedToCore(mrTask, "moonraker", 8192, nullptr, 1, nullptr, 0);
}
