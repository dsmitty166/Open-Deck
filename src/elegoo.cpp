// Elegoo printers over SDCP V3 ("Smart Device Control Protocol", by Chitu / CBD):
// Centauri Carbon (FDM) and the WiFi resin printers Saturn 3 Ultra / 4 Ultra / 4 Ultra 16K,
// Mars 5 / 5 Ultra. BETA: written from the published SDCP V3.0.0 documentation and the
// Home Assistant integration, not tested on a real printer yet.
// The Neptune 4 family and the OrangeStorm Giga run Klipper: they use moonraker.cpp.
//
// Local only, no account and no password:
//   UDP 3000       "M99999" -> JSON with Name, MachineName, MainboardID, MainboardIP ...
//   WebSocket      ws://<ip>:3030/websocket, text frames with JSON
//     requests     {"Id":..,"Data":{"Cmd":N,"Data":{..},"RequestID":..,"MainboardID":..,
//                   "TimeStamp":..,"From":0},"Topic":"sdcp/request/<MainboardID>"}
//     the printer  sdcp/status/<id> (pushed on every change), sdcp/attributes/<id>,
//                  sdcp/response/<id> (Ack of a request), sdcp/notice, sdcp/error
//     Cmd 0 status, 1 attributes, 129 pause, 130 stop, 131 resume,
//         386 camera stream on (camera.cpp), 403 control (print speed, light; Centauri Carbon)
//   "ping" (text) is answered with "pong".
// Not supported yet: Centauri Carbon 2 (MQTT with access code), older resin printers with
// SDCP over MQTT (Mars 4 Ultra, Saturn 3 Ultra with old firmware), preview images.
#include "model.h"
#include <WiFi.h>
#include <WiFiUdp.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <freertos/idf_additions.h>

#define EL_PORT   3030
#define EL_RXBUF  (24 * 1024)

struct ElConn {
  uint8_t  gen = 0xFF;
  WiFiClient* tcp = nullptr;
  bool     up = false;
  uint32_t lastAttempt = 0, retryMs = 0, lastRx = 0, lastPing = 0, lastReq = 0;
  uint8_t* raw = nullptr;
  size_t   rawLen = 0;
  uint8_t* msg = nullptr;
  size_t   msgLen = 0;
  bool     msgSkip = false;
  char     id[40] = "";          // "Id" from the UDP answer (sent back in every request)
  char     mb[40] = "";          // MainboardID
  char     file[128] = "";
  bool     resin = false;
  JobState lastJob = ST_UNKNOWN;
};
static ElConn el[MAX_PRINTERS];

struct ElCmd { uint8_t slot; char cmd[20]; };
static QueueHandle_t elQ;
static WiFiUDP udp;
static bool udpUp = false;

// ---------------------------------------------------------------------
//  Model codes
// ---------------------------------------------------------------------
void elegoo_model_code(const char* name, char* out, size_t n) {
  const char* c = "E";
  if (strcasestr(name, "centauri")) c = strstr(name, "2") ? "ECC2" : "ECC";
  else if (strcasestr(name, "saturn")) {
    if (strcasestr(name, "16k")) c = "ES4U16K";
    else if (strcasestr(name, "4 ultra") || strcasestr(name, "4ultra")) c = "ES4U";
    else if (strcasestr(name, "saturn 4") || strcasestr(name, "saturn4")) c = "ES4";
    else if (strcasestr(name, "3 ultra") || strcasestr(name, "3ultra")) c = "ES3U";
    else if (strcasestr(name, "saturn 3") || strcasestr(name, "saturn3")) c = "ES3";
    else c = "ES";
  } else if (strcasestr(name, "mars")) {
    if (strcasestr(name, "5 ultra") || strcasestr(name, "5ultra")) c = "EM5U";
    else if (strcasestr(name, "mars 5") || strcasestr(name, "mars5")) c = "EM5";
    else if (strcasestr(name, "4 ultra") || strcasestr(name, "4ultra")) c = "EM4U";
    else c = "EM";
  } else if (strcasestr(name, "jupiter")) c = "EJ";
  else if (strcasestr(name, "neptune")) {
    if (strcasestr(name, "max")) c = "EN4M";
    else if (strcasestr(name, "plus")) c = "EN4PL";
    else if (strcasestr(name, "pro")) c = "EN4P";
    else c = "EN4";
  } else if (strcasestr(name, "orangestorm") || strcasestr(name, "giga")) c = "EOS";
  strlcpy(out, c, n);
}
bool elegoo_is_klipper(const char* m) { return m && (!strncmp(m, "EN", 2) || !strcmp(m, "EOS")); }
bool elegoo_is_resin(const char* m) { return m && (!strncmp(m, "ES", 2) || !strncmp(m, "EM", 2) || !strncmp(m, "EJ", 2)); }

