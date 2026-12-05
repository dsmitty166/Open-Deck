// Anycubic printers (BETA), written from the published descriptions of the local protocols
// (Home Assistant integrations), not tested on a real printer yet.
//
// Kobra 3 / 3 Max / 3 V2 / S1 / S1 Max / 2 Pro / 2 Plus / 2 Max with "LAN mode" switched on
// at the printer (Settings -> Network -> LAN mode). No account, no cloud:
//   1. GET  http://<ip>:18910/info  -> {"token":<32 chars>,"ctrlInfoUrl":..,"modelId":..,"cn":..}
//   2. POST <ctrlInfoUrl>?ts=<ms>&nonce=<6 chars>&sign=<md5>&did=<32 chars>
//        sign = md5hex( md5hex(token[0..15]) + ts + nonce )
//      -> {"data":{"info":<base64>,"token":<IV, 16 chars>}}
//      info = AES-128-CBC(key = token[16..31]) of {"broker":"mqtts://ip:9883","deviceId":..,
//             "modeId":..,"username":..,"password":..}  (new login data for every session)
//   3. MQTT 3.1.1 over TLS on 9883 with that login.
//        printer -> anycubic/anycubicCloud/v1/printer/public/<model>/<device>/<kind>/report
//        display -> anycubic/anycubicCloud/v1/web/printer/<model>/<device>/<kind>
//      messages: {"type":..,"action":..,"timestamp":..,"msgid":..,"data":{..}}
//      types: info (everything), print (job), tempature (sic), fan, light, multiColorBox (ACE)
// The Kobra 2 / Kobra 2 Neo with stock firmware have no local interface; with the Rinkhals
// firmware they run Moonraker and are added as "Klipper".
//
// Photon Mono X / X 6K / SE (resin, WiFi): plain TCP on port 6000, one connection per
// request, answers end with ",end":
//   "getstatus" -> getstatus,<print|pause|stop>,<file>,<layers>,<percent>,<layer>,<elapsed s>,
//                  <remaining s>,<volume>,<mode>,..,end
//   "sysinfo"   -> sysinfo,<model>,<firmware>,<serial>,<wifi>,end
//   "gopause,end", "goresume", "gostop,end"
#include "model.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <mbedtls/md5.h>
#include <mbedtls/aes.h>
#include <freertos/idf_additions.h>

#define AC_HTTP_PORT  18910
#define AC_PHOTON_PORT 6000
#define AC_RXBUF      (48 * 1024)
#define AC_KEEPALIVE  60
static const char* const AC_PREFIX = "anycubic/anycubicCloud/v1";

struct AcConn {
  uint8_t  gen = 0xFF;
  WiFiClientSecure* tls = nullptr;
  bool     up = false;
  bool     photon = false;
  uint32_t lastAttempt = 0, retryMs = 0, lastRx = 0, lastPing = 0, lastQuery = 0, lastPoll = 0, queryAt = 0;
  uint8_t* buf = nullptr;
  size_t   len = 0;
  uint16_t pid = 1;
  char     modelId[12] = "";
  char     devId[48] = "";
  char     file[128] = "";
  JobState lastJob = ST_UNKNOWN;
  bool     stopSent = false;     // a stop was sent / seen: an ending job is "failed"
  int      lastPct = 0;
  long     elapsedS = -1;        // print time of the current job (s), -1 unknown
  uint8_t  lightType = 0;        // 1 head, 2 chamber, 3 camera (from the light report)
  bool     askedSys = false;
};
static AcConn ac[MAX_PRINTERS];

struct AcCmd { uint8_t slot; char cmd[20]; };
static QueueHandle_t acQ;

// ---------------------------------------------------------------------
//  Model codes: "AK<modelId>" (Kobra), "AP..." (Photon)
// ---------------------------------------------------------------------
void anycubic_photon_code(const char* name, char* out, size_t n) {
  const char* c = "AP";
  if (strcasestr(name, "6k")) c = "APMX6K";
  else if (strcasestr(name, "mono x") || strcasestr(name, "monox")) c = "APMX";
  else if (strcasestr(name, "se")) c = "APMSE";
  strlcpy(out, c, n);
}
bool anycubic_is_resin(const char* m) { return m && !strncmp(m, "AP", 2); }

static void setConn(uint8_t i, ConnState st) {
  LOCK();
  if (g_state[i].conn != st) { g_state[i].conn = st; g_state[i].version++; }
  UNLOCK();
}

static void saveModel(uint8_t i, const char* code, const char* serial) {
  LOCK();
  if (code && code[0] && strcmp(g_slots[i].cfg.model, code)) {
    strlcpy(g_slots[i].cfg.model, code, sizeof(g_slots[i].cfg.model));
    g_ipChanged = true;   // saves the config
  }
  if (serial && serial[0] && strcmp(g_slots[i].cfg.serial, serial)) {
    strlcpy(g_slots[i].cfg.serial, serial, sizeof(g_slots[i].cfg.serial));
    g_ipChanged = true;
  }
  UNLOCK();
}

static void md5hex(const char* s, size_t n, char out[33]) {
  uint8_t d[16];
  mbedtls_md5((const unsigned char*)s, n, d);
  for (int k = 0; k < 16; k++) sprintf(out + 2 * k, "%02x", d[k]);
}

static void randomText(char* out, int n, const char* set) {
  size_t sl = strlen(set);
  for (int k = 0; k < n; k++) out[k] = set[esp_random() % sl];
  out[n] = 0;
}

