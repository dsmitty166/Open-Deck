// Network task: printer search (SSDP), one MQTT-over-TLS connection per printer,
// status parsing and commands. Runs on core 0; the UI only reads g_state under LOCK.
#include "model.h"
#include <WiFi.h>
#include <WiFiUdp.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <freertos/idf_additions.h>

#define RXBUF        (128 * 1024)   // biggest MQTT message we accept (full H2D report is ~40 KB)
#define KEEPALIVE_S  60

struct Conn {
  WiFiClientSecure* tls = nullptr;
  uint8_t  gen = 0xFF;
  bool     mqtt = false;
  uint32_t lastAttempt = 0, lastRx = 0, lastPing = 0, retryMs = 0;
  uint8_t* buf = nullptr;
  size_t   len = 0;
  JobState lastJob = ST_UNKNOWN;
};

struct Cmd {
  uint8_t slot;
  char    json[240];
};

static Conn          conns[MAX_PRINTERS];
static QueueHandle_t cmdQ;
static JsonDocument  filter;
static WiFiUDP       udpBc, udpMc;

bool net_wifi_connected() { return WiFi.status() == WL_CONNECTED; }

void net_command(uint8_t slot, const char* json) {
  Cmd c;
  c.slot = slot;
  strlcpy(c.json, json, sizeof(c.json));
  xQueueSend(cmdQ, &c, 0);
}

// =====================================================================
//  Report parsing (A1/P1 send only changes, so every field is optional)
// =====================================================================
static int jInt(JsonVariantConst v, int def) {
  if (v.is<int>())         return v.as<int>();
  if (v.is<float>())       return (int)v.as<float>();
  if (v.is<const char*>()) return atoi(v.as<const char*>());
  return def;
}
static long jLong(JsonVariantConst v, long def) {
  if (v.is<long>())        return v.as<long>();
  if (v.is<const char*>()) return atol(v.as<const char*>());
  return def;
}
static float jFloat(JsonVariantConst v) {
  if (v.is<float>() || v.is<int>()) return v.as<float>();
  if (v.is<const char*>())          return atof(v.as<const char*>());
  return NAN;
}

static JobState parseState(const char* s) {
  if (!s) return ST_UNKNOWN;
  if (!strcmp(s, "RUNNING")) return ST_RUNNING;
  if (!strcmp(s, "PREPARE") || !strcmp(s, "SLICING")) return ST_PREPARE;
  if (!strcmp(s, "PAUSE"))   return ST_PAUSE;
  if (!strcmp(s, "FINISH"))  return ST_FINISH;
  if (!strcmp(s, "FAILED"))  return ST_FAILED;
  return ST_IDLE;
}

static uint32_t parseColor(const char* hex) {
  if (!hex || strlen(hex) < 6) return 0;
  char b[7];
  memcpy(b, hex, 6);
  b[6] = 0;
  return strtoul(b, nullptr, 16);
}

static Tray* trayFor(PrinterState& s, int ams, int slot) {
  if (ams < 0 || ams > 255 || slot < 0 || slot > 255) return nullptr;
  for (uint8_t i = 0; i < s.trayCount; i++)
    if (s.trays[i].ams == ams && s.trays[i].slot == slot) return &s.trays[i];
  if (s.trayCount >= MAX_TRAYS) return nullptr;
  Tray& t = s.trays[s.trayCount++];
  memset(&t, 0, sizeof(t));
  t.ams = ams;
  t.slot = slot;
  t.remain = -1;
  return &t;
}

static void applyTray(PrinterState& s, int ams, JsonObjectConst tray) {
  Tray* t = trayFor(s, ams, jInt(tray["id"], -1));
  if (!t) return;
  if (tray.size() <= 1 && !tray["id"].isNull()) { t->present = false; return; }   // empty slot
  JsonVariantConst v = tray["tray_type"];
  if (v.is<const char*>()) {
    strlcpy(t->type, v.as<const char*>(), sizeof(t->type));
    t->present = t->type[0] != 0;
  }
  v = tray["tray_color"];
  if (v.is<const char*>()) t->color = parseColor(v.as<const char*>());
  v = tray["remain"];
  if (!v.isNull()) t->remain = (int8_t)constrain(jInt(v, -1), -1, 100);
}