// ---------------------------------------------------------------------
//  WebSocket (client frames are masked)
// ---------------------------------------------------------------------
static bool sendFrame(ElConn& c, uint8_t opcode, const uint8_t* data, size_t len) {
  if (!c.tcp || !c.tcp->connected()) return false;
  uint8_t head[14];
  size_t h = 0;
  head[h++] = 0x80 | opcode;
  if (len < 126) head[h++] = 0x80 | len;
  else { head[h++] = 0x80 | 126; head[h++] = len >> 8; head[h++] = len & 0xFF; }
  uint32_t m = esp_random();
  uint8_t mask[4] = { (uint8_t)m, (uint8_t)(m >> 8), (uint8_t)(m >> 16), (uint8_t)(m >> 24) };
  memcpy(head + h, mask, 4);
  h += 4;
  uint8_t* out = (uint8_t*)malloc(h + len);
  if (!out) return false;
  memcpy(out, head, h);
  for (size_t k = 0; k < len; k++) out[h + k] = data[k] ^ mask[k & 3];
  bool ok = c.tcp->write(out, h + len) == h + len;
  free(out);
  return ok;
}
static bool sendText(ElConn& c, const char* s) { return sendFrame(c, 0x1, (const uint8_t*)s, strlen(s)); }

static bool handshake(ElConn& c, const char* ip) {
  c.tcp = new WiFiClient();
  if (!c.tcp->connect(ip, EL_PORT, 2000)) return false;
  uint8_t rnd[16];
  for (int k = 0; k < 16; k += 4) { uint32_t r = esp_random(); memcpy(rnd + k, &r, 4); }
  char key[32];
  size_t kl = 0;
  mbedtls_base64_encode((unsigned char*)key, sizeof(key), &kl, rnd, 16);
  key[kl] = 0;
  char req[256];
  snprintf(req, sizeof(req),
           "GET /websocket HTTP/1.1\r\nHost: %s:%u\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
           "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n", ip, EL_PORT, key);
  c.tcp->print(req);
  char hdr[512];
  size_t n = 0;
  uint32_t t0 = millis();
  while (millis() - t0 < 3000 && n < sizeof(hdr) - 1) {
    if (!c.tcp->available()) {
      if (!c.tcp->connected()) break;
      delay(5);
      continue;
    }
    hdr[n++] = c.tcp->read();
    hdr[n] = 0;
    if (n >= 4 && !memcmp(hdr + n - 4, "\r\n\r\n", 4)) break;
  }
  return n > 12 && strstr(hdr, " 101") != nullptr;
}

static void drop(ElConn& c) {
  if (c.tcp) { c.tcp->stop(); delete c.tcp; c.tcp = nullptr; }
  c.up = false;
  c.rawLen = c.msgLen = 0;
  c.msgSkip = false;
}

static void setConn(uint8_t i, ConnState st) {
  LOCK();
  if (g_state[i].conn != st) { g_state[i].conn = st; g_state[i].version++; }
  UNLOCK();
}