static float num(JsonVariantConst v) {
  if (v.is<float>() || v.is<int>() || v.is<long>()) return v.as<float>();
  if (v.is<const char*>()) { const char* s = v.as<const char*>(); return *s ? atof(s) : NAN; }
  return NAN;
}
static void toText(JsonVariantConst v, char* out, size_t n) {
  if (v.is<const char*>()) strlcpy(out, v.as<const char*>(), n);
  else if (v.is<long>()) snprintf(out, n, "%ld", v.as<long>());
  else out[0] = 0;
}

// ---------------------------------------------------------------------
//  Status (Kobra and Photon)
// ---------------------------------------------------------------------
static JobState projState(const char* st, int pause) {
  if (pause == 1 || pause == 2) return ST_PAUSE;
  if (!st || !*st) return ST_UNKNOWN;
  static const char* const RUN[] = { "printing", "resuming", "resumed", "print" };
  static const char* const PREP[] = { "preheating", "auto_leveling", "leveling", "vibrating", "flow_calibrating",
                                      "calibrating", "homing", "heating", "downloading", "checking", "preparing",
                                      "starting", "start" };
  static const char* const DONE[] = { "finished", "finish", "complete", "completed", "done" };
  for (const char* s : RUN) if (!strcmp(st, s)) return ST_RUNNING;
  for (const char* s : PREP) if (!strcmp(st, s)) return ST_PREPARE;
  for (const char* s : DONE) if (!strcmp(st, s)) return ST_FINISH;
  if (!strcmp(st, "pausing") || !strcmp(st, "paused") || !strcmp(st, "pause")) return ST_PAUSE;
  if (strstr(st, "stop") || !strcmp(st, "failed") || !strcmp(st, "canceled") || !strcmp(st, "cancelled")) return ST_FAILED;
  if (!strcmp(st, "free") || !strcmp(st, "idle") || !strcmp(st, "ready")) return ST_IDLE;
  return ST_UNKNOWN;   // something new: keep what we have
}

// state machine shared by both printer kinds; call with the lock held.
// js: what the printer says now (ST_UNKNOWN = nothing new), free: printer reports "not busy".
// Returns true when a job ended (history entry).
static bool applyJob(uint8_t i, PrinterState& s, JobState js, bool free, HistoryEvent& ev) {
  AcConn& c = ac[i];
  bool wasActive = jobActive(c.lastJob);
  JobState now = s.state;
  if (free || js == ST_IDLE) {
    if (wasActive) now = (c.stopSent || c.lastPct < 95) ? ST_FAILED : ST_FINISH;
    else if (now != ST_FINISH && now != ST_FAILED) now = ST_IDLE;
  } else if (js == ST_FINISH || js == ST_FAILED) {
    if (wasActive) now = js;
    else if (now != ST_FINISH && now != ST_FAILED) now = ST_IDLE;   // old job from before the display started
  } else if (js != ST_UNKNOWN) {
    now = js;
    if (!wasActive && jobActive(js)) {   // new job (maybe the same file again): its own start time
      c.stopSent = false;
      time_t t = time(nullptr);
      s.startTime = t > 1700000000 ? (uint32_t)(t - max(c.elapsedS, 0L)) : 0;
      Serial.printf("[%u] Anycubic: job started (%s, running for %ld s)\n", i, s.subtask, c.elapsedS);
    }
  }
  if (now == ST_UNKNOWN) return false;
  bool ended = false;
  if (now != s.state && (now == ST_FINISH || now == ST_FAILED)) s.finishedAt = time(nullptr);
  if (wasActive && (now == ST_FINISH || now == ST_FAILED)) {
    ended = true;
    if (now == ST_FINISH) s.percent = 100;
    ev.slot = i;
    ev.result = now == ST_FAILED ? 1 : 0;
    strlcpy(ev.name, s.model, sizeof(ev.name));
    strlcpy(ev.printer, g_slots[i].cfg.name, sizeof(ev.printer));
    ev.start = s.startTime;
    ev.end = (uint32_t)time(nullptr);
    Serial.printf("[%u] Anycubic: job %s after %ld min\n", i, now == ST_FAILED ? "failed / stopped" : "finished",
                  s.startTime ? (long)(ev.end - s.startTime) / 60 : -1L);
  }
  if (!jobActive(now)) { s.remainingMin = -1; if (now == ST_IDLE) s.layer = s.totalLayers = -1; }
  c.lastJob = now;
  s.state = now;
  return ended;
}

static void setFile(uint8_t i, PrinterState& s, const char* file) {
  AcConn& c = ac[i];
  if (!file || !strcmp(file, c.file)) return;
  strlcpy(c.file, file, sizeof(c.file));
  const char* base = strrchr(file, '/');
  base = base ? base + 1 : file;
  strlcpy(s.subtask, base, sizeof(s.subtask));
  cleanModelName(base, s.model, sizeof(s.model));
  s.gcodeFile[0] = 0;   // no preview images
  s.startTime = 0;      // set again from the print time
}