static AmsUnit* amsFor(PrinterState& s, int id) {
  for (uint8_t i = 0; i < s.amsCount; i++)
    if (s.ams[i].id == id) return &s.ams[i];
  if (s.amsCount >= MAX_AMS || id < 0 || id > 255) return nullptr;
  AmsUnit& a = s.ams[s.amsCount++];
  a.id = id;
  a.humidity = -1;
  a.humidityIsLevel = false;
  a.temp = -1000;
  return &a;
}

// packed temperatures of the H2 series: (target << 16) | current
static void unpackTemp(long v, float& cur, float& target) {
  cur = (float)(v & 0xFFFF);
  target = (float)((v >> 16) & 0xFFFF);
}

static void buildFilter() {
  JsonObject p = filter["print"].to<JsonObject>();
  const char* keys[] = { "gcode_state", "mc_percent", "mc_remaining_time", "subtask_name", "gcode_file",
                         "layer_num", "total_layer_num", "nozzle_temper", "nozzle_target_temper",
                         "bed_temper", "bed_target_temper", "chamber_temper", "cooling_fan_speed",
                         "big_fan1_speed", "big_fan2_speed", "spd_lvl", "wifi_signal", "print_error",
                         "gcode_start_time" };
  for (const char* k : keys) p[k] = true;
  p["lights_report"][0]["node"] = true;
  p["lights_report"][0]["mode"] = true;
  p["hms"][0]["attr"] = true;
  p["hms"][0]["code"] = true;
  p["ams"]["tray_now"] = true;
  JsonObject u = p["ams"]["ams"][0].to<JsonObject>();
  u["id"] = true;
  u["humidity"] = true;
  u["humidity_raw"] = true;
  u["temp"] = true;
  JsonObject t = u["tray"][0].to<JsonObject>();
  t["id"] = true;
  t["tray_type"] = true;
  t["tray_color"] = true;
  t["remain"] = true;
  JsonObject vt = p["vt_tray"].to<JsonObject>();
  vt["id"] = true;
  vt["tray_type"] = true;
  vt["tray_color"] = true;
  vt["remain"] = true;
  JsonObject vs = p["vir_slot"][0].to<JsonObject>();
  vs["id"] = true;
  vs["tray_type"] = true;
  vs["tray_color"] = true;
  vs["remain"] = true;
  JsonObject ext = p["device"]["extruder"].to<JsonObject>();
  ext["state"] = true;
  ext["info"][0]["id"] = true;
  ext["info"][0]["temp"] = true;
  ext["info"][0]["snow"] = true;
  p["device"]["bed"]["info"]["temp"] = true;
  p["device"]["ctc"]["info"]["temp"] = true;
}