static void request(ElConn& c, int cmd, const char* dataJson = "{}") {
  char rid[17];
  snprintf(rid, sizeof(rid), "%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
  time_t now = time(nullptr);
  char j[512];
  snprintf(j, sizeof(j),
           "{\"Id\":\"%s\",\"Data\":{\"Cmd\":%d,\"Data\":%s,\"RequestID\":\"%s\",\"MainboardID\":\"%s\","
           "\"TimeStamp\":%lu,\"From\":0},\"Topic\":\"sdcp/request/%s\"}",
           c.id, cmd, dataJson, rid, c.mb, (unsigned long)now, c.mb);
  sendText(c, j);
  c.lastReq = millis();
}

// ---------------------------------------------------------------------
//  UDP: "M99999" -> printer info (also used by the network search, discover.cpp)
// ---------------------------------------------------------------------
static void udpOpen() {
  if (!udpUp) { udp.begin(32100); udpUp = true; }
}

// asks one printer; true when it answered (fills id, mainboard id, model code, name)
static bool askInfo(const char* ip, char* id, size_t idn, char* mb, size_t mbn, char* model, size_t mn, char* name,
                    size_t nn) {
  udpOpen();
  while (udp.parsePacket() > 0) udp.flush();   // old answers
  IPAddress a;
  if (!a.fromString(ip)) return false;
  udp.beginPacket(a, 3000);
  udp.write((const uint8_t*)"M99999", 6);
  udp.endPacket();
  uint32_t t0 = millis();
  static char buf[1024];
  while (millis() - t0 < 1200) {
    int len = udp.parsePacket();
    if (len <= 0) { delay(20); continue; }
    int r = udp.read((uint8_t*)buf, sizeof(buf) - 1);
    if (r <= 0) continue;
    buf[r] = 0;
    if (udp.remoteIP() != a) continue;
    JsonDocument doc;
    if (deserializeJson(doc, buf, r)) continue;
    JsonObjectConst d = doc["Data"]["Attributes"].is<JsonObjectConst>() ? doc["Data"]["Attributes"].as<JsonObjectConst>()
                                                                       : doc["Data"].as<JsonObjectConst>();
    if (d.isNull()) continue;
    strlcpy(id, doc["Id"] | "", idn);
    strlcpy(mb, d["MainboardID"] | "", mbn);
    elegoo_model_code(d["MachineName"] | "", model, mn);
    strlcpy(name, d["Name"] | (d["MachineName"] | "Elegoo"), nn);
    return true;
  }
  return false;
}

// ---------------------------------------------------------------------
//  Status
// ---------------------------------------------------------------------
static bool has(JsonObjectConst o, const char* k) { return !o[k].isNull(); }
static float num(JsonVariantConst v) {
  if (v.is<float>() || v.is<int>() || v.is<long>()) return v.as<float>();
  if (v.is<const char*>()) { const char* s = v.as<const char*>(); return *s ? atof(s) : NAN; }
  return NAN;
}

// PrintInfo.Status -> job state (resin and FDM printers number their steps differently)
static JobState mapState(bool resin, int machine, int ps) {
  if (resin) {
    switch (ps) {
      case 0: return machine == 1 ? ST_PREPARE : ST_IDLE;
      case 1: case 10: case 15: case 16: case 18: case 19: case 20: case 21: return ST_PREPARE;   // homing, checks, heating
      case 2: case 3: case 4: case 12: case 13: return ST_RUNNING;   // dropping, exposing, lifting, recovery
      case 5: case 6: return ST_PAUSE;
      case 7: case 8: return ST_FAILED;   // stopping / stopped
      case 9: return ST_FINISH;
      default: return machine == 1 ? ST_RUNNING : ST_IDLE;
    }
  }
  switch (ps) {   // Centauri Carbon
    case 0: return machine == 1 ? ST_PREPARE : ST_IDLE;
    case 1: case 10: case 11: case 15: case 16: case 17: case 18: case 19: case 20: case 21: case 22: case 23: case 24:
      return ST_PREPARE;   // homing, checks, leveling, preheating, resonance test, filament loading
    case 2: case 3: case 4: case 12: case 13: return ST_RUNNING;
    case 5: case 6: case 25: case 26: return ST_PAUSE;
    case 7: case 8: case 14: return ST_FAILED;   // stopped or error
    case 9: return ST_FINISH;
    default: return machine == 1 ? ST_RUNNING : ST_IDLE;
  }
}

static void applyStatus(uint8_t i, JsonObjectConst S) {
  ElConn& c = el[i];
  int machine = 0;
  if (S["CurrentStatus"].is<JsonArrayConst>()) machine = S["CurrentStatus"][0] | 0;
  else machine = S["CurrentStatus"] | 0;
  JsonObjectConst P = S["PrintInfo"];
  int ps = P["Status"] | 0;
  const char* file = P["Filename"] | "";
  bool newFile = strcmp(file, c.file) != 0;
  if (newFile) strlcpy(c.file, file, sizeof(c.file));

  HistoryEvent ev;
  bool ended = false;
  LOCK();
  PrinterState& s = g_state[i];
  auto setF = [&](JsonObjectConst o, const char* k, float& f) { if (has(o, k)) { float v = num(o[k]); if (!isnan(v)) f = v; } };
  s.resin = c.resin;
  if (c.resin) {
    setF(S, "TempOfUVLED", s.uvLed);
    setF(S, "TempOfTank", s.vat);
  } else {
    setF(S, "TempOfNozzle", s.nozzle);
    setF(S, "TempTargetNozzle", s.nozzleTarget);
    setF(S, "TempOfHotbed", s.bed);
    setF(S, "TempTargetHotbed", s.bedTarget);
  }
  if (has(S, "TempOfBox")) { float v = num(S["TempOfBox"]); if (!isnan(v) && v > 0) s.chamber = v; }
  JsonObjectConst F = S["CurrentFanSpeed"];
  if (!F.isNull()) {
    if (has(F, "ModelFan")) s.fanPart = (int8_t)constrain((int)num(F["ModelFan"]), 0, 100);
    if (has(F, "AuxiliaryFan")) s.fanAux = (int8_t)constrain((int)num(F["AuxiliaryFan"]), 0, 100);
    if (has(F, "BoxFan")) s.fanChamber = (int8_t)constrain((int)num(F["BoxFan"]), 0, 100);
  }
  if (S["LightStatus"].is<JsonObjectConst>() && has(S["LightStatus"], "SecondLight"))
    s.light = num(S["LightStatus"]["SecondLight"]) > 0 ? 1 : 0;
  if (has(P, "PrintSpeedPct")) {
    float f = num(P["PrintSpeedPct"]);
    s.speedLevel = f <= 60 ? 1 : f <= 110 ? 2 : f <= 140 ? 3 : 4;
  }
  s.printError = (uint32_t)(P["ErrorNumber"] | 0);

  JobState js = mapState(c.resin, machine, ps);
  if (js != ST_IDLE) {
    int cl = P["CurrentLayer"] | -1, tl = P["TotalLayer"] | -1;
    s.layer = cl;
    s.totalLayers = tl;
    float pr = num(P["Progress"]);
    if (isnan(pr) && tl > 0 && cl >= 0) pr = 100.0f * cl / tl;
    if (!isnan(pr)) s.percent = (int16_t)constrain((int)(pr + 0.5f), 0, 100);
    if (js == ST_FINISH) s.percent = 100;
    // time: resin printers count milliseconds, the Centauri Carbon seconds
    double cur = num(P["CurrentTicks"]), tot = num(P["TotalTicks"]);
    double unit = c.resin ? 1000.0 : 1.0;
    if (!c.resin && tot > 30.0 * 86400) unit = 1000.0;
    if (!isnan(cur) && !isnan(tot) && tot > 0 && jobActive(js)) {
      long rem = (long)((tot - cur) / unit);
      s.remainingMin = rem >= 0 ? (int16_t)((rem + 59) / 60) : -1;
    }
    // start time once per job (a value computed again every time would change the job key)
    time_t now = time(nullptr);
    if ((newFile || !s.startTime) && jobActive(js) && now > 1700000000 && !isnan(cur))
      s.startTime = (uint32_t)(now - (time_t)(cur / unit));
  } else {
    s.layer = s.totalLayers = -1;
    s.remainingMin = -1;
  }
  if (newFile) {
    const char* base = strrchr(file, '/');
    base = base ? base + 1 : file;
    strlcpy(s.subtask, base, sizeof(s.subtask));
    cleanModelName(base, s.model, sizeof(s.model));
    s.gcodeFile[0] = 0;   // no preview images yet
    if (!file[0]) s.startTime = 0;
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
  s.conn = CONN_ONLINE;
  s.version++;
  UNLOCK();
  if (ended) history_queue(ev);
}

static void applyAttributes(uint8_t i, JsonObjectConst A) {
  ElConn& c = el[i];
  const char* mb = A["MainboardID"] | "";
  if (mb[0]) strlcpy(c.mb, mb, sizeof(c.mb));
  char code[16] = "";
  const char* mn = A["MachineName"] | "";
  if (mn[0]) elegoo_model_code(mn, code, sizeof(code));
  LOCK();
  if (code[0] && strcmp(code, "E") && strcmp(g_slots[i].cfg.model, code)) {
    strlcpy(g_slots[i].cfg.model, code, sizeof(g_slots[i].cfg.model));
    g_ipChanged = true;   // saves the config
  }
  if (mb[0] && strcmp(g_slots[i].cfg.serial, mb)) {
    strlcpy(g_slots[i].cfg.serial, mb, sizeof(g_slots[i].cfg.serial));
    g_ipChanged = true;
  }
  c.resin = elegoo_is_resin(g_slots[i].cfg.model);
  UNLOCK();
}

static void handleText(uint8_t i, char* t, size_t len) {
  if (len == 4 && !memcmp(t, "pong", 4)) return;
  JsonDocument doc;
  if (deserializeJson(doc, t, len)) return;
  JsonObjectConst o = doc.as<JsonObjectConst>();
  if (o.isNull()) return;
#if DEBUG_MQTT
  Serial.printf("[%u] elegoo %u bytes: %.*s\n", i, (unsigned)len, (int)min(len, (size_t)400), t);
#endif
  const char* topic = o["Topic"] | "";
  if (o["Status"].is<JsonObjectConst>()) applyStatus(i, o["Status"]);
  else if (o["Attributes"].is<JsonObjectConst>()) applyAttributes(i, o["Attributes"]);
  else if (strstr(topic, "/response/")) {
    int cmd = o["Data"]["Cmd"] | -1, ack = o["Data"]["Data"]["Ack"] | 0;
    if (cmd > 1) Serial.printf("[%u] Elegoo: command %d -> Ack %d\n", i, cmd, ack);
  } else if (strstr(topic, "/error/") || strstr(topic, "/notice/")) {
    Serial.printf("[%u] Elegoo %s: %.*s\n", i, topic, (int)min(len, (size_t)200), t);
  }
}

// ---------------------------------------------------------------------
//  Connection
// ---------------------------------------------------------------------
static void closeConn(uint8_t i, ConnState st) {
  drop(el[i]);
  setConn(i, st);
}

static void connectNow(uint8_t i, const PrinterConfig& pc) {
  ElConn& c = el[i];
  c.lastAttempt = millis();
  if (!c.raw) c.raw = (uint8_t*)heap_caps_malloc(EL_RXBUF, MALLOC_CAP_SPIRAM);
  if (!c.msg) c.msg = (uint8_t*)heap_caps_malloc(EL_RXBUF, MALLOC_CAP_SPIRAM);
  if (!c.raw || !c.msg) { Serial.printf("[%s] Elegoo: no memory\n", pc.name); c.retryMs = 30000; return; }
  IPAddress ip;
  if (!ip.fromString(pc.ip)) { closeConn(i, CONN_OFFLINE); c.retryMs = 60000; return; }
  bool open3030, open7125 = false;
  {
    WiFiClient probe;
    open3030 = probe.connect(ip, EL_PORT, 700);
    probe.stop();
    if (!open3030) { open7125 = probe.connect(ip, 7125, 700); probe.stop(); }
  }
  if (!open3030 && open7125) {
    // no SDCP but Moonraker: a Neptune 4 / OrangeStorm Giga (Klipper) -> moonraker.cpp takes over
    Serial.printf("[%s] Elegoo: Klipper (Moonraker) printer, using Moonraker\n", pc.name);
    LOCK();
    strlcpy(g_slots[i].cfg.model, "EN4", sizeof(g_slots[i].cfg.model));
    g_ipChanged = true;
    UNLOCK();
    return;
  }
  if (!open3030) {
    if (g_state[i].conn != CONN_OFFLINE) Serial.printf("[%s] Elegoo printer not reachable at %s\n", pc.name, pc.ip);
    closeConn(i, CONN_OFFLINE);
    c.retryMs = 10000;
    return;
  }
  if (g_state[i].conn != CONN_ONLINE) setConn(i, CONN_CONNECTING);
  // ids for the requests: from the UDP answer (MainboardID is also saved in the config)
  char model[16] = "", name[32] = "";
  if (!c.mb[0]) strlcpy(c.mb, pc.serial, sizeof(c.mb));
  if (askInfo(pc.ip, c.id, sizeof(c.id), c.mb, sizeof(c.mb), model, sizeof(model), name, sizeof(name))) {
    LOCK();
    if (strcmp(model, "E") && strcmp(g_slots[i].cfg.model, model)) {
      strlcpy(g_slots[i].cfg.model, model, sizeof(g_slots[i].cfg.model));
      g_ipChanged = true;
    }
    UNLOCK();
  }
  c.resin = elegoo_is_resin(model[0] && strcmp(model, "E") ? model : pc.model);
  if (!handshake(c, pc.ip)) {
    Serial.printf("[%s] Elegoo WebSocket refused\n", pc.name);
    closeConn(i, CONN_OFFLINE);
    c.retryMs = 15000;
    return;
  }
  c.up = true;
  c.rawLen = c.msgLen = 0;
  c.lastRx = c.lastPing = millis();
  c.retryMs = 5000;
  request(c, 1);   // attributes (model, mainboard id)
  request(c, 0);   // status
  Serial.printf("[%s] connected (Elegoo SDCP%s), mainboard %s\n", pc.name, c.resin ? ", resin" : "", c.mb[0] ? c.mb : "?");
}

static void pumpNow(uint8_t i) {
  ElConn& c = el[i];
  if (!c.tcp->connected()) { closeConn(i, CONN_OFFLINE); return; }
  int av;
  while ((av = c.tcp->available()) > 0 && c.rawLen < EL_RXBUF) {
    int r = c.tcp->read(c.raw + c.rawLen, min((size_t)av, EL_RXBUF - c.rawLen));
    if (r <= 0) break;
    c.rawLen += r;
    c.lastRx = millis();
  }
  for (;;) {
    if (c.rawLen < 2) break;
    uint8_t b0 = c.raw[0], b1 = c.raw[1];
    size_t hl = 2;
    uint64_t pl = b1 & 0x7F;
    if (pl == 126) { if (c.rawLen < 4) break; pl = (c.raw[2] << 8) | c.raw[3]; hl = 4; }
    else if (pl == 127) {
      if (c.rawLen < 10) break;
      pl = 0;
      for (int k = 0; k < 8; k++) pl = (pl << 8) | c.raw[2 + k];
      hl = 10;
    }
    if (b1 & 0x80) hl += 4;
    if (hl + pl > EL_RXBUF) {
      Serial.printf("[%u] Elegoo message too big (%u), reconnecting\n", i, (unsigned)pl);
      closeConn(i, CONN_OFFLINE);
      return;
    }
    if (c.rawLen < hl + pl) break;
    uint8_t op = b0 & 0x0F;
    bool fin = b0 & 0x80;
    const uint8_t* p = c.raw + hl;
    if (op == 0x8) { closeConn(i, CONN_OFFLINE); return; }
    if (op == 0x9) sendFrame(c, 0xA, p, (size_t)pl);
    else if (op == 0x1 || op == 0x2 || op == 0x0) {
      if (op != 0x0) { c.msgLen = 0; c.msgSkip = false; }
      if (!c.msgSkip && c.msgLen + pl < EL_RXBUF) {
        memcpy(c.msg + c.msgLen, p, (size_t)pl);
        c.msgLen += pl;
      } else {
        c.msgSkip = true;
      }
      if (fin) {
        if (!c.msgSkip) { c.msg[c.msgLen] = 0; handleText(i, (char*)c.msg, c.msgLen); }
        c.msgLen = 0;
        c.msgSkip = false;
      }
    }
    size_t total = hl + (size_t)pl;
    memmove(c.raw, c.raw + total, c.rawLen - total);
    c.rawLen -= total;
  }
  // the printer pushes changes; ask for the full status now and then, keep the link alive
  if (millis() - c.lastReq > 10000) request(c, 0);
  if (millis() - c.lastPing > 20000) { sendText(c, "ping"); c.lastPing = millis(); }
  if (millis() - c.lastRx > 45000) {
    Serial.printf("[%u] Elegoo: no data, reconnecting\n", i);
    closeConn(i, CONN_OFFLINE);
  }
}

static void runCommand(const ElCmd& cmd) {
  ElConn& c = el[cmd.slot];
  if (!c.up) { Serial.printf("[%u] Elegoo: not connected for '%s'\n", cmd.slot, cmd.cmd); return; }
  if (!strcmp(cmd.cmd, "pause")) request(c, 129);
  else if (!strcmp(cmd.cmd, "stop")) request(c, 130);
  else if (!strcmp(cmd.cmd, "resume")) request(c, 131);
  else if (!strncmp(cmd.cmd, "speed ", 6)) {
    char d[40];
    snprintf(d, sizeof(d), "{\"PrintSpeedPct\":%d}", atoi(cmd.cmd + 6));
    request(c, 403, d);
  } else if (!strncmp(cmd.cmd, "light ", 6)) {
    char d[80];
    snprintf(d, sizeof(d), "{\"LightStatus\":{\"SecondLight\":%d,\"RgbLight\":[0,0,0]}}", atoi(cmd.cmd + 6) ? 1 : 0);
    request(c, 403, d);
  } else if (!strcmp(cmd.cmd, "video 1")) {
    request(c, 386, "{\"Enable\":1}");   // never switched off: the slicer may be watching too
  } else {
    return;
  }
  Serial.printf("[%u] Elegoo command '%s' sent\n", cmd.slot, cmd.cmd);
}

void elegoo_command(uint8_t slot, const char* cmd) {
  ElCmd c;
  c.slot = slot;
  strlcpy(c.cmd, cmd, sizeof(c.cmd));
  if (elQ) xQueueSend(elQ, &c, 0);
}

static void elTask(void*) {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(20));
    ElCmd cmd;
    while (xQueueReceive(elQ, &cmd, 0) == pdTRUE)
      if (cmd.slot < MAX_PRINTERS) runCommand(cmd);
    if (WiFi.status() != WL_CONNECTED) {
      for (uint8_t i = 0; i < MAX_PRINTERS; i++) if (el[i].tcp) closeConn(i, CONN_OFFLINE);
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
      ElConn& c = el[i];
      if (gen != c.gen) {   // added / changed / removed: start fresh
        drop(c);
        uint8_t* raw = c.raw;
        uint8_t* msg = c.msg;
        c = ElConn();
        c.raw = raw;
        c.msg = msg;
        c.gen = gen;
      }
      if (!used || brand != BRAND_ELEGOO || elegoo_is_klipper(pc.model)) {
        if (c.tcp) drop(c);
        continue;
      }
      if (c.up && c.tcp) pumpNow(i);
      else if (millis() - c.lastAttempt >= c.retryMs) connectNow(i, pc);
    }
  }
}

void elegoo_start() {
  elQ = xQueueCreate(6, sizeof(ElCmd));
  if (xTaskCreatePinnedToCoreWithCaps(elTask, "elegoo", 8192, nullptr, 1, nullptr, 0, MALLOC_CAP_SPIRAM) != pdPASS)
    xTaskCreatePinnedToCore(elTask, "elegoo", 8192, nullptr, 1, nullptr, 0);
}
