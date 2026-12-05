// Network search for printers that do not announce themselves like Bambu Lab (SSDP):
//   Creality (Creality OS): port 9999 answers as a WebSocket and sends its status
//                           (host name, model code, serial number)
//   Prusa (PrusaLink):      port 80, /api/version answers with JSON or asks for a
//                           Digest login with the realm "Printer API"
// Only while the add-printer sheet is open (g_discoverFast), over and over: all addresses
// of the home network (/24) are tried with non-blocking connects on both ports, a few at a
// time; every open port is checked right away, so printers show up during the search.
// Printers in WiFi power save answer the very first contact late (address lookup); from
// the second round on they answer at once.
#include "model.h"
#include <WiFi.h>
#include <WiFiUdp.h>
#include <ArduinoJson.h>
#include <lwip/sockets.h>
#include <freertos/idf_additions.h>
#include <mbedtls/base64.h>
#include <esp_random.h>
#include <esp_heap_caps.h>

static void checkCreality(const char* ip);
static void checkPrusa(const char* ip);
static void checkMoonraker(const char* ip);

static void checkAnycubic(const char* ip);
static void checkPhoton(const char* ip);

// One round over the /24 network: ports 9999 (Creality), 80 (Prusa), 7125 (Snapmaker U1 /
// Klipper), 18910 (Anycubic Kobra) and 6000 (Anycubic Photon) of a few hosts at a time
// (lwIP has only 16 sockets, the printer connections use some of them).
static void scanRound() {
  IPAddress me = WiFi.localIP();
  const int HOSTS = 2;                       // 2 hosts x 5 ports = 10 sockets
  const int NP = 5;
  static const uint16_t PORTS[NP] = { 9999, 80, 7125, 18910, 6000 };
  int h = 1;
  while (h < 255 && g_discoverFast && WiFi.status() == WL_CONNECTED) {
    int fds[HOSTS * NP];
    uint8_t host[HOSTS * NP];
    uint16_t port[HOSTS * NP];
    int n = 0;
    for (; h < 255 && n < HOSTS * NP; h++) {
      if (h == me[3]) continue;
      bool ok = true;
      for (uint16_t pt : PORTS) {
        int s = socket(AF_INET, SOCK_STREAM, 0);
        if (s < 0) { ok = false; break; }
        fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
        sockaddr_in a = {};
        a.sin_family = AF_INET;
        a.sin_port = htons(pt);
        a.sin_addr.s_addr = (uint32_t)IPAddress(me[0], me[1], me[2], h);
        connect(s, (sockaddr*)&a, sizeof(a));
        fds[n] = s;
        host[n] = h;
        port[n] = pt;
        n++;
      }
      if (!ok) break;   // no free socket right now: the rest in the next group
    }
    if (!n) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
    uint32_t t0 = millis();
    bool done[HOSTS * NP] = {}, open[HOSTS * NP] = {};
    while (millis() - t0 < 900) {
      fd_set wf;
      FD_ZERO(&wf);
      int mx = -1;
      for (int k = 0; k < n; k++)
        if (!done[k]) { FD_SET(fds[k], &wf); mx = max(mx, fds[k]); }
      if (mx < 0) break;
      timeval tv = { 0, 50000 };
      if (select(mx + 1, nullptr, &wf, nullptr, &tv) <= 0) continue;
      for (int k = 0; k < n; k++) {
        if (done[k] || !FD_ISSET(fds[k], &wf)) continue;
        done[k] = true;
        int err = 0;
        socklen_t el = sizeof(err);
        getsockopt(fds[k], SOL_SOCKET, SO_ERROR, &err, &el);
        open[k] = !err;
      }
    }
    for (int k = 0; k < n; k++) close(fds[k]);
    for (int k = 0; k < n; k++) {
      if (!open[k]) continue;
      char ip[16];
      snprintf(ip, sizeof(ip), "%u.%u.%u.%u", me[0], me[1], me[2], host[k]);
      if (port[k] == 9999) checkCreality(ip);
      else if (port[k] == 80) checkPrusa(ip);
      else if (port[k] == 18910) checkAnycubic(ip);
      else if (port[k] == 6000) checkPhoton(ip);
      else {
        // Creality OS runs Moonraker too: a host with port 9999 open is a Creality printer
        bool creality = false;
        for (int j = 0; j < n; j++)
          if (host[j] == host[k] && port[j] == 9999 && open[j]) creality = true;
        if (!creality) checkMoonraker(ip);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

static void addFound(const Discovered& d) {
  LOCK();
  int idx = -1;
  for (uint8_t i = 0; i < g_discCount; i++)
    if (!strcmp(g_disc[i].ip, d.ip)) { idx = i; break; }
  if (idx < 0 && g_discCount < MAX_DISCOVERED) idx = g_discCount++;
  if (idx >= 0) g_disc[idx] = d;
  UNLOCK();
}

// Creality: WebSocket handshake on 9999, then the first status message
static void checkCreality(const char* ip) {
  WiFiClient c;
  if (!c.connect(ip, 9999, 1000)) return;
  uint8_t rnd[16];
  for (int k = 0; k < 16; k += 4) { uint32_t r = esp_random(); memcpy(rnd + k, &r, 4); }
  char key[32];
  size_t kl = 0;
  mbedtls_base64_encode((unsigned char*)key, sizeof(key), &kl, rnd, 16);
  key[kl] = 0;
  c.printf("GET / HTTP/1.1\r\nHost: %s:9999\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
           "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: wsslicer\r\n\r\n", ip, key);
  // ask for the full status: masked text frame
  const char* req = "{\"method\":\"get\",\"params\":{\"ReqPrinterPara\":1}}";
  size_t rl = strlen(req);
  uint8_t fr[80] = { 0x81, (uint8_t)(0x80 | rl), 1, 2, 3, 4 };
  for (size_t k = 0; k < rl; k++) fr[6 + k] = req[k] ^ fr[2 + (k & 3)];
  // collect the answer: header, then frames (buffer in PSRAM: internal RAM is scarce)
  const size_t BUFN = 12288;
  char* buf = (char*)heap_caps_malloc(BUFN, MALLOC_CAP_SPIRAM);
  if (!buf) { Serial.println("[search] no memory"); c.stop(); return; }
  buf[0] = 0;
  struct Free { char* p; ~Free() { free(p); } } autoFree{ buf };
  size_t n = 0;
  bool sent = false;
  uint32_t t0 = millis(), seen = 0;
  while (millis() - t0 < 2500 && n < BUFN - 1) {
    if (seen && millis() - seen > 400) break;   // the status message has had time to arrive completely
    int av = c.available();
    if (av <= 0) { if (!c.connected()) break; delay(10); continue; }
    int r = c.read((uint8_t*)buf + n, min((size_t)av, BUFN - 1 - n));
    if (r > 0) n += r;
    buf[n] = 0;
    if (!sent && strstr(buf, "\r\n\r\n")) {
      if (!strstr(buf, " 101")) { c.stop(); return; }   // not a WebSocket (other device)
      c.write(fr, 6 + rl);
      sent = true;
    }
    if (sent && !seen && strstr(buf, "\"hostname\"")) seen = millis();
  }
  c.stop();
  char* json = strstr(buf, "\r\n\r\n");
  if (!json || !sent) return;   // not a WebSocket: another device on that port
  // the status frame: first '{' after the header up to its end
  // several messages in a row (small updates first): use the one that tells the host name.
  // Every '{' is tried as a start; nested objects simply do not have the key.
  JsonDocument doc;
  bool ok = false;
  for (char* p = strchr(json + 4, '{'); p && !ok; p = strchr(p + 1, '{')) {
    if (deserializeJson(doc, (const char*)p)) continue;
    ok = !doc["hostname"].isNull() && !doc["model"].isNull();
  }
  if (!ok) {
    Serial.printf("[search] %s:9999 answered without a printer status\n", ip);
    return;
  }
  Discovered d = {};
  d.brand = BRAND_CREALITY;
  strlcpy(d.ip, ip, sizeof(d.ip));
  strlcpy(d.model, doc["model"] | "", sizeof(d.model));
  strlcpy(d.name, doc["hostname"] | "Creality", sizeof(d.name));
  strlcpy(d.serial, doc["deviceSn"] | "", sizeof(d.serial));
  d.seen = millis();
  addFound(d);
  Serial.printf("[search] Creality %s (%s) at %s\n", d.name, d.model, ip);
}

// Prusa: /api/version, without a login it answers 401 + Digest realm "Printer API"
static void checkPrusa(const char* ip) {
  WiFiClient c;
  if (!c.connect(ip, 80, 1000)) return;
  c.printf("GET /api/version HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", ip);
  char buf[1024];
  size_t n = 0;
  uint32_t t0 = millis();
  while (millis() - t0 < 2000 && n < sizeof(buf) - 1) {
    int av = c.available();
    if (av <= 0) { if (!c.connected()) break; delay(10); continue; }
    int r = c.read((uint8_t*)buf + n, min((size_t)av, sizeof(buf) - 1 - n));
    if (r > 0) n += r;
  }
  c.stop();
  buf[n] = 0;
  bool prusa = strcasestr(buf, "PrusaLink") || strcasestr(buf, "realm=\"Printer API\"") ||
               (strstr(buf, " 401") && strcasestr(buf, "Digest") && strcasestr(buf, "Printer"));
  if (!prusa) return;
  Discovered d = {};
  d.brand = BRAND_PRUSA;
  strlcpy(d.ip, ip, sizeof(d.ip));
  strlcpy(d.name, "Prusa", sizeof(d.name));
  // without a login there is no model; the host name often tells it ("prusa-mk4")
  d.seen = millis();
  addFound(d);
  Serial.printf("[search] Prusa (PrusaLink) at %s\n", ip);
}

// Snapmaker U1 / Klipper: Moonraker on 7125 answers /printer/info with the host name
// (or 401 when it wants a login - still a Moonraker)
static void checkMoonraker(const char* ip) {
  uint8_t buf[1024];
  size_t n = 0;
  int st = http_request(ip, 7125, "GET", "/printer/info", "", "", buf, sizeof(buf) - 1, &n, nullptr, 0, 2000);
  buf[n] = 0;
  Discovered d = {};
  if (st == 200) {
    JsonDocument doc;
    if (deserializeJson(doc, (const char*)buf, n) || doc["result"].isNull()) return;
    const char* h = doc["result"]["hostname"] | "";
    bool u1 = strcasestr(h, "snapmaker") || strcasestr(h, "u1");
    strlcpy(d.name, h[0] ? h : u1 ? "Snapmaker U1" : "Klipper", sizeof(d.name));
    strlcpy(d.model, u1 ? "U1" : "Klipper", sizeof(d.model));
    if (strcasestr(h, "neptune") || strcasestr(h, "elegoo") || strcasestr(h, "orangestorm")) {   // Elegoo (Klipper)
      d.brand = BRAND_ELEGOO;
      elegoo_model_code(h, d.model, sizeof(d.model));
      if (!elegoo_is_klipper(d.model)) strlcpy(d.model, "EN4", sizeof(d.model));
    }
  } else if (st == 401 || st == 403) {   // login wanted: no host name to tell which printer it is
    strlcpy(d.name, "Klipper", sizeof(d.name));
    strlcpy(d.model, "Klipper", sizeof(d.model));
  } else {
    return;
  }
  LOCK();
  for (uint8_t i = 0; i < g_discCount; i++)
    if (!strcmp(g_disc[i].ip, ip) && g_disc[i].brand == BRAND_CREALITY) { UNLOCK(); return; }
  UNLOCK();
  if (d.brand != BRAND_ELEGOO) d.brand = BRAND_SNAPMAKER;
  strlcpy(d.ip, ip, sizeof(d.ip));
  d.seen = millis();
  addFound(d);
  Serial.printf("[search] Moonraker (%s, %s) at %s\n", d.name, d.model, ip);
}

// Anycubic Kobra: HTTP 18910 /info answers with the model and serial number (also when LAN
// mode is off - then the printer is listed and the form says how to switch it on)
static void checkAnycubic(const char* ip) {
  uint8_t buf[1536];
  size_t n = 0;
  int st = http_request(ip, 18910, "GET", "/info", "", "", buf, sizeof(buf) - 1, &n, nullptr, 0, 2000);
  if (st != 200) return;
  buf[n] = 0;
  JsonDocument doc;
  if (deserializeJson(doc, (const char*)buf, n)) return;
  JsonObjectConst o = doc["data"].is<JsonObjectConst>() ? doc["data"].as<JsonObjectConst>() : doc.as<JsonObjectConst>();
  if (o["modelId"].isNull() && o["modelName"].isNull() && o["token"].isNull()) return;
  Discovered d = {};
  d.brand = BRAND_ANYCUBIC;
  strlcpy(d.ip, ip, sizeof(d.ip));
  char mid[12] = "";
  if (o["modelId"].is<const char*>()) strlcpy(mid, o["modelId"].as<const char*>(), sizeof(mid));
  else if (o["modelId"].is<long>()) snprintf(mid, sizeof(mid), "%ld", o["modelId"].as<long>());
  snprintf(d.model, sizeof(d.model), "AK%s", mid);
  strlcpy(d.name, o["modelName"] | "Anycubic", sizeof(d.name));
  strlcpy(d.serial, o["cn"] | "", sizeof(d.serial));
  d.seen = millis();
  addFound(d);
  const char* ct = o["ctrlType"] | "";
  Serial.printf("[search] Anycubic %s (%s) at %s%s\n", d.name, d.model, ip,
                !strcasecmp(ct, "cloud") ? " - LAN mode is off" : "");
}

// Anycubic Photon (resin): TCP 6000, "sysinfo" -> "sysinfo,<model>,<firmware>,<serial>,<wifi>,end"
static void checkPhoton(const char* ip) {
  WiFiClient c;
  if (!c.connect(ip, 6000, 1000)) return;
  c.print("sysinfo");
  char buf[256];
  size_t n = 0;
  uint32_t t0 = millis();
  while (millis() - t0 < 1500 && n < sizeof(buf) - 1) {
    int av = c.available();
    if (av <= 0) { if (!c.connected()) break; delay(10); continue; }
    int r = c.read((uint8_t*)buf + n, min((size_t)av, sizeof(buf) - 1 - n));
    if (r > 0) n += r;
    buf[n] = 0;
    if (strstr(buf, ",end")) break;
  }
  c.stop();
  buf[n] = 0;
  if (strncmp(buf, "sysinfo,", 8) || !strstr(buf, ",end")) return;
  char* f[6] = {};
  int nf = 0;
  for (char* p = strtok(buf, ","); p && nf < 6; p = strtok(nullptr, ",")) f[nf++] = p;
  if (nf < 2) return;
  Discovered d = {};
  d.brand = BRAND_ANYCUBIC;
  strlcpy(d.ip, ip, sizeof(d.ip));
  anycubic_photon_code(f[1], d.model, sizeof(d.model));
  strlcpy(d.name, f[1], sizeof(d.name));
  if (nf >= 4) strlcpy(d.serial, f[3], sizeof(d.serial));
  d.seen = millis();
  addFound(d);
  Serial.printf("[search] Anycubic %s at %s\n", d.name, ip);
}

// Elegoo (SDCP): "M99999" to UDP port 3000 (broadcast, or one address), every printer
// answers with a JSON object: {"Id":..,"Data":{"Name":..,"MachineName":..,"MainboardIP":..,
// "MainboardID":..,"ProtocolVersion":"V3.0.0",..}}
static WiFiUDP sdcpUdp;
static void checkSdcp(const char* ip) {
  static bool up = false;
  if (!up) { sdcpUdp.begin(32101); up = true; }
  while (sdcpUdp.parsePacket() > 0) sdcpUdp.flush();
  IPAddress to = ip ? IPAddress() : IPAddress(255, 255, 255, 255);
  if (ip && !to.fromString(ip)) return;
  sdcpUdp.beginPacket(to, 3000);
  sdcpUdp.write((const uint8_t*)"M99999", 6);
  sdcpUdp.endPacket();
  uint32_t t0 = millis();
  static char buf[1024];
  while (millis() - t0 < 1500) {
    int len = sdcpUdp.parsePacket();
    if (len <= 0) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }
    int r = sdcpUdp.read((uint8_t*)buf, sizeof(buf) - 1);
    if (r <= 0) continue;
    buf[r] = 0;
    JsonDocument doc;
    if (deserializeJson(doc, buf, r)) continue;
    JsonObjectConst a = doc["Data"]["Attributes"].is<JsonObjectConst>() ? doc["Data"]["Attributes"].as<JsonObjectConst>()
                                                                       : doc["Data"].as<JsonObjectConst>();
    if (a.isNull() || a["MachineName"].isNull()) continue;
    const char* proto = a["ProtocolVersion"] | "V3";
    Discovered d = {};
    d.brand = BRAND_ELEGOO;
    String from = sdcpUdp.remoteIP().toString();
    const char* mip = a["MainboardIP"] | "";
    strlcpy(d.ip, mip[0] ? mip : from.c_str(), sizeof(d.ip));
    elegoo_model_code(a["MachineName"] | "", d.model, sizeof(d.model));
    strlcpy(d.name, a["Name"] | (a["MachineName"] | "Elegoo"), sizeof(d.name));
    strlcpy(d.serial, a["MainboardID"] | "", sizeof(d.serial));
    d.seen = millis();
    if (!strncmp(proto, "V1", 2)) {   // old SDCP over MQTT: not supported yet
      Serial.printf("[search] Elegoo %s at %s uses SDCP %s (MQTT) - not supported yet\n", d.name, d.ip, proto);
      continue;
    }
    addFound(d);
    Serial.printf("[search] Elegoo %s (%s) at %s\n", d.name, d.model, d.ip);
  }
}

static void discoverTask(void*) {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(500));
    if (!g_discoverFast || WiFi.status() != WL_CONNECTED) continue;
    uint32_t t0 = millis();
    checkSdcp(nullptr);   // Elegoo: one broadcast, answers within a moment
    scanRound();   // repeats as long as the add-printer sheet is open
    Serial.printf("[search] network round took %lu ms\n", (unsigned long)(millis() - t0));
  }
}

// check one address right away (serial command "check <ip>")
void discover_check(const char* ip) {
  checkCreality(ip);
  checkPrusa(ip);
  checkMoonraker(ip);
  checkSdcp(ip);
  checkAnycubic(ip);
  checkPhoton(ip);
  Serial.printf("[search] check of %s done\n", ip);
}

void discover_start() {
  if (xTaskCreatePinnedToCoreWithCaps(discoverTask, "search", 8192, nullptr, 1, nullptr, 0, MALLOC_CAP_SPIRAM) != pdPASS)
    xTaskCreatePinnedToCore(discoverTask, "search", 8192, nullptr, 1, nullptr, 0);
}