// job values of an info "project" or a "print" report
static void applyProgress(uint8_t i, PrinterState& s, JsonObjectConst P) {
  AcConn& c = ac[i];
  const char* f = P["filename"] | (const char*)nullptr;
  if (f) setFile(i, s, f);
  if (!P["progress"].isNull()) {
    float v = num(P["progress"]);
    if (!isnan(v)) { s.percent = (int16_t)constrain((int)(v + 0.5f), 0, 100); c.lastPct = s.percent; }
  }
  if (!P["curr_layer"].isNull()) s.layer = (int16_t)(P["curr_layer"] | -1);
  if (!P["total_layers"].isNull()) s.totalLayers = (int16_t)(P["total_layers"] | -1);
  if (!P["remain_time"].isNull()) {
    float v = num(P["remain_time"]);
    if (!isnan(v) && v >= 0) s.remainingMin = (int16_t)min(v, 32000.0f);
  }
  if (!P["print_time"].isNull()) {
    float v = num(P["print_time"]);
    if (!isnan(v) && v >= 0) c.elapsedS = (long)(v * 60);
    time_t now = time(nullptr);
    if (!s.startTime && c.elapsedS >= 0 && now > 1700000000) s.startTime = (uint32_t)(now - c.elapsedS);
  }
  if (!P["print_speed_mode"].isNull()) s.speedLevel = (int8_t)constrain((int)num(P["print_speed_mode"]), 1, 3);
  if (P["settings"].is<JsonObjectConst>() && !P["settings"]["print_speed_mode"].isNull())
    s.speedLevel = (int8_t)constrain((int)num(P["settings"]["print_speed_mode"]), 1, 3);
}

static void applyTemps(PrinterState& s, JsonObjectConst T) {
  auto setF = [&](const char* k, float& f) {
    if (T[k].isNull()) return;
    float v = num(T[k]);
    if (!isnan(v)) f = v;
  };
  setF("curr_nozzle_temp", s.nozzle);
  setF("target_nozzle_temp", s.nozzleTarget);
  setF("curr_hotbed_temp", s.bed);
  setF("target_hotbed_temp", s.bedTarget);
  if (!T["curr_chamber_temp"].isNull()) { float v = num(T["curr_chamber_temp"]); if (!isnan(v) && v > 0) s.chamber = v; }
}

static void applyFans(PrinterState& s, JsonObjectConst F) {
  if (!F["fan_speed_pct"].isNull()) s.fanPart = (int8_t)constrain((int)num(F["fan_speed_pct"]), 0, 100);
  if (!F["aux_fan_speed_pct"].isNull()) s.fanAux = (int8_t)constrain((int)num(F["aux_fan_speed_pct"]), 0, 100);
  if (!F["box_fan_level"].isNull()) s.fanChamber = (int8_t)constrain((int)num(F["box_fan_level"]), 0, 100);
}

static void applyLight(uint8_t i, PrinterState& s, JsonObjectConst L) {
  AcConn& c = ac[i];
  int t = L["type"] | 0, st = L["status"] | -1;
  if (st < 0 || t == 3) return;   // 3: camera light
  if (!c.lightType || (t == 2 && c.lightType != 2)) c.lightType = t ? t : 2;
  if (!t || t == c.lightType) s.light = st ? 1 : 0;
}

// ACE (Pro): {"multi_color_box":[{"id":0,"slots":[{"index":0,"type":"PLA","color":[r,g,b],"status":5,..}],
//             "temp":..,"humidity":..,"loaded_slot":..}]}
static void applyAce(PrinterState& s, JsonArrayConst boxes) {
  s.trayCount = 0;
  s.amsCount = 0;
  s.trayNow = 255;
  int bi = 0;
  for (JsonObjectConst b : boxes) {
    int id = b["id"] | bi;
    bi++;
    if (id < 0 || id > 3) continue;
    if (s.amsCount < MAX_AMS) {
      AmsUnit& u = s.ams[s.amsCount++];
      u.id = id;
      float h = num(b["humidity"]);
      u.humidity = !isnan(h) && h >= 0 ? (int8_t)constrain((int)h, 0, 100) : -1;
      u.humidityIsLevel = false;
      float t = num(b["temp"]);
      u.temp = !isnan(t) && t > -50 ? (int16_t)t : -1000;
    }
    int k = 0;
    for (JsonObjectConst sl : b["slots"].as<JsonArrayConst>()) {
      if (s.trayCount >= MAX_TRAYS) break;
      Tray& t = s.trays[s.trayCount++];
      t.ams = id;
      t.slot = sl["index"] | k;
      k++;
      strlcpy(t.type, sl["type"] | "", sizeof(t.type));
      int st = sl["status"] | 0;
      JsonArrayConst col = sl["color"];
      t.color = col.size() >= 3 ? ((uint32_t)(col[0] | 0) << 16) | ((uint32_t)(col[1] | 0) << 8) | (uint32_t)(col[2] | 0) : 0;
      t.present = st == 5 || (st != 0 && t.type[0]);
      float r = num(sl["consumables_percent"]);
      t.remain = !isnan(r) && r >= 0 ? (int8_t)constrain((int)r, 0, 100) : -1;
    }
    int ls = b["loaded_slot"] | -1;
    if (ls >= 0 && ls < 4) s.trayNow = id * 4 + ls;
  }
}

