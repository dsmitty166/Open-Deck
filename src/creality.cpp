// Creality printers with Creality OS (Klipper based): K1 / K1C / K1 Max / K1 SE, K2 / K2 Pro /
// K2 Plus, Creality Hi, Ender-3 V3 KE / Plus, SparkX i7.
//
// Local only, no account: the printer serves a plain WebSocket (no TLS, no password)
//   - port 9999, path "/"     K1 / K2 / Hi / Ender-3 V3 (subprotocol "wsslicer")
//   - port 80,  path "/ws"    some newer models (SparkX); tried when 9999 is closed
// It pushes JSON objects with only the keys that changed, e.g.
//   {"nozzleTemp":"215.3","targetNozzleTemp":220,"printProgress":42,"state":1,...}
// and sends {"ModeCode":"heart_beat"} now and then, which is answered with the text "ok".
// Requests and commands:  {"method":"get","params":{"ReqPrinterPara":1}}
//                         {"method":"set","params":{"pause":1}}  (0 = resume), {"stop":1},
//                         {"lightSw":0|1}, {"setFeedratePct":100}
// Runs inside the network task (net.cpp), one connection per printer.
#include "model.h"
#include <WiFi.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <mbedtls/base64.h>

#define CR_RXBUF (48 * 1024)   // biggest message we keep (status frames are a few KB)

struct CrConn {
  WiFiClient* tcp = nullptr;
  bool     up = false;
  uint32_t lastAttempt = 0, retryMs = 0, lastRx = 0, lastGet = 0;
  uint8_t* raw = nullptr;      // bytes from the socket, not yet split into frames
  size_t   rawLen = 0;
  uint8_t* msg = nullptr;      // message being assembled (frames can be fragmented)
  size_t   msgLen = 0;
  bool     msgSkip = false;    // current message too big: drop it
  uint16_t port = 9999;
  bool     altPath = false;    // "/ws" on port 80
  // raw values the job state is derived from (messages only carry what changed)
  int      st = -1, progress = -1, selfTest = 0;
  bool     chamber = false;    // maxBoxTemp > 0: the printer has a chamber sensor
  long     leftSec = -1;
  char     file[128] = "";
  JobState lastJob = ST_UNKNOWN;
};
static CrConn cr[MAX_PRINTERS];

