// Prusa printers over PrusaLink, the printer's own local web API (BETA: not tested on a
// real printer yet). Built into MK4 / MK4S, MK3.9 / MK3.5, XL, MINI+ and Core One; a MK3S
// gets it with a Raspberry Pi. Login: user "maker" + the password shown on the printer
// (Settings > Network > PrusaLink), HTTP Digest; or only an API key (older setups).
//   GET  /api/v1/status      printer state, temperatures, job progress (polled every 3 s)
//   GET  /api/v1/job         file name and thumbnail of the current job (when the job changes)
//   GET  /api/v1/info        host name (-> model)
//   PUT  /api/v1/job/{id}/pause | /resume,  DELETE /api/v1/job/{id}
// Runs in its own task because every request blocks for a moment.
#include "model.h"
#include <WiFi.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <freertos/idf_additions.h>

#define BODY_MAX 8192

struct PrConn {
  uint8_t  gen = 0xFF;
  uint32_t lastPoll = 0, retryMs = 0;
  long     jobId = -1;          // job whose details were read
  long     curJob = -1;         // job id from the last status
  bool     infoRead = false;
  JobState lastJob = ST_UNKNOWN;
};
static PrConn pr[MAX_PRINTERS];

struct PrCmd { uint8_t slot; char cmd[12]; };
static QueueHandle_t prQ;
static uint8_t* body;

void prusa_command(uint8_t slot, const char* cmd) {
  PrCmd c;
  c.slot = slot;
  strlcpy(c.cmd, cmd, sizeof(c.cmd));
  if (prQ) xQueueSend(prQ, &c, 0);
}

static void setConn(uint8_t i, ConnState st) {
  LOCK();
  if (g_state[i].conn != st) { g_state[i].conn = st; g_state[i].version++; }
  UNLOCK();
}

static int get(const PrinterConfig& pc, const char* secret, const char* path, JsonDocument& doc) {
  size_t n = 0;
  int st = http_request(pc.ip, 80, "GET", path, pc.serial, secret, body, BODY_MAX - 1, &n, nullptr, 0, 4000);
  if (st == 200) {
    body[n] = 0;
    if (deserializeJson(doc, (const char*)body, n)) return -3;
  }
  return st;
}

// "prusa-mk4" / "PrusaLink MINI" ... -> model shown on the settings page and used for the picture
static void guessModel(const char* s, char* out, size_t n) {
  struct { const char* key; const char* model; } M[] = {
    { "coreone", "Core One" }, { "core-one", "Core One" }, { "core one", "Core One" }, { "mk4s", "MK4S" },
    { "mk4", "MK4" }, { "mk3.9", "MK3.9" }, { "mk39", "MK3.9" }, { "mk3.5", "MK3.5" }, { "mk35", "MK3.5" },
    { "mk3", "MK3S" }, { "mini", "MINI" }, { "xl", "XL" },
  };
  for (auto& m : M)
    if (strcasestr(s, m.key)) { strlcpy(out, m.model, n); return; }
}

static JobState mapState(const char* s, bool hasJob) {
  if (!strcmp(s, "PRINTING")) return ST_RUNNING;
  if (!strcmp(s, "PAUSED") || !strcmp(s, "ATTENTION")) return ST_PAUSE;   // attention: e.g. filament runout
  if (!strcmp(s, "FINISHED")) return ST_FINISH;
  if (!strcmp(s, "STOPPED") || !strcmp(s, "ERROR")) return hasJob ? ST_FAILED : ST_IDLE;
  if (!strcmp(s, "BUSY")) return hasJob ? ST_PREPARE : ST_IDLE;
  return ST_IDLE;   // IDLE, READY
}