// returns true when a job just ended (for the history)
static bool applyReport(PrinterState& s, JsonObjectConst p, Conn& c) {
  if (p.isNull()) return false;
  bool ended = false;
  JsonVariantConst v;

  v = p["gcode_state"];
  if (v.is<const char*>()) {
    JobState ns = parseState(v.as<const char*>());
    time_t now = time(nullptr);
    if ((ns == ST_FINISH || ns == ST_FAILED) && jobActive(c.lastJob)) {
      ended = true;
      if (now > 1700000000) s.finishedAt = now;
    } else if (ns == ST_FAILED && !s.finishedAt && now > 1700000000) {
      s.finishedAt = now;   // failure we did not see happen: still show it for a while
    } else if (ns != ST_FINISH && ns != ST_FAILED) {
      s.finishedAt = 0;
    }
    c.lastJob = ns;
    s.state = ns;
    s.hasData = true;
  }
  v = p["mc_percent"];            if (!v.isNull()) s.percent = constrain(jInt(v, 0), 0, 100);
  v = p["mc_remaining_time"];     if (!v.isNull()) s.remainingMin = jInt(v, -1);
  v = p["layer_num"];             if (!v.isNull()) s.layer = jInt(v, -1);
  v = p["total_layer_num"];       if (!v.isNull()) s.totalLayers = jInt(v, -1);
  v = p["subtask_name"];
  if (v.is<const char*>()) {
    strlcpy(s.subtask, v.as<const char*>(), sizeof(s.subtask));
    cleanModelName(s.subtask, s.model, sizeof(s.model));
  }
  v = p["gcode_file"];            if (v.is<const char*>()) strlcpy(s.gcodeFile, v.as<const char*>(), sizeof(s.gcodeFile));
  v = p["nozzle_temper"];         if (!v.isNull()) s.nozzle = jFloat(v);
  v = p["nozzle_target_temper"];  if (!v.isNull()) s.nozzleTarget = jFloat(v);
  v = p["bed_temper"];            if (!v.isNull()) s.bed = jFloat(v);
  v = p["bed_target_temper"];     if (!v.isNull()) s.bedTarget = jFloat(v);
  v = p["chamber_temper"];        if (!v.isNull()) s.chamber = jFloat(v);
  v = p["cooling_fan_speed"];     if (!v.isNull()) s.fanPart = jInt(v, 0) * 100 / 15;
  v = p["big_fan1_speed"];        if (!v.isNull()) s.fanAux = jInt(v, 0) * 100 / 15;
  v = p["big_fan2_speed"];        if (!v.isNull()) s.fanChamber = jInt(v, 0) * 100 / 15;
  v = p["spd_lvl"];               if (!v.isNull()) s.speedLevel = jInt(v, -1);
  v = p["wifi_signal"];           if (!v.isNull()) s.wifiDbm = jInt(v, 0);
  v = p["print_error"];           if (!v.isNull()) s.printError = (uint32_t)jLong(v, 0);
  v = p["gcode_start_time"];      if (!v.isNull()) s.startTime = (uint32_t)jLong(v, 0);

  for (JsonObjectConst l : p["lights_report"].as<JsonArrayConst>()) {
    const char* node = l["node"];
    const char* mode = l["mode"];
    if (node && mode && !strcmp(node, "chamber_light")) s.light = strcmp(mode, "off") ? 1 : 0;
  }

  JsonArrayConst hms = p["hms"].as<JsonArrayConst>();
  if (!hms.isNull()) {
    s.hmsCount = 0;
    for (JsonObjectConst h : hms) {
      if (s.hmsCount >= 4) break;
      s.hms[s.hmsCount][0] = (uint32_t)jLong(h["attr"], 0);
      s.hms[s.hmsCount][1] = (uint32_t)jLong(h["code"], 0);
      s.hmsCount++;
    }
  }

  JsonObjectConst ams = p["ams"].as<JsonObjectConst>();
  if (!ams.isNull()) {
    v = ams["tray_now"];
    if (!v.isNull()) s.trayNow = jInt(v, 255);
    for (JsonObjectConst unit : ams["ams"].as<JsonArrayConst>()) {
      int uid = jInt(unit["id"], -1);
      AmsUnit* a = amsFor(s, uid);
      if (a) {
        v = unit["humidity_raw"];
        if (!v.isNull()) { a->humidity = jInt(v, -1); a->humidityIsLevel = false; }
        else if (!unit["humidity"].isNull()) { a->humidity = jInt(unit["humidity"], -1); a->humidityIsLevel = true; }
        v = unit["temp"];
        if (!v.isNull()) a->temp = (int16_t)lroundf(jFloat(v));
      }
      for (JsonObjectConst tray : unit["tray"].as<JsonArrayConst>()) applyTray(s, uid, tray);
    }
  }
  JsonObjectConst vt = p["vt_tray"].as<JsonObjectConst>();
  if (!vt.isNull()) {
    Tray* t = trayFor(s, 254, 0);
    if (t) {
      if (vt["tray_type"].is<const char*>()) { strlcpy(t->type, vt["tray_type"], sizeof(t->type)); t->present = t->type[0]; }
      if (vt["tray_color"].is<const char*>()) t->color = parseColor(vt["tray_color"]);
      if (!vt["remain"].isNull()) t->remain = constrain(jInt(vt["remain"], -1), -1, 100);
    }
  }
  for (JsonObjectConst vs : p["vir_slot"].as<JsonArrayConst>()) {
    int id = jInt(vs["id"], -1);
    if (id != 254 && id != 255) continue;
    Tray* t = trayFor(s, id, 0);
    if (!t) continue;
    if (vs["tray_type"].is<const char*>()) { strlcpy(t->type, vs["tray_type"], sizeof(t->type)); t->present = t->type[0]; }
    if (vs["tray_color"].is<const char*>()) t->color = parseColor(vs["tray_color"]);
    if (!vs["remain"].isNull()) t->remain = constrain(jInt(vs["remain"], -1), -1, 100);
  }

  JsonObjectConst dev = p["device"].as<JsonObjectConst>();
  if (!dev.isNull()) {
    JsonObjectConst ext = dev["extruder"].as<JsonObjectConst>();
    if (!ext.isNull()) {
      v = ext["state"];
      if (!v.isNull()) s.activeExtruder = (jInt(v, 0) >> 4) & 0x0F;
      for (JsonObjectConst info : ext["info"].as<JsonArrayConst>()) {
        int id = jInt(info["id"], -1);
        if (id < 0 || id > 1) continue;
        s.hasExtruderInfo = true;
        v = info["temp"];
        if (!v.isNull()) {
          long t = jLong(v, 0);
          s.extTemp[id] = t & 0xFFFF;
          s.extTarget[id] = (t >> 16) & 0xFFFF;
        }
        v = info["snow"];
        if (!v.isNull()) s.extSnow[id] = jInt(v, -1);
      }
    }
    v = dev["bed"]["info"]["temp"];
    if (!v.isNull()) unpackTemp(jLong(v, 0), s.bed, s.bedTarget);
    v = dev["ctc"]["info"]["temp"];
    if (!v.isNull()) { float tgt; unpackTemp(jLong(v, 0), s.chamber, tgt); }
  }
  if (s.hasExtruderInfo) {
    uint8_t e = s.activeExtruder & 1;
    if (s.extTemp[e] >= 0) s.nozzle = s.extTemp[e];
    if (s.extTarget[e] >= 0) s.nozzleTarget = s.extTarget[e];
  }
  return ended;
}