static void handleReport(uint8_t i, JsonObjectConst m) {
  AcConn& c = ac[i];
  const char* type = m["type"] | "";
  JsonObjectConst d = m["data"].as<JsonObjectConst>();
  HistoryEvent ev;
  bool ended = false;
  LOCK();
  PrinterState& s = g_state[i];
  s.resin = false;
  if (!d.isNull()) {
    applyTemps(s, d);
    if (d["temp"].is<JsonObjectConst>()) applyTemps(s, d["temp"]);
    applyFans(s, d);
    if (d["fan"].is<JsonObjectConst>()) applyFans(s, d["fan"]);
    if (!d["print_speed_mode"].isNull()) s.speedLevel = (int8_t)constrain((int)num(d["print_speed_mode"]), 1, 3);
    if (d["lights"].is<JsonArrayConst>()) for (JsonObjectConst L : d["lights"].as<JsonArrayConst>()) applyLight(i, s, L);
    else if (!strcmp(type, "light")) applyLight(i, s, d);
    if (d["multi_color_box"].is<JsonArrayConst>()) applyAce(s, d["multi_color_box"]);
  }
  JobState js = ST_UNKNOWN;
  bool free = false;
  if (!strcmp(type, "info") || !strcmp(type, "status")) {
    const char* ps = d["state"] | "";
    free = !strcmp(ps, "free");
    JsonObjectConst P = d["project"].is<JsonObjectConst>() ? d["project"].as<JsonObjectConst>()
                                                           : d["last_project"].as<JsonObjectConst>();
    if (!P.isNull() && !free) {
      applyProgress(i, s, P);
      js = projState(P["state"] | "", P["pause"] | -1);
      if (js == ST_UNKNOWN && !strcmp(ps, "busy")) js = ST_RUNNING;
    } else if (!P.isNull() && jobActive(c.lastJob)) {
      // the job just ended: the last project tells whether it finished or was stopped
      JobState lj = projState(P["state"] | "", -1);
      if (lj == ST_FINISH || lj == ST_FAILED) {
        if (lj == ST_FINISH) c.lastPct = 100;
        js = lj;
        free = false;
      }
    }
  } else if (!strcmp(type, "print") && !d.isNull()) {
    applyProgress(i, s, d);
    js = projState(m["state"] | (d["state"] | ""), d["pause"] | -1);
    if (js == ST_UNKNOWN && !jobActive(s.state) && !d["progress"].isNull() && s.percent < 100) js = ST_RUNNING;
  }
  if (js == ST_FAILED) c.stopSent = true;
  ended = applyJob(i, s, js, free, ev);
  s.hasData = s.state != ST_UNKNOWN;
  s.conn = CONN_ONLINE;
  s.version++;
  UNLOCK();
  if (ended) history_queue(ev);
}

// ---------------------------------------------------------------------
//  MQTT (Kobra)
// ---------------------------------------------------------------------
static void putLen(uint8_t*& p, uint32_t len) {
  do {
    uint8_t d = len % 128;
    len /= 128;
    if (len) d |= 0x80;
    *p++ = d;
  } while (len);
}
static void putStr(uint8_t*& p, const char* s) {
  size_t l = strlen(s);
  *p++ = l >> 8;
  *p++ = l & 0xFF;
  memcpy(p, s, l);
  p += l;
}

static void drop(AcConn& c) {
  if (c.tls) { c.tls->stop(); delete c.tls; c.tls = nullptr; }
  c.up = false;
  c.len = 0;
}
static void closeConn(uint8_t i, ConnState st) {
  drop(ac[i]);
  setConn(i, st);
}

// kind: "info", "print", "light", "multiColorBox" ...; data: JSON or "null"
static bool publish(AcConn& c, const char* kind, const char* type, const char* action, const char* data) {
  if (!c.tls || !c.tls->connected()) return false;
  char topic[160], msg[480], mid[40];
  snprintf(topic, sizeof(topic), "%s/web/printer/%s/%s/%s", AC_PREFIX, c.modelId, c.devId, kind);
  snprintf(mid, sizeof(mid), "%08lx-%04lx-%04lx-%04lx-%08lx%04lx", (unsigned long)esp_random(),
           (unsigned long)(esp_random() & 0xFFFF), (unsigned long)(esp_random() & 0xFFFF),
           (unsigned long)(esp_random() & 0xFFFF), (unsigned long)esp_random(), (unsigned long)(esp_random() & 0xFFFF));
  unsigned long long ts = (unsigned long long)time(nullptr) * 1000ULL + millis() % 1000;
  snprintf(msg, sizeof(msg), "{\"type\":\"%s\",\"action\":\"%s\",\"timestamp\":%llu,\"msgid\":\"%s\",\"data\":%s}", type,
           action, ts, mid, data);
  size_t tl = strlen(topic), ml = strlen(msg);
  uint8_t pkt[680];
  uint8_t* p = pkt;
  *p++ = 0x32;   // PUBLISH, QoS 1
  putLen(p, 2 + tl + 2 + ml);
  putStr(p, topic);
  if (++c.pid == 0) c.pid = 1;
  *p++ = c.pid >> 8;
  *p++ = c.pid & 0xFF;
  memcpy(p, msg, ml);
  p += ml;
  return c.tls->write(pkt, p - pkt) == (size_t)(p - pkt);
}

static void queryAll(AcConn& c) {
  publish(c, "info", "info", "query", "null");
  publish(c, "multiColorBox", "multiColorBox", "getInfo", "null");
  publish(c, "light", "light", "query", "null");
  c.lastQuery = millis();
}

static bool waitBytes(WiFiClientSecure* t, size_t n, uint32_t ms) {
  uint32_t t0 = millis();
  while (t->available() < (int)n) {
    if (!t->connected() || millis() - t0 > ms) return false;
    delay(5);
  }
  return true;
}

