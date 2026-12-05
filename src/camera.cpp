// Camera snapshot over the printer's local camera port (6000, TLS, LAN access code):
// after an 80-byte login the printer streams JPEG frames, each with a 16-byte header.
// We take one frame, decode it with TJpgDec (from LVGL) and scale it while decoding
// to the requested size, corrected for the panel's non-square pixels.
#include "model.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <freertos/idf_additions.h>
#include <lvgl.h>
#include <libs/tjpgd/tjpgd.h>

static volatile int camState = 0;          // 0 idle, 1 busy, 2 ready, 3 failed
static char         camMsg[64];
static uint16_t*    camPx = nullptr;       // RGB565, owned by the UI after camera_take()
static int          camW, camH;
static int          reqSlot, reqMaxW, reqMaxH;

// ---------------------------------------------------------------------
//  JPEG decode with on-the-fly downscaling (box average)
// ---------------------------------------------------------------------
struct Dec {
  const uint8_t* src;
  size_t len, pos;
  int srcW, srcH, outW, outH;
  uint32_t* sum;      // r, g, b, count per output pixel
};

static size_t jpgIn(JDEC* jd, uint8_t* buf, size_t n) {
  Dec* d = (Dec*)jd->device;
  size_t left = d->len - d->pos;
  if (n > left) n = left;
  if (buf) memcpy(buf, d->src + d->pos, n);
  d->pos += n;
  return n;
}

static int jpgOut(JDEC* jd, void* bmp, JRECT* r) {
  Dec* d = (Dec*)jd->device;
  const uint8_t* p = (const uint8_t*)bmp;   // RGB888
  for (int y = r->top; y <= r->bottom; y++) {
    int oy = y * d->outH / d->srcH;
    for (int x = r->left; x <= r->right; x++, p += 3) {
      int ox = x * d->outW / d->srcW;
      uint32_t* s = d->sum + (oy * d->outW + ox) * 4;
      s[0] += p[0]; s[1] += p[1]; s[2] += p[2]; s[3]++;
    }
  }
  return 1;
}

static bool decodeJpeg(const uint8_t* jpg, size_t len, int maxW, int maxH) {
  Dec d = { jpg, len, 0, 0, 0, 0, 0, nullptr };
  void* pool = heap_caps_malloc(8192, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!pool) { strlcpy(camMsg, "Out of memory", sizeof(camMsg)); return false; }
  JDEC jd;
  JRESULT rc = jd_prepare(&jd, jpgIn, pool, 8192, &d);
  if (rc != JDR_OK) {
    heap_caps_free(pool);
    snprintf(camMsg, sizeof(camMsg), "Unsupported image (%d)", (int)rc);
    return false;
  }
  d.srcW = jd.width;
  d.srcH = jd.height;
  // output size: fit into maxW x maxH, keeping the picture's proportions on the glass
  float hFromW = (float)maxW * d.srcH / (d.srcW * PIX_ASPECT);
  if (hFromW <= maxH) { d.outW = maxW; d.outH = (int)hFromW; }
  else { d.outH = maxH; d.outW = (int)((float)maxH * d.srcW * PIX_ASPECT / d.srcH); }
  d.sum = (uint32_t*)heap_caps_calloc((size_t)d.outW * d.outH * 4, 4, MALLOC_CAP_SPIRAM);
  if (!d.sum) { heap_caps_free(pool); strlcpy(camMsg, "Out of memory", sizeof(camMsg)); return false; }
  rc = jd_decomp(&jd, jpgOut, 0);
  heap_caps_free(pool);
  if (rc != JDR_OK) {
    free(d.sum);
    snprintf(camMsg, sizeof(camMsg), "Image error (%d)", (int)rc);
    return false;
  }
  uint16_t* px = (uint16_t*)heap_caps_malloc((size_t)d.outW * d.outH * 2, MALLOC_CAP_SPIRAM);
  if (px) {
    for (int i = 0; i < d.outW * d.outH; i++) {
      uint32_t* s = d.sum + i * 4;
      uint32_t n = s[3] ? s[3] : 1;
      uint8_t r = s[0] / n, g = s[1] / n, b = s[2] / n;
      px[i] = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
    }
  }
  free(d.sum);
  if (!px) { strlcpy(camMsg, "Out of memory", sizeof(camMsg)); return false; }
  camPx = px;
  camW = d.outW;
  camH = d.outH;
  return true;
}

// ---------------------------------------------------------------------
//  Fetch one frame
// ---------------------------------------------------------------------
static bool readN(WiFiClientSecure& c, uint8_t* buf, size_t n, uint32_t timeoutMs) {
  size_t got = 0;
  uint32_t t0 = millis();
  while (got < n) {
    int av = c.available();
    if (av > 0) {
      int r = c.read(buf + got, min((size_t)av, n - got));
      if (r > 0) { got += r; t0 = millis(); }
    } else {
      if (!c.connected() || millis() - t0 > timeoutMs) return false;
      vTaskDelay(pdMS_TO_TICKS(5));
    }
  }
  return true;
}