// =====================================================================
//  Minimal MQTT 3.1.1 client
// =====================================================================
static void putLen(uint8_t*& p, uint32_t len) {
  do {
    uint8_t d = len % 128;
    len /= 128;
    if (len) d |= 0x80;
    *p++ = d;
  } while (len);
}
static void putStr(uint8_t*& p, const char* s, size_t l) {
  *p++ = l >> 8;
  *p++ = l & 0xFF;
  memcpy(p, s, l);
  p += l;
}

static bool mqttPublish(Conn& c, const char* serial, const char* json) {
  char topic[48];
  snprintf(topic, sizeof(topic), "device/%s/request", serial);
  size_t tl = strlen(topic), jl = strlen(json);
  uint8_t pkt[400];
  if (tl + jl + 10 > sizeof(pkt)) return false;
  uint8_t* p = pkt;
  *p++ = 0x30;
  putLen(p, 2 + tl + jl);
  putStr(p, topic, tl);
  memcpy(p, json, jl);
  p += jl;
  return c.tls->write(pkt, p - pkt) == (size_t)(p - pkt);
}

static void closeConn(uint8_t i, ConnState st) {
  Conn& c = conns[i];
  if (c.tls) { c.tls->stop(); delete c.tls; c.tls = nullptr; }
  c.mqtt = false;
  c.len = 0;
  LOCK();
  if (g_state[i].conn != st) { g_state[i].conn = st; g_state[i].version++; }
  UNLOCK();
}

static bool waitBytes(WiFiClientSecure* t, size_t n, uint32_t ms) {
  uint32_t t0 = millis();
  while (t->available() < (int)n) {
    if (!t->connected() || millis() - t0 > ms) return false;
    delay(5);
  }
  return true;
}