// LAN-mode handshake: login data for this MQTT session
struct AcLogin { char user[96], pass[96]; uint16_t port; };
static int fetchLogin(uint8_t i, const PrinterConfig& pc, AcLogin& L) {
  AcConn& c = ac[i];
  const size_t BUFN = 4096;
  uint8_t* buf = (uint8_t*)heap_caps_malloc(BUFN, MALLOC_CAP_SPIRAM);
  uint8_t* plain = (uint8_t*)heap_caps_malloc(BUFN, MALLOC_CAP_SPIRAM);
  struct Free { uint8_t* a; uint8_t* b; ~Free() { free(a); free(b); } } autoFree{ buf, plain };
  if (!buf || !plain) return -1;
  size_t n = 0;
  int st = http_request(pc.ip, AC_HTTP_PORT, "GET", "/info", "", "", buf, BUFN - 1, &n, nullptr, 0, 4000);
  if (st != 200) { Serial.printf("[%s] Anycubic /info: HTTP %d\n", pc.name, st); return -1; }
  buf[n] = 0;
  char token[40] = "", path[64] = "/ctrl", serial[24] = "";
  {
    JsonDocument doc;
    if (deserializeJson(doc, (const char*)buf, n)) return -1;
    JsonObjectConst o = doc["data"].is<JsonObjectConst>() ? doc["data"].as<JsonObjectConst>() : doc.as<JsonObjectConst>();
    strlcpy(token, o["token"] | "", sizeof(token));
    toText(o["modelId"], c.modelId, sizeof(c.modelId));
    strlcpy(serial, o["cn"] | "", sizeof(serial));
    const char* url = o["ctrlInfoUrl"] | "";
    const char* pp = strstr(url, "://");
    pp = pp ? strchr(pp + 3, '/') : (url[0] == '/' ? url : nullptr);
    if (pp && pp[0]) strlcpy(path, pp, sizeof(path));
    const char* ct = o["ctrlType"] | "";
    if (!strcasecmp(ct, "cloud") || strlen(token) < 32) return -2;   // LAN mode is off
  }
  char code[16];
  snprintf(code, sizeof(code), "AK%s", c.modelId);
  saveModel(i, c.modelId[0] ? code : nullptr, serial);

  char nonce[8], did[34], h1[33], sign[33], tmp[96];
  randomText(nonce, 6, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789");
  randomText(did, 32, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789");
  unsigned long long ts = (unsigned long long)time(nullptr) * 1000ULL + millis() % 1000;
  md5hex(token, 16, h1);
  int tl = snprintf(tmp, sizeof(tmp), "%s%llu%s", h1, ts, nonce);
  md5hex(tmp, tl, sign);
  char req[200];
  snprintf(req, sizeof(req), "%s%cts=%llu&nonce=%s&sign=%s&did=%s", path, strchr(path, '?') ? '&' : '?', ts, nonce, sign, did);
  st = http_request(pc.ip, AC_HTTP_PORT, "POST", req, "", "", buf, BUFN - 1, &n, nullptr, 0, 5000);
  if (st != 200) { Serial.printf("[%s] Anycubic /ctrl: HTTP %d\n", pc.name, st); return -1; }
  buf[n] = 0;
  size_t pl = 0;
  char iv[20] = "";
  {
    JsonDocument doc;
    if (deserializeJson(doc, (const char*)buf, n)) return -1;
    JsonObjectConst d = doc["data"];
    const char* info = d["info"] | "";
    strlcpy(iv, d["token"] | "", sizeof(iv));
    if (!info[0] || strlen(iv) < 16) {
      Serial.printf("[%s] Anycubic /ctrl refused: %.*s\n", pc.name, (int)min(n, (size_t)160), (const char*)buf);
      return -1;
    }
    if (mbedtls_base64_decode(plain, BUFN - 1, &pl, (const unsigned char*)info, strlen(info)) || !pl || pl % 16) return -1;
  }
  mbedtls_aes_context aes;
  mbedtls_aes_init(&aes);
  mbedtls_aes_setkey_dec(&aes, (const unsigned char*)token + 16, 128);
  uint8_t ivb[16];
  memcpy(ivb, iv, 16);
  int r = mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_DECRYPT, pl, ivb, plain, buf);
  mbedtls_aes_free(&aes);
  if (r) return -1;
  uint8_t pad = buf[pl - 1];
  if (pad >= 1 && pad <= 16) pl -= pad;
  buf[pl] = 0;
  JsonDocument doc;
  if (deserializeJson(doc, (const char*)buf, pl)) { Serial.printf("[%s] Anycubic: login data unreadable\n", pc.name); return -1; }
  strlcpy(L.user, doc["username"] | "", sizeof(L.user));
  strlcpy(L.pass, doc["password"] | "", sizeof(L.pass));
  const char* dev = doc["deviceId"] | "";
  if (dev[0]) strlcpy(c.devId, dev, sizeof(c.devId));
  char mid[12] = "";
  toText(doc["modeId"], mid, sizeof(mid));
  if (!mid[0]) toText(doc["modelId"], mid, sizeof(mid));
  if (mid[0]) strlcpy(c.modelId, mid, sizeof(c.modelId));
  const char* broker = doc["broker"] | "";
  const char* colon = strrchr(broker, ':');
  L.port = colon && atoi(colon + 1) > 0 ? atoi(colon + 1) : 9883;
  if (!c.devId[0] || !c.modelId[0]) { Serial.printf("[%s] Anycubic: no device id\n", pc.name); return -1; }
  return 0;
}

static void connectKobra(uint8_t i, const PrinterConfig& pc) {
  AcConn& c = ac[i];
  AcLogin L = {};
  int r = fetchLogin(i, pc, L);
  if (r == -2) {
    if (g_state[i].conn != CONN_AUTH) Serial.printf("[%s] Anycubic: LAN mode is off - switch it on at the printer\n", pc.name);
    closeConn(i, CONN_AUTH);
    c.retryMs = 30000;
    return;
  }
  if (r) { closeConn(i, CONN_OFFLINE); c.retryMs = 15000; return; }
  IPAddress ip;
  ip.fromString(pc.ip);
  c.tls = new WiFiClientSecure();
  c.tls->setInsecure();   // the printer uses a self-signed certificate
  if (!c.tls->connect(ip, L.port, 6000)) {
    Serial.printf("[%s] Anycubic: TLS connect to %u failed\n", pc.name, L.port);
    closeConn(i, CONN_OFFLINE);
    c.retryMs = 15000;
    return;
  }
  char cid[40];
  snprintf(cid, sizeof(cid), "opendeck-%06llx-%u", ESP.getEfuseMac() & 0xFFFFFF, i);
  uint8_t pkt[400];
  uint8_t* p = pkt;
  *p++ = 0x10;
  putLen(p, 10 + 2 + strlen(cid) + 2 + strlen(L.user) + 2 + strlen(L.pass));
  const uint8_t vh[10] = { 0, 4, 'M', 'Q', 'T', 'T', 4, 0xC2, 0, AC_KEEPALIVE };
  memcpy(p, vh, 10);
  p += 10;
  putStr(p, cid);
  putStr(p, L.user);
  putStr(p, L.pass);
  c.tls->write(pkt, p - pkt);
  uint8_t ack[4];
  if (!waitBytes(c.tls, 4, 5000) || c.tls->read(ack, 4) != 4 || ack[0] != 0x20 || ack[3] != 0) {
    Serial.printf("[%s] Anycubic: MQTT login refused (%u)\n", pc.name, ack[3]);
    closeConn(i, CONN_OFFLINE);
    c.retryMs = 20000;
    return;
  }
  char topic[160];
  snprintf(topic, sizeof(topic), "%s/printer/public/%s/%s/#", AC_PREFIX, c.modelId, c.devId);
  p = pkt;
  *p++ = 0x82;
  putLen(p, 2 + 2 + strlen(topic) + 1);
  *p++ = 0;
  *p++ = 1;
  putStr(p, topic);
  *p++ = 0;
  c.tls->write(pkt, p - pkt);
  c.up = true;
  c.len = 0;
  c.lastRx = c.lastPing = millis();
  c.retryMs = 5000;
  queryAll(c);
  Serial.printf("[%s] connected (Anycubic LAN mode, model %s)\n", pc.name, c.modelId);
}

static void handlePublish(uint8_t i, const uint8_t* body, uint32_t rl, uint8_t hdr) {
  if (rl < 2) return;
  uint16_t tl = (body[0] << 8) | body[1];
  uint32_t off = 2 + tl;
  if ((hdr >> 1) & 3) off += 2;
  if (off > rl) return;
  const char* payload = (const char*)body + off;
  size_t plen = rl - off;
#if DEBUG_MQTT
  Serial.printf("[%u] anycubic %.*s: %.*s\n", i, (int)tl, (const char*)body + 2, (int)min(plen, (size_t)500), payload);
#endif
  JsonDocument doc;
  if (deserializeJson(doc, payload, plen)) return;
  JsonObjectConst m = doc.as<JsonObjectConst>();
  if (!m.isNull()) handleReport(i, m);
}

static void pumpKobra(uint8_t i) {
  AcConn& c = ac[i];
  if (!c.tls->connected()) { closeConn(i, CONN_OFFLINE); return; }
  int av;
  while ((av = c.tls->available()) > 0 && c.len < AC_RXBUF) {
    int r = c.tls->read(c.buf + c.len, min((size_t)av, AC_RXBUF - c.len));
    if (r <= 0) break;
    c.len += r;
    c.lastRx = millis();
  }
  while (c.len >= 2) {
    uint32_t rl = 0, mul = 1;
    size_t hl = 1;
    bool complete = false;
    while (hl < c.len && hl <= 4) {
      uint8_t b = c.buf[hl++];
      rl += (b & 0x7F) * mul;
      mul <<= 7;
      if (!(b & 0x80)) { complete = true; break; }
    }
    if (!complete) break;
    if (hl + rl > AC_RXBUF) {
      Serial.printf("[%u] Anycubic message too big (%u)\n", i, (unsigned)rl);
      closeConn(i, CONN_OFFLINE);
      return;
    }
    if (c.len < hl + rl) break;
    uint8_t hdr = c.buf[0];
    if ((hdr >> 4) == 3) {
      handlePublish(i, c.buf + hl, rl, hdr);
      if (((hdr >> 1) & 3) == 1 && rl >= 2) {   // QoS 1: acknowledge
        uint16_t tl = (c.buf[hl] << 8) | c.buf[hl + 1];
        if (2 + tl + 2 <= rl) {
          uint8_t pa[4] = { 0x40, 2, c.buf[hl + 2 + tl], c.buf[hl + 3 + tl] };
          c.tls->write(pa, 4);
        }
      }
    }
    size_t total = hl + rl;
    memmove(c.buf, c.buf + total, c.len - total);
    c.len -= total;
  }
  if (c.queryAt && millis() > c.queryAt) { c.queryAt = 0; publish(c, "info", "info", "query", "null"); }
  if (millis() - c.lastQuery > 30000) queryAll(c);
  if (millis() - c.lastPing > 30000) {
    const uint8_t ping[2] = { 0xC0, 0x00 };
    c.tls->write(ping, 2);
    c.lastPing = millis();
  }
  if (millis() - c.lastRx > (AC_KEEPALIVE + 30) * 1000UL) {
    Serial.printf("[%u] Anycubic: no data, reconnecting\n", i);
    closeConn(i, CONN_OFFLINE);
  }
}

// ---------------------------------------------------------------------
//  Photon (TCP 6000)
// ---------------------------------------------------------------------
// one request: answer without ",end" into out; false when the printer did not answer
static bool photonAsk(const char* ip, const char* req, char* out, size_t n) {
  WiFiClient t;
  if (!t.connect(ip, AC_PHOTON_PORT, 1500)) return false;
  t.print(req);
  size_t k = 0;
  uint32_t t0 = millis();
  out[0] = 0;
  while (millis() - t0 < 2500 && k < n - 1) {
    int av = t.available();
    if (av <= 0) { if (!t.connected()) break; delay(10); continue; }
    int r = t.read((uint8_t*)out + k, min((size_t)av, n - 1 - k));
    if (r > 0) k += r;
    out[k] = 0;
    if (strstr(out, ",end")) break;
  }
  t.stop();
  char* e = strstr(out, ",end");
  if (!e) return false;
  *e = 0;
  return true;
}

// splits "a,b,c" in place, trims spaces and line breaks
static int splitCsv(char* s, char* f[], int max) {
  int n = 0;
  char* p = s;
  while (n < max) {
    while (*p == ' ' || *p == '\r' || *p == '\n') p++;
    f[n++] = p;
    char* c = strchr(p, ',');
    char* end = c ? c : p + strlen(p);
    while (end > p && (end[-1] == ' ' || end[-1] == '\r' || end[-1] == '\n')) end--;
    if (!c) { *end = 0; break; }
    *end = 0;
    p = c + 1;
  }
  return n;
}

static void pollPhoton(uint8_t i, const PrinterConfig& pc) {
  AcConn& c = ac[i];
  c.lastPoll = millis();
  char buf[400];
  if (!c.askedSys) {
    if (photonAsk(pc.ip, "sysinfo", buf, sizeof(buf))) {
      char* f[8];
      int n = splitCsv(buf, f, 8);
      if (n >= 2 && !strcmp(f[0], "sysinfo")) {
        char code[16];
        anycubic_photon_code(f[1], code, sizeof(code));
        saveModel(i, code, n >= 4 ? f[3] : nullptr);
        Serial.printf("[%s] connected (Anycubic %s, firmware %s)\n", pc.name, f[1], n >= 3 ? f[2] : "?");
      }
      c.askedSys = true;
    }
  }
  if (!photonAsk(pc.ip, "getstatus", buf, sizeof(buf))) {
    if (g_state[i].conn != CONN_OFFLINE) Serial.printf("[%s] Anycubic Photon not reachable at %s\n", pc.name, pc.ip);
    setConn(i, CONN_OFFLINE);
    c.lastPoll = millis() + 7000;   // next try in 10 s
    return;
  }
  char* f[16];
  int n = splitCsv(buf, f, 16);
  if (n < 2 || strcmp(f[0], "getstatus")) return;
  const char* st = f[1];
  JobState js = !strcmp(st, "print") ? ST_RUNNING : !strcmp(st, "pause") ? ST_PAUSE : ST_UNKNOWN;
  bool free = !strcmp(st, "stop");
  HistoryEvent ev;
  bool ended;
  LOCK();
  PrinterState& s = g_state[i];
  s.resin = true;
  if (js != ST_UNKNOWN && n >= 8) {
    char* sl = strchr(f[2], '/');   // "name.pwmb/46.pwmb": the part before the slash is the file name
    if (sl) *sl = 0;
    setFile(i, s, f[2]);
    s.totalLayers = (int16_t)atoi(f[3]);
    s.percent = (int16_t)constrain(atoi(f[4]), 0, 100);
    c.lastPct = s.percent;
    s.layer = (int16_t)atoi(f[5]);
    long elapsed = atol(f[6]), remain = atol(f[7]);
    s.remainingMin = remain >= 0 ? (int16_t)min((remain + 59) / 60, 32000L) : -1;
    c.elapsedS = elapsed;
    time_t now = time(nullptr);
    if (!s.startTime && now > 1700000000 && elapsed >= 0) s.startTime = (uint32_t)(now - elapsed);
  }
  ended = applyJob(i, s, js, free, ev);
  s.hasData = true;
  s.conn = CONN_ONLINE;
  s.version++;
  UNLOCK();
  if (ended) history_queue(ev);
}

// ---------------------------------------------------------------------
//  Connection
// ---------------------------------------------------------------------
static void connectNow(uint8_t i, const PrinterConfig& pc) {
  AcConn& c = ac[i];
  c.lastAttempt = millis();
  IPAddress ip;
  if (!ip.fromString(pc.ip)) { closeConn(i, CONN_OFFLINE); c.retryMs = 60000; return; }
  bool kobra = false, photon = false;
  {
    WiFiClient probe;
    if (!anycubic_is_resin(pc.model)) kobra = probe.connect(ip, AC_HTTP_PORT, 700);
    probe.stop();
    if (!kobra) { photon = probe.connect(ip, AC_PHOTON_PORT, 700); probe.stop(); }
  }
  if (!kobra && !photon) {
    if (g_state[i].conn != CONN_OFFLINE) Serial.printf("[%s] Anycubic printer not reachable at %s\n", pc.name, pc.ip);
    closeConn(i, CONN_OFFLINE);
    c.retryMs = 10000;
    return;
  }
  if (g_state[i].conn != CONN_ONLINE && g_state[i].conn != CONN_AUTH) setConn(i, CONN_CONNECTING);
  if (photon) {
    c.photon = true;
    if (!anycubic_is_resin(pc.model)) saveModel(i, "AP", nullptr);
    c.up = true;
    c.retryMs = 5000;
    pollPhoton(i, pc);
    return;
  }
  if (!c.buf) c.buf = (uint8_t*)heap_caps_malloc(AC_RXBUF, MALLOC_CAP_SPIRAM);
  if (!c.buf) { Serial.printf("[%s] Anycubic: no memory\n", pc.name); c.retryMs = 30000; return; }
  connectKobra(i, pc);
}

static void runCommand(const AcCmd& cmd) {
  AcConn& c = ac[cmd.slot];
  if (!c.up) { Serial.printf("[%u] Anycubic: not connected for '%s'\n", cmd.slot, cmd.cmd); return; }
  bool pause = !strcmp(cmd.cmd, "pause"), resume = !strcmp(cmd.cmd, "resume"), stop = !strcmp(cmd.cmd, "stop");
  if (stop) c.stopSent = true;
  if (c.photon) {
    if (!pause && !resume && !stop) return;
    PrinterConfig pc;
    LOCK();
    pc = g_slots[cmd.slot].cfg;
    UNLOCK();
    char buf[64];
    bool ok = photonAsk(pc.ip, pause ? "gopause,end" : resume ? "goresume" : "gostop,end", buf, sizeof(buf));
    Serial.printf("[%u] Anycubic Photon command '%s' %s\n", cmd.slot, cmd.cmd, ok ? "sent" : "not answered");
    c.lastPoll = 0;   // read the status again now
    return;
  }
  if (pause || resume || stop) {
    publish(c, "print", "print", cmd.cmd, "{\"taskid\":\"-1\"}");
  } else if (!strncmp(cmd.cmd, "speed ", 6)) {
    char d[80];
    snprintf(d, sizeof(d), "{\"taskid\":\"-1\",\"settings\":{\"print_speed_mode\":%d}}", constrain(atoi(cmd.cmd + 6), 1, 3));
    publish(c, "print", "print", "update", d);
  } else if (!strncmp(cmd.cmd, "light ", 6)) {
    char d[80];
    snprintf(d, sizeof(d), "{\"type\":%u,\"status\":%d,\"brightness\":100}", c.lightType ? c.lightType : 2,
             atoi(cmd.cmd + 6) ? 1 : 0);
    publish(c, "light", "light", "control", d);
    c.queryAt = 0;
    publish(c, "light", "light", "query", "null");
  } else {
    return;
  }
  c.queryAt = millis() + 1500;   // ask for the new state
  Serial.printf("[%u] Anycubic command '%s' sent\n", cmd.slot, cmd.cmd);
}

void anycubic_command(uint8_t slot, const char* cmd) {
  AcCmd c;
  c.slot = slot;
  strlcpy(c.cmd, cmd, sizeof(c.cmd));
  if (acQ) xQueueSend(acQ, &c, 0);
}

static void acTask(void*) {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(20));
    AcCmd cmd;
    while (xQueueReceive(acQ, &cmd, 0) == pdTRUE)
      if (cmd.slot < MAX_PRINTERS) runCommand(cmd);
    if (WiFi.status() != WL_CONNECTED) {
      for (uint8_t i = 0; i < MAX_PRINTERS; i++) if (ac[i].up) closeConn(i, CONN_OFFLINE);
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    for (uint8_t i = 0; i < MAX_PRINTERS; i++) {
      PrinterConfig pc;
      bool used;
      uint8_t gen, brand;
      LOCK();
      used = g_slots[i].used;
      gen = g_slots[i].gen;
      brand = g_slots[i].brand;
      pc = g_slots[i].cfg;
      UNLOCK();
      AcConn& c = ac[i];
      if (gen != c.gen) {   // added / changed / removed: start fresh
        drop(c);
        uint8_t* buf = c.buf;
        c = AcConn();
        c.buf = buf;
        c.gen = gen;
      }
      if (!used || brand != BRAND_ANYCUBIC) {
        if (c.up) drop(c);
        continue;
      }
      if (c.up && c.photon) {
        if ((int32_t)(millis() - c.lastPoll) >= 3000) pollPhoton(i, pc);
      } else if (c.up && c.tls) {
        pumpKobra(i);
      } else if (millis() - c.lastAttempt >= c.retryMs) {
        connectNow(i, pc);
      }
    }
  }
}

void anycubic_start() {
  acQ = xQueueCreate(6, sizeof(AcCmd));
  if (xTaskCreatePinnedToCoreWithCaps(acTask, "anycubic", 12288, nullptr, 1, nullptr, 0, MALLOC_CAP_SPIRAM) != pdPASS)
    xTaskCreatePinnedToCore(acTask, "anycubic", 12288, nullptr, 1, nullptr, 0);
}