// ---------------------------------------------------------------------
//  WebSocket (RFC 6455, client side: frames to the server are masked)
// ---------------------------------------------------------------------
static bool sendFrame(CrConn& c, uint8_t opcode, const uint8_t* data, size_t len) {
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
static bool sendText(CrConn& c, const char* s) { return sendFrame(c, 0x1, (const uint8_t*)s, strlen(s)); }

static bool handshake(CrConn& c, const char* ip, uint16_t port, const char* path, bool subproto) {
  c.tcp = new WiFiClient();
  if (!c.tcp->connect(ip, port, 2000)) return false;
  uint8_t rnd[16];
  for (int k = 0; k < 16; k += 4) { uint32_t r = esp_random(); memcpy(rnd + k, &r, 4); }
  char key[32];
  size_t kl = 0;
  mbedtls_base64_encode((unsigned char*)key, sizeof(key), &kl, rnd, 16);
  key[kl] = 0;
  char req[320];
  snprintf(req, sizeof(req),
           "GET %s HTTP/1.1\r\nHost: %s:%u\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
           "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n%s\r\n",
           path, ip, port, key, subproto ? "Sec-WebSocket-Protocol: wsslicer\r\n" : "");
  c.tcp->print(req);
  // response header (up to the empty line)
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

static void drop(CrConn& c) {
  if (c.tcp) { c.tcp->stop(); delete c.tcp; c.tcp = nullptr; }
  c.up = false;
  c.rawLen = c.msgLen = 0;
  c.msgSkip = false;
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

static JobState deriveJob(const CrConn& c) {
  if (!c.file[0]) return ST_IDLE;
  // paused / stopped first: a SparkX that stops for a problem during its pre-print checks
  // reports state 5 while withSelfTest is still running (head parked, nozzle off)
  if (c.st == 5) return ST_PAUSE;
  if (c.st == 4) return ST_FAILED;
  if (c.selfTest > 0 && c.selfTest < 100) return ST_PREPARE;
  bool finishing = (c.st == 1 || c.st == 5) && c.leftSec > 0;
  if (c.progress >= 100 && !finishing) return ST_FINISH;
  switch (c.st) {
    case 1: return ST_RUNNING;
    case 5: return ST_PAUSE;
    case 4: return ST_FAILED;    // stopped / cancelled
    case 2: return ST_FINISH;
    case 0: case 7: case 9: return ST_PREPARE;
    default: return ST_IDLE;
  }
}

static void applyStatus(uint8_t i, JsonObjectConst o) {
  CrConn& c = cr[i];
  if (has(o, "state")) c.st = (int)num(o["state"]);
  if (has(o, "printFileName")) strlcpy(c.file, o["printFileName"] | "", sizeof(c.file));
  if (has(o, "printProgress")) c.progress = (int)num(o["printProgress"]);
  else if (has(o, "dProgress")) c.progress = (int)num(o["dProgress"]);
  if (has(o, "withSelfTest")) c.selfTest = (int)num(o["withSelfTest"]);
  if (has(o, "printLeftTime")) c.leftSec = (long)num(o["printLeftTime"]);
  if (has(o, "maxBoxTemp")) c.chamber = num(o["maxBoxTemp"]) > 0;
  // error report: {"err":{"errcode":2012,"key":...,"value":"..."}} - logged so that the codes
  // can be translated into text later (the printer shows the text on its own screen)
  long errcode = -1;
  if (o["err"].is<JsonObjectConst>()) {
    errcode = (long)num(o["err"]["errcode"]);
    if (errcode > 0)
      Serial.printf("[%u] Creality error %ld (key %ld, value '%s')\n", i, errcode, (long)num(o["err"]["key"]),
                    o["err"]["value"] | "");
  }

  HistoryEvent ev;
  bool ended = false;
  char model[16] = "";
  LOCK();
  PrinterState& s = g_state[i];
  auto setF = [&](const char* k, float& f) { if (has(o, k)) { float v = num(o[k]); if (!isnan(v)) f = v; } };
  auto setI8 = [&](const char* k, int8_t& v) { if (has(o, k)) { float f = num(o[k]); if (!isnan(f)) v = (int8_t)constrain((int)f, -1, 100); } };
  setF("nozzleTemp", s.nozzle);
  setF("targetNozzleTemp", s.nozzleTarget);
  setF("bedTemp0", s.bed);
  setF("targetBedTemp0", s.bedTarget);
  if (c.chamber) setF("boxTemp", s.chamber);   // printers without a chamber report 0
  setI8("modelFanPct", s.fanPart);
  setI8("auxiliaryFanPct", s.fanAux);
  setI8("caseFanPct", s.fanChamber);
  if (has(o, "lightSw")) s.light = num(o["lightSw"]) > 0 ? 1 : 0;
  if (errcode >= 0) s.printError = (uint32_t)errcode;   // 0 = no error
  if (has(o, "curFeedratePct")) {
    float f = num(o["curFeedratePct"]);
    s.speedLevel = f <= 60 ? 1 : f <= 110 ? 2 : f <= 140 ? 3 : 4;
  }
  if (has(o, "layer")) s.layer = (int16_t)num(o["layer"]);
  if (has(o, "TotalLayer")) s.totalLayers = (int16_t)num(o["TotalLayer"]);
  if (c.leftSec >= 0) s.remainingMin = (int16_t)((c.leftSec + 59) / 60);
  if (has(o, "printJobTime")) {
    time_t now = time(nullptr);
    long jt = (long)num(o["printJobTime"]);
    if (now > 1700000000 && jt > 0) s.startTime = (uint32_t)(now - jt);
  }
  if (has(o, "model")) strlcpy(model, o["model"] | "", sizeof(model));
  // job
  const char* base = strrchr(c.file, '/');
  base = base ? base + 1 : c.file;
  strlcpy(s.gcodeFile, c.file, sizeof(s.gcodeFile));
  strlcpy(s.subtask, base, sizeof(s.subtask));
  cleanModelName(base, s.model, sizeof(s.model));
  if (c.progress >= 0) s.percent = (int16_t)constrain(c.progress, 0, 100);
  JobState js = deriveJob(c);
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
  if (js != ST_UNKNOWN) c.lastJob = js;
  s.state = js;
  s.hasData = true;
  s.conn = CONN_ONLINE;
  s.version++;
  // the printer tells its model ("K1C", "SPARKX i7"): keep it for the settings page
  if (model[0] && strcmp(g_slots[i].cfg.model, model)) {
    strlcpy(g_slots[i].cfg.model, model, sizeof(g_slots[i].cfg.model));
    g_ipChanged = true;   // saves the config
  }
  UNLOCK();
  if (ended) history_queue(ev);
}

static void handleText(uint8_t i, char* t, size_t len) {
  CrConn& c = cr[i];
  if (len == 2 && t[0] == 'o' && t[1] == 'k') return;
  JsonDocument doc;
  if (deserializeJson(doc, t, len)) return;
  JsonObjectConst o = doc.as<JsonObjectConst>();
  if (o.isNull()) return;
  if (!strcmp(o["ModeCode"] | "", "heart_beat")) { sendText(c, "ok"); return; }
#if DEBUG_MQTT
  Serial.printf("[%u] creality %u bytes: %.*s\n", i, (unsigned)len, (int)min(len, (size_t)400), t);
#endif
  applyStatus(i, o);
}

// ---------------------------------------------------------------------
//  Connection handling (called from the network task)
// ---------------------------------------------------------------------
static void setConn(uint8_t i, ConnState st) {
  LOCK();
  if (g_state[i].conn != st) { g_state[i].conn = st; g_state[i].version++; }
  UNLOCK();
}

void cr_close(uint8_t i, ConnState st) {
  drop(cr[i]);
  setConn(i, st);
}

void cr_reset(uint8_t i) {
  CrConn& c = cr[i];
  if (c.tcp) drop(c);
  c.retryMs = 0;
  c.lastAttempt = 0;
  c.st = c.progress = -1;
  c.selfTest = 0;
  c.chamber = false;
  c.leftSec = -1;
  c.file[0] = 0;
  c.lastJob = ST_UNKNOWN;
}

static void connectNow(uint8_t i, const PrinterConfig& pc) {
  CrConn& c = cr[i];
  c.lastAttempt = millis();
  if (!c.raw) c.raw = (uint8_t*)heap_caps_malloc(CR_RXBUF, MALLOC_CAP_SPIRAM);
  if (!c.msg) c.msg = (uint8_t*)heap_caps_malloc(CR_RXBUF, MALLOC_CAP_SPIRAM);
  if (!c.raw || !c.msg) { Serial.printf("[%s] Creality: no memory\n", pc.name); c.retryMs = 30000; return; }
  IPAddress ip;
  if (!ip.fromString(pc.ip)) { cr_close(i, CONN_OFFLINE); c.retryMs = 60000; return; }
  // quick check first: a switched-off printer must not block the task for long
  bool p9999, p80 = false;
  {
    WiFiClient probe;
    p9999 = probe.connect(ip, 9999, 700);
    probe.stop();
    if (!p9999) { p80 = probe.connect(ip, 80, 700); probe.stop(); }
  }
  if (!p9999 && !p80) {
    if (g_state[i].conn != CONN_OFFLINE) Serial.printf("[%s] Creality printer not reachable at %s\n", pc.name, pc.ip);
    cr_close(i, CONN_OFFLINE);
    c.retryMs = 10000;
    return;
  }
  if (g_state[i].conn != CONN_ONLINE) setConn(i, CONN_CONNECTING);
  bool ok = p9999 ? handshake(c, pc.ip, 9999, "/", true) : false;
  if (!ok && p9999) { drop(c); ok = handshake(c, pc.ip, 9999, "/", false); }   // without subprotocol
  if (!ok) { drop(c); ok = handshake(c, pc.ip, 80, "/ws", false); }
  if (!ok) {
    Serial.printf("[%s] Creality WebSocket refused\n", pc.name);
    cr_close(i, CONN_OFFLINE);
    c.retryMs = 15000;
    return;
  }
  c.up = true;
  c.rawLen = c.msgLen = 0;
  c.lastRx = c.lastGet = millis();
  c.retryMs = 5000;
  sendText(c, "{\"method\":\"get\",\"params\":{\"ReqPrinterPara\":1}}");
  Serial.printf("[%s] connected (Creality), free internal %u\n", pc.name, heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

static void pumpNow(uint8_t i) {
  CrConn& c = cr[i];
  if (!c.tcp->connected()) { cr_close(i, CONN_OFFLINE); return; }
  int av;
  while ((av = c.tcp->available()) > 0 && c.rawLen < CR_RXBUF) {
    int r = c.tcp->read(c.raw + c.rawLen, min((size_t)av, CR_RXBUF - c.rawLen));
    if (r <= 0) break;
    c.rawLen += r;
    c.lastRx = millis();
  }
  // frames from the server are not masked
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
    if (b1 & 0x80) hl += 4;   // (masked frames from a server are not expected)
    if (hl + pl > CR_RXBUF) {   // a giant message (file list ...): we never ask for those
      Serial.printf("[%u] Creality message too big (%u), reconnecting\n", i, (unsigned)pl);
      cr_close(i, CONN_OFFLINE);
      return;
    }
    if (c.rawLen < hl + pl) break;
    uint8_t op = b0 & 0x0F;
    bool fin = b0 & 0x80;
    const uint8_t* p = c.raw + hl;
    if (op == 0x8) { cr_close(i, CONN_OFFLINE); return; }               // close
    if (op == 0x9) sendFrame(c, 0xA, p, (size_t)pl);                    // ping -> pong
    else if (op == 0x1 || op == 0x2 || op == 0x0) {
      if (op != 0x0) { c.msgLen = 0; c.msgSkip = false; }
      if (!c.msgSkip && c.msgLen + pl < CR_RXBUF) {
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
  // ask for the full status regularly (also keeps the link alive)
  if (millis() - c.lastGet > 5000) {
    sendText(c, "{\"method\":\"get\",\"params\":{\"ReqPrinterPara\":1}}");
    c.lastGet = millis();
  }
  if (millis() - c.lastRx > 30000) {
    Serial.printf("[%u] Creality: no data, reconnecting\n", i);
    cr_close(i, CONN_OFFLINE);
  }
}

// one step for printer i: connect when due, otherwise read
void cr_tick(uint8_t i, const PrinterConfig& pc) {
  CrConn& c = cr[i];
  if (c.up && c.tcp) pumpNow(i);
  else if (millis() - c.lastAttempt >= c.retryMs) connectNow(i, pc);
}

bool cr_command(uint8_t i, const char* json) {
  CrConn& c = cr[i];
  return c.up && sendText(c, json);
}