static void tryConnect(uint8_t i, const PrinterConfig& pc) {
  Conn& c = conns[i];
  c.lastAttempt = millis();
  IPAddress ip;
  if (!ip.fromString(pc.ip)) { closeConn(i, CONN_OFFLINE); c.retryMs = 60000; return; }

  // quick check first: a printer that is switched off must not block the task for long
  {
    WiFiClient probe;
    if (!probe.connect(ip, 8883, 700)) {
      probe.stop();
      closeConn(i, CONN_OFFLINE);
      c.retryMs = 10000;
      return;
    }
    probe.stop();
  }

  LOCK();
  bool first = g_state[i].conn != CONN_ONLINE;
  if (first && g_state[i].conn != CONN_CONNECTING) { g_state[i].conn = CONN_CONNECTING; g_state[i].version++; }
  UNLOCK();

  c.tls = new WiFiClientSecure();
  c.tls->setInsecure();   // printers use a self-signed certificate
  if (!c.tls->connect(ip, 8883, 5000)) {
    Serial.printf("[%s] TLS connect failed\n", pc.name);
    closeConn(i, CONN_OFFLINE);
    c.retryMs = 10000;
    return;
  }

  char cid[32];
  snprintf(cid, sizeof(cid), "dash-%06llx-%u", ESP.getEfuseMac() & 0xFFFFFF, i);
  const char* user = "bblp";
  uint8_t pkt[200];
  uint8_t* p = pkt;
  *p++ = 0x10;
  putLen(p, 10 + 2 + strlen(cid) + 2 + strlen(user) + 2 + strlen(pc.code));
  const uint8_t vh[10] = { 0, 4, 'M', 'Q', 'T', 'T', 4, 0xC2, 0, KEEPALIVE_S };
  memcpy(p, vh, 10);
  p += 10;
  putStr(p, cid, strlen(cid));
  putStr(p, user, strlen(user));
  putStr(p, pc.code, strlen(pc.code));
  c.tls->write(pkt, p - pkt);

  uint8_t ack[4];
  if (!waitBytes(c.tls, 4, 5000) || c.tls->read(ack, 4) != 4 || ack[0] != 0x20 || ack[3] != 0) {
    Serial.printf("[%s] MQTT login refused - check the access code\n", pc.name);
    closeConn(i, CONN_AUTH);
    c.retryMs = 60000;
    return;
  }

  char topic[48];
  snprintf(topic, sizeof(topic), "device/%s/report", pc.serial);
  p = pkt;
  *p++ = 0x82;
  putLen(p, 2 + 2 + strlen(topic) + 1);
  *p++ = 0;
  *p++ = 1;
  putStr(p, topic, strlen(topic));
  *p++ = 0;
  c.tls->write(pkt, p - pkt);

  c.mqtt = true;
  c.len = 0;
  c.lastRx = c.lastPing = millis();
  c.retryMs = 5000;
  mqttPublish(c, pc.serial, "{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\",\"version\":1,\"push_target\":1}}");
  LOCK();
  g_state[i].conn = CONN_ONLINE;
  g_state[i].version++;
  UNLOCK();
  Serial.printf("[%s] connected, free internal %u, PSRAM %u\n", pc.name,
                heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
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
  Serial.printf("[%u] %u bytes: %.*s\n", i, (unsigned)plen, (int)min(plen, (size_t)600), payload);
#endif
  JsonDocument doc;
  if (deserializeJson(doc, payload, plen, DeserializationOption::Filter(filter))) return;
  JsonObjectConst p = doc["print"].as<JsonObjectConst>();
  if (p.isNull()) return;

  HistoryEvent ev;
  bool ended;
  LOCK();
  PrinterState& s = g_state[i];
  ended = applyReport(s, p, conns[i]);
  s.version++;
  if (ended) {
    ev.slot = i;
    ev.result = s.state == ST_FAILED ? 1 : 0;
    strlcpy(ev.name, s.model, sizeof(ev.name));
    strlcpy(ev.printer, g_slots[i].cfg.name, sizeof(ev.printer));
    ev.start = s.startTime;
    ev.end = (uint32_t)time(nullptr);
  }
  UNLOCK();
  if (ended) history_queue(ev);
}

static void pump(uint8_t i) {
  Conn& c = conns[i];
  if (!c.tls->connected()) { closeConn(i, CONN_OFFLINE); return; }
  int av;
  while ((av = c.tls->available()) > 0 && c.len < RXBUF) {
    int r = c.tls->read(c.buf + c.len, min((size_t)av, RXBUF - c.len));
    if (r <= 0) break;
    c.len += r;
    c.lastRx = millis();
  }
  // take complete packets out of the buffer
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
    if (hl + rl > RXBUF) {   // message too big: drop the connection, it will reconnect
      Serial.printf("[%u] message too big (%u)\n", i, (unsigned)rl);
      closeConn(i, CONN_OFFLINE);
      return;
    }
    if (c.len < hl + rl) break;
    uint8_t hdr = c.buf[0];
    if ((hdr >> 4) == 3) handlePublish(i, c.buf + hl, rl, hdr);
    size_t total = hl + rl;
    memmove(c.buf, c.buf + total, c.len - total);
    c.len -= total;
  }
  if (millis() - c.lastPing > 30000) {
    const uint8_t ping[2] = { 0xC0, 0x00 };
    c.tls->write(ping, 2);
    c.lastPing = millis();
  }
  if (millis() - c.lastRx > (KEEPALIVE_S + 30) * 1000UL) {
    Serial.printf("[%u] no data, reconnecting\n", i);
    closeConn(i, CONN_OFFLINE);
  }
}