static void poll(uint8_t i, const PrinterConfig& pc, const char* secret) {
  PrConn& c = pr[i];
  JsonDocument doc;
  int st = get(pc, secret, "/api/v1/status", doc);
  if (st == 401 || st == 403) {
    if (g_state[i].conn != CONN_AUTH) Serial.printf("[%s] PrusaLink login refused - check user and password\n", pc.name);
    setConn(i, CONN_AUTH);
    c.retryMs = 30000;
    return;
  }
  if (st != 200) {
    if (g_state[i].conn == CONN_ONLINE || g_state[i].conn == CONN_CONNECTING)
      Serial.printf("[%s] PrusaLink not reachable (%d)\n", pc.name, st);
    setConn(i, CONN_OFFLINE);
    c.retryMs = 10000;
    return;
  }
  c.retryMs = 3000;
  JsonObjectConst p = doc["printer"];
  JsonObjectConst j = doc["job"];
  c.curJob = j["id"] | -1L;
  bool hasJob = c.curJob >= 0;

  // job details (file name, thumbnail) when a new job appears
  char file[96] = "", thumb[128] = "";
  bool newDetails = false;
  if (hasJob && c.curJob != c.jobId) {
    JsonDocument jd;
    if (get(pc, secret, "/api/v1/job", jd) == 200) {
      strlcpy(file, jd["file"]["display_name"] | (jd["file"]["name"] | ""), sizeof(file));
      strlcpy(thumb, jd["file"]["refs"]["thumbnail"] | "", sizeof(thumb));
      c.jobId = c.curJob;
      newDetails = true;
    }
  }
  // model once
  char model[16] = "";
  if (!c.infoRead) {
    JsonDocument inf;
    if (get(pc, secret, "/api/v1/info", inf) == 200) {
      guessModel(inf["hostname"] | "", model, sizeof(model));
      if (!model[0]) guessModel(inf["name"] | "", model, sizeof(model));
    }
    JsonDocument ver;
    if (!model[0] && get(pc, secret, "/api/version", ver) == 200) guessModel(ver["text"] | "", model, sizeof(model));
    c.infoRead = true;
    if (!model[0]) strlcpy(model, "Prusa", sizeof(model));
  }

  HistoryEvent ev;
  bool ended = false;
  LOCK();
  PrinterState& s = g_state[i];
  auto setF = [&](JsonVariantConst v, float& f) { if (v.is<float>() || v.is<int>()) f = v.as<float>(); };
  setF(p["temp_nozzle"], s.nozzle);
  setF(p["target_nozzle"], s.nozzleTarget);
  setF(p["temp_bed"], s.bed);
  setF(p["target_bed"], s.bedTarget);
  if (p["speed"].is<int>()) {
    int f = p["speed"].as<int>();
    s.speedLevel = f <= 60 ? 1 : f <= 110 ? 2 : f <= 140 ? 3 : 4;
  }
  JobState js = mapState(p["state"] | "IDLE", hasJob);
  if (hasJob) {
    if (j["progress"].is<float>() || j["progress"].is<int>()) s.percent = (int16_t)j["progress"].as<float>();
    long rem = j["time_remaining"] | -1L;
    s.remainingMin = rem >= 0 ? (int16_t)((rem + 59) / 60) : -1;
    long tp = j["time_printing"] | -1L;
    time_t now = time(nullptr);
    if (tp >= 0 && now > 1700000000) s.startTime = (uint32_t)(now - tp);
  }
  if (newDetails) {
    strlcpy(s.subtask, file, sizeof(s.subtask));
    cleanModelName(file, s.model, sizeof(s.model));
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
  if (s.conn != CONN_ONLINE) Serial.printf("[%s] connected (PrusaLink)\n", pc.name);
  s.conn = CONN_ONLINE;
  s.version++;
  if (model[0] && strcmp(g_slots[i].cfg.model, model)) {
    strlcpy(g_slots[i].cfg.model, model, sizeof(g_slots[i].cfg.model));
    g_ipChanged = true;   // saves the config
  }
  UNLOCK();
  if (ended) history_queue(ev);
}

static void runCommand(const PrCmd& cmd) {
  PrinterConfig pc;
  char secret[48];
  LOCK();
  pc = g_slots[cmd.slot].cfg;
  strlcpy(secret, g_slots[cmd.slot].secret, sizeof(secret));
  UNLOCK();
  long id = pr[cmd.slot].curJob;
  if (id < 0) { Serial.printf("[%s] no job for '%s'\n", pc.name, cmd.cmd); return; }
  char path[48];
  const char* method = "PUT";
  if (!strcmp(cmd.cmd, "stop")) { method = "DELETE"; snprintf(path, sizeof(path), "/api/v1/job/%ld", id); }
  else snprintf(path, sizeof(path), "/api/v1/job/%ld/%s", id, cmd.cmd);
  int st = http_request(pc.ip, 80, method, path, pc.serial, secret, nullptr, 0, nullptr, nullptr, 0, 4000);
  Serial.printf("[%s] PrusaLink %s %s -> %d\n", pc.name, method, path, st);
  pr[cmd.slot].retryMs = 0;   // show the new state soon
}

static void prusaTask(void*) {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(100));
    PrCmd cmd;
    while (xQueueReceive(prQ, &cmd, 0) == pdTRUE)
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
      PrConn& c = pr[i];
      if (gen != c.gen) { c = PrConn(); c.gen = gen; }   // added / changed: start fresh
      if (!used || brand != BRAND_PRUSA) continue;
      if (millis() - c.lastPoll < c.retryMs) continue;
      c.lastPoll = millis();
      if (g_state[i].conn == CONN_NONE) setConn(i, CONN_CONNECTING);
      poll(i, pc, secret);
    }
  }
}

void prusa_start() {
  prQ = xQueueCreate(6, sizeof(PrCmd));
  body = (uint8_t*)heap_caps_malloc(BODY_MAX, MALLOC_CAP_SPIRAM);
  if (xTaskCreatePinnedToCoreWithCaps(prusaTask, "prusa", 8192, nullptr, 1, nullptr, 0, MALLOC_CAP_SPIRAM) != pdPASS)
    xTaskCreatePinnedToCore(prusaTask, "prusa", 8192, nullptr, 1, nullptr, 0);
}