static bool fetchFrame(const PrinterConfig& pc) {
  IPAddress ip;
  if (!ip.fromString(pc.ip)) { strlcpy(camMsg, "Invalid IP address", sizeof(camMsg)); return false; }
  WiFiClientSecure c;
  c.setInsecure();   // self-signed printer certificate
  if (!c.connect(ip, 6000, 5000)) { strlcpy(camMsg, "Camera not reachable", sizeof(camMsg)); return false; }
  uint8_t auth[80] = {};
  auth[0] = 0x40;          // payload size
  auth[5] = 0x30;          // 0x3000: login
  strlcpy((char*)auth + 16, "bblp", 32);
  strlcpy((char*)auth + 48, pc.code, 32);
  c.write(auth, sizeof(auth));
  bool ok = false;
  for (int tries = 0; tries < 3 && !ok; tries++) {   // first frame may be incomplete: take one of the next
    uint8_t hdr[16];
    if (!readN(c, hdr, 16, 6000)) { strlcpy(camMsg, "No picture from the camera", sizeof(camMsg)); break; }
    uint32_t size = hdr[0] | (hdr[1] << 8) | (hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
    if (size < 100 || size > 4 * 1024 * 1024) {
      // H2 / X1 series answer with an error here: their camera is an RTSPS video stream
      strlcpy(camMsg, "No snapshot camera on this printer model", sizeof(camMsg));
      break;
    }
    uint8_t* jpg = (uint8_t*)heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (!jpg) { strlcpy(camMsg, "Out of memory", sizeof(camMsg)); break; }
    if (readN(c, jpg, size, 6000) && jpg[0] == 0xFF && jpg[1] == 0xD8) ok = decodeJpeg(jpg, size, reqMaxW, reqMaxH);
    free(jpg);
  }
  c.stop();
  return ok;
}

// Creality K1 series (and others with an MJPEG streamer): one JPEG from port 8080.
// K2 and SparkX only offer a WebRTC video stream (H.264): too heavy to decode here.
// Prusa: PrusaLink's camera snapshot, when a camera is connected locally and sends JPEG.
static bool fetchHttpSnapshot(const PrinterConfig& pc, uint8_t brand, const char* secret) {
  const size_t MAXN = 1024 * 1024;
  uint8_t* jpg = (uint8_t*)heap_caps_malloc(MAXN, MALLOC_CAP_SPIRAM);
  if (!jpg) { strlcpy(camMsg, "Out of memory", sizeof(camMsg)); return false; }
  size_t n = 0;
  int st = brand == BRAND_CREALITY
               ? http_request(pc.ip, 8080, "GET", "/?action=snapshot", "", "", jpg, MAXN, &n, nullptr, 0, 6000)
               : http_request(pc.ip, 80, "GET", "/api/v1/cameras/snap", pc.serial, secret, jpg, MAXN, &n, nullptr, 0, 8000);
  bool ok = false;
  if (st == 200 && n > 100 && jpg[0] == 0xFF && jpg[1] == 0xD8) ok = decodeJpeg(jpg, n, reqMaxW, reqMaxH);
  else if (st < 0 && brand == BRAND_CREALITY) strlcpy(camMsg, "This printer only streams video - no snapshot", sizeof(camMsg));
  else if (st == 200) strlcpy(camMsg, "Camera picture format not supported", sizeof(camMsg));
  else strlcpy(camMsg, "No camera found on this printer", sizeof(camMsg));
  free(jpg);
  return ok;
}

// Snapmaker U1 / Klipper: Moonraker tells the snapshot URL of the first webcam
// (usually "/webcam/?action=snapshot" on the web server, port 80)
static bool fetchMoonrakerSnapshot(const PrinterConfig& pc, uint8_t slot, const char* secret) {
  uint16_t mport = moonraker_port(slot);
  if (!mport) { strlcpy(camMsg, "Printer not connected yet", sizeof(camMsg)); return false; }
  const size_t MAXN = 1024 * 1024;
  uint8_t* buf = (uint8_t*)heap_caps_malloc(MAXN, MALLOC_CAP_SPIRAM);
  if (!buf) { strlcpy(camMsg, "Out of memory", sizeof(camMsg)); return false; }
  size_t n = 0;
  char url[160] = "";
  int st = http_request(pc.ip, mport, "GET", "/server/webcams/list", "", secret, buf, MAXN - 1, &n, nullptr, 0, 4000);
  if (st == 200) {
    buf[n] = 0;
    JsonDocument doc;
    if (!deserializeJson(doc, (const char*)buf, n))
      for (JsonObjectConst w : doc["result"]["webcams"].as<JsonArrayConst>()) {
        if (!(w["enabled"] | true)) continue;
        strlcpy(url, w["snapshot_url"] | "", sizeof(url));
        if (url[0]) break;
      }
  }
  if (!url[0]) strlcpy(url, "/webcam/?action=snapshot", sizeof(url));
  // "http://host:port/path" or "/path" (same host, web server on port 80)
  char host[64];
  strlcpy(host, pc.ip, sizeof(host));
  uint16_t port = 80;
  const char* path = url;
  if (!strncmp(url, "http://", 7)) {
    const char* h = url + 7;
    const char* sl = strchr(h, '/');
    size_t hl = sl ? (size_t)(sl - h) : strlen(h);
    char hp[64];
    strlcpy(hp, h, min(sizeof(hp), hl + 1));
    char* col = strchr(hp, ':');
    if (col) { *col = 0; port = (uint16_t)atoi(col + 1); }
    if (hp[0] && strcmp(hp, "localhost") && strcmp(hp, "127.0.0.1")) strlcpy(host, hp, sizeof(host));
    path = sl ? sl : "/";
  }
  n = 0;
  st = http_request(host, port, "GET", path, "", "", buf, MAXN, &n, nullptr, 0, 6000);
  bool ok = false;
  if (st == 200 && n > 100 && buf[0] == 0xFF && buf[1] == 0xD8) ok = decodeJpeg(buf, n, reqMaxW, reqMaxH);
  else if (st == 200) strlcpy(camMsg, "This camera only streams video - no snapshot", sizeof(camMsg));
  else strlcpy(camMsg, "No camera found on this printer", sizeof(camMsg));
  Serial.printf("[%s] camera: %s:%u%s -> %d\n", pc.name, host, port, path, st);
  free(buf);
  return ok;
}

static void camTask(void*) {
  PrinterConfig pc;
  uint8_t brand;
  char secret[48];
  LOCK();
  pc = g_slots[reqSlot].cfg;
  brand = g_slots[reqSlot].brand;
  strlcpy(secret, g_slots[reqSlot].secret, sizeof(secret));
  UNLOCK();
  camMsg[0] = 0;
  uint32_t t0 = millis();
  bool elegooSdcp = brand == BRAND_ELEGOO && !uses_moonraker(brand, pc.model);
  if (elegooSdcp) strlcpy(camMsg, "Camera of Elegoo printers: not supported yet", sizeof(camMsg));
  bool anycubic = brand == BRAND_ANYCUBIC;
  if (anycubic) strlcpy(camMsg, "Camera of Anycubic printers: not supported yet", sizeof(camMsg));
  bool ok = !g_demo && WiFi.status() == WL_CONNECTED && !elegooSdcp && !anycubic &&
            (brand == BRAND_BAMBU       ? fetchFrame(pc)
             : uses_moonraker(brand, pc.model) ? fetchMoonrakerSnapshot(pc, reqSlot, secret)
                                        : fetchHttpSnapshot(pc, brand, secret));
  if (g_demo) strlcpy(camMsg, "Not available in test mode", sizeof(camMsg));
  Serial.printf("[%s] camera snapshot %s in %lu ms %s\n", pc.name, ok ? "ok" : "failed", (unsigned long)(millis() - t0), camMsg);
  camState = ok ? 2 : 3;
  vTaskDelete(nullptr);
}

// ---------------------------------------------------------------------
bool camera_request(uint8_t slot, int maxW, int maxH) {
  if (camState == 1) return false;
  if (camPx) { free(camPx); camPx = nullptr; }
  reqSlot = slot;
  reqMaxW = maxW;
  reqMaxH = maxH;
  camState = 1;
  if (xTaskCreatePinnedToCoreWithCaps(camTask, "cam", 12288, nullptr, 1, nullptr, 0, MALLOC_CAP_SPIRAM) != pdPASS &&
      xTaskCreatePinnedToCore(camTask, "cam", 12288, nullptr, 1, nullptr, 0) != pdPASS) {
    camState = 3;
    strlcpy(camMsg, "Out of memory", sizeof(camMsg));
  }
  return true;
}

// 0 = still loading, 1 = picture ready (px/w/h now owned by the caller), -1 = failed (msg)
int camera_take(uint16_t*& px, int& w, int& h, const char*& msg) {
  int st = camState;
  if (st == 1) return 0;
  if (st == 2) {
    px = camPx; w = camW; h = camH;
    camPx = nullptr;
    camState = 0;
    return 1;
  }
  if (st == 3) {
    msg = camMsg;
    camState = 0;
    return -1;
  }
  return 0;
}