// =====================================================================
//  Printer search (Bambu printers announce themselves via SSDP)
// =====================================================================
static void hdrValue(const char* msg, const char* key, char* out, size_t n) {
  out[0] = 0;
  const char* p = strcasestr(msg, key);
  if (!p) return;
  p += strlen(key);
  while (*p == ' ') p++;
  size_t i = 0;
  while (*p && *p != '\r' && *p != '\n' && i < n - 1) out[i++] = *p++;
  out[i] = 0;
}

static void handleSsdp(WiFiUDP& u) {
  int len = u.parsePacket();
  if (len <= 0) return;
  char msg[768];
  len = u.read(msg, sizeof(msg) - 1);
  if (len <= 0) return;
  msg[len] = 0;
  if (!strstr(msg, "bambulab")) return;
  Discovered d = {};
  hdrValue(msg, "\nLocation:", d.ip, sizeof(d.ip));
  hdrValue(msg, "\nUSN:", d.serial, sizeof(d.serial));
  hdrValue(msg, "\nDevModel.bambu.com:", d.model, sizeof(d.model));
  hdrValue(msg, "\nDevName.bambu.com:", d.name, sizeof(d.name));
  if (!d.serial[0] || !d.ip[0]) return;
  d.seen = millis();
  LOCK();
  int idx = -1;
  for (uint8_t i = 0; i < g_discCount; i++)
    if (!strcmp(g_disc[i].serial, d.serial)) { idx = i; break; }
  if (idx < 0 && g_discCount < MAX_DISCOVERED) idx = g_discCount++;
  if (idx >= 0) g_disc[idx] = d;
  // a known printer with a new IP address (DHCP): follow it
  for (uint8_t s = 0; s < MAX_PRINTERS; s++) {
    PrinterSlot& sl = g_slots[s];
    if (sl.used && !strcmp(sl.cfg.serial, d.serial)) {
      if (strcmp(sl.cfg.ip, d.ip)) {
        strlcpy(sl.cfg.ip, d.ip, sizeof(sl.cfg.ip));
        sl.gen++;
        g_ipChanged = true;
      }
      if (!sl.cfg.model[0]) { strlcpy(sl.cfg.model, d.model, sizeof(sl.cfg.model)); g_ipChanged = true; }
      if (g_state[s].conn != CONN_ONLINE) conns[s].retryMs = 0;   // it is on: try right away
    }
  }
  UNLOCK();
}

static void sendSearch() {
  static const char* q =
    "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1990\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\n"
    "ST: urn:bambulab-com:device:3dprinter:1\r\n\r\n";
  udpBc.beginPacket(IPAddress(239, 255, 255, 250), 1990);
  udpBc.write((const uint8_t*)q, strlen(q));
  udpBc.endPacket();
  udpBc.beginPacket(IPAddress(255, 255, 255, 255), 2021);
  udpBc.write((const uint8_t*)q, strlen(q));
  udpBc.endPacket();
}

// =====================================================================
static void netTask(void*) {
  bool udpUp = false;
  uint32_t lastSearch = 0;
  for (;;) {
    if (WiFi.status() != WL_CONNECTED) {
      if (udpUp) { udpBc.stop(); udpMc.stop(); udpUp = false; }
      for (uint8_t i = 0; i < MAX_PRINTERS; i++) {
        if (conns[i].tls) closeConn(i, CONN_OFFLINE);
        if (g_slots[i].used && g_slots[i].brand == BRAND_CREALITY) cr_close(i, CONN_OFFLINE);
      }
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if (!udpUp) {
      udpBc.begin(2021);
      udpMc.beginMulticast(IPAddress(239, 255, 255, 250), 1990);
      udpUp = true;
      lastSearch = 0;
    }
    handleSsdp(udpBc);
    handleSsdp(udpMc);
    uint32_t searchEvery = g_discoverFast ? 4000 : 60000;
    if (!lastSearch || millis() - lastSearch > searchEvery) { sendSearch(); lastSearch = millis(); }

    for (uint8_t i = 0; i < MAX_PRINTERS; i++) {
      Conn& c = conns[i];
      PrinterConfig pc;
      bool used;
      uint8_t gen, brand;
      LOCK();
      used = g_slots[i].used;
      gen = g_slots[i].gen;
      brand = g_slots[i].brand;
      pc = g_slots[i].cfg;
      UNLOCK();
      if (gen != c.gen) {   // added, changed or removed
        if (c.tls) closeConn(i, used ? CONN_CONNECTING : CONN_NONE);
        cr_reset(i);
        c.gen = gen;
        c.retryMs = 0;
        c.lastJob = ST_UNKNOWN;
      }
      if (!used) continue;
      if (brand == BRAND_CREALITY) {
        cr_tick(i, pc);
        continue;
      }
      if (brand == BRAND_PRUSA || brand == BRAND_SNAPMAKER || brand == BRAND_ELEGOO || brand == BRAND_ANYCUBIC)
        continue;   // prusa.cpp / moonraker.cpp / elegoo.cpp / anycubic.cpp have their own task
      if (c.mqtt && c.tls) {
        pump(i);
      } else if (millis() - c.lastAttempt >= c.retryMs) {
        if (!c.buf) c.buf = (uint8_t*)heap_caps_malloc(RXBUF, MALLOC_CAP_SPIRAM);
        if (c.buf) tryConnect(i, pc);
      }
    }

    Cmd cmd;
    while (xQueueReceive(cmdQ, &cmd, 0) == pdTRUE) {
      if (cmd.slot < MAX_PRINTERS && g_slots[cmd.slot].brand == BRAND_CREALITY) {
        bool ok = cr_command(cmd.slot, cmd.json);
        Serial.printf("[%u] Creality command %s: %s\n", cmd.slot, ok ? "sent" : "FAILED", cmd.json);
        continue;
      }
      Conn& c = conns[cmd.slot];
      if (cmd.slot < MAX_PRINTERS && c.mqtt && c.tls) {
        PrinterConfig pc;
        LOCK();
        pc = g_slots[cmd.slot].cfg;
        UNLOCK();
        bool ok = mqttPublish(c, pc.serial, cmd.json);
        Serial.printf("[%s] command %s: %s\n", pc.name, ok ? "sent" : "FAILED", cmd.json);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void net_start() {
  buildFilter();
  cmdQ = xQueueCreate(8, sizeof(Cmd));
  // stack in PSRAM: keeps internal RAM free for the printer connections
  if (xTaskCreatePinnedToCoreWithCaps(netTask, "net", 12288, nullptr, 2, nullptr, 0, MALLOC_CAP_SPIRAM) != pdPASS)
    xTaskCreatePinnedToCore(netTask, "net", 12288, nullptr, 2, nullptr, 0);
}
