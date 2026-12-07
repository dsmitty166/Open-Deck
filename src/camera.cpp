// Live camera view of one printer (opened from the detail page). Cameras that send JPEG
// pictures are supported; H.264 video (Bambu X1 / H2 / P2S, Creality K2 / SparkX, Elegoo resin,
// Anycubic) is too heavy to decode on this chip. For Bambu Lab printers Bambuddy can convert it.
//   Bambu Lab, all     Bambuddy (github.com/maziggy/bambuddy) on a computer in the network, if
//                      its address is set (Settings > Camera): MJPEG
//   Bambu Lab A1 / P1  port 6000, TLS, LAN access code: after an 80-byte login the printer
//                      keeps sending JPEG pictures, each with a 16-byte header
//   Creality K1        MJPEG streamer on port 8080
//   Klipper            the webcam's stream (MJPEG) or snapshot address, asked from Moonraker
//   Elegoo Centauri    MJPEG on port 3031, switched on with an SDCP command
//   Prusa              PrusaLink snapshots, again and again
// One task (core 0, away from the UI) reads the pictures, decodes them with TJpgDec (from LVGL)
// and scales them while decoding to the requested size, corrected for the panel's non-square
// pixels. Pictures the display is too slow for wait at the printer: there is always only one
// on its way to the UI.
#include "model.h"
#include "board.h"
#include "http_util.h"
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <freertos/idf_additions.h>
#include <lvgl.h>
#include <libs/tjpgd/tjpgd.h>

#define JPG_MAX      (2 * 1024 * 1024)
#define PSRAM_SPARE  (256 * 1024)   // stays free for the printer connections and previews
#define IDLE_MS      10000    // no data for this long: connection lost
#define BAMBUDDY_MS  20000    // the same for Bambuddy: starting the video conversion takes a moment
#define SNAP_MS      700      // snapshot cameras: one picture every ... ms
#define RETRY_MS     2000     // connection lost: next attempt
#define MAX_RETRIES  15

// ---------------------------------------------------------------------
//  Shared with the UI (LOCK / UNLOCK)
// ---------------------------------------------------------------------
static volatile uint32_t camGen = 0;   // changes when a view is opened or closed: the task gives up the old one
static int        camSlot = -1;        // -1: no view open
static int        camMaxW, camMaxH;
static CamState   camState = CAM_LOADING;
static char       camMsg[64];
static uint16_t*  camPx = nullptr;     // newest picture (RGB565), not yet taken by the UI
static int        camW, camH;
static TaskHandle_t camTaskH = nullptr;

// ---------------------------------------------------------------------
//  The view the task is working on (only used by the task)
// ---------------------------------------------------------------------
struct CamUrl { char host[64]; uint16_t port; char path[192]; };
static struct {
  uint32_t      gen;
  uint8_t       slot, brand;
  PrinterConfig pc;
  char          secret[48];
  char          msg[64];        // why it does not work
  uint8_t*      jpg;            // the picture being received
  size_t        cap;
  uint32_t      frames;         // pictures shown so far
  uint8_t       bad;            // pictures in a row that could not be decoded
  int           halfFor;        // memory was too short for pictures of this width: half the size
  CamUrl        url[2];         // HTTP cameras: addresses to try
  uint8_t       urls;
  uint32_t      idleMs;         // no data for this long: connection lost
  char          bbAddr[64], bbKey[64];   // Bambuddy
  uint32_t      logAt, logFrames, logDecode;
} job;

static bool alive() { return camGen == job.gen; }
static void setMsg(const char* m) { strlcpy(job.msg, m, sizeof(job.msg)); }

// waits; false when the view was closed meanwhile
static bool pauseMs(uint32_t ms) {
  uint32_t t0 = millis();
  while (alive() && millis() - t0 < ms) vTaskDelay(pdMS_TO_TICKS(5));
  return alive();
}

static void report(CamState st) {
  LOCK();
  if (alive()) {
    camState = st;
    strlcpy(camMsg, job.msg, sizeof(camMsg));
  }
  UNLOCK();
}

static bool reserve(size_t n) {
  if (n <= job.cap) return true;
  size_t cap = max(n + n / 4, (size_t)65536);
  uint8_t* p = n <= JPG_MAX ? (uint8_t*)heap_caps_realloc(job.jpg, cap, MALLOC_CAP_SPIRAM) : nullptr;
  if (!p) { setMsg("Out of memory"); return false; }
  job.jpg = p;
  job.cap = cap;
  return true;
}

// ---------------------------------------------------------------------
//  JPEG decode, scaled on the fly (up or down) to the size of the view
// ---------------------------------------------------------------------
struct Dec {
  const uint8_t* src;
  size_t len, pos;
  int srcW, srcH, outW, outH;
  int boxW, boxH;         // source pixels averaged into one output pixel
  uint16_t* px;
  uint16_t* xmap;         // output column -> source column
  uint32_t rested;        // millis() of the last break
};

static size_t jpgIn(JDEC* jd, uint8_t* buf, size_t n) {
  Dec* d = (Dec*)jd->device;
  size_t left = d->len - d->pos;
  if (n > left) n = left;
  if (buf) memcpy(buf, d->src + d->pos, n);
  d->pos += n;
  return n;
}

// one block (8 x 8 .. 16 x 16 pixels) of the picture: fill the output pixels that lie in it
static int jpgOut(JDEC* jd, void* bmp, JRECT* r) {
  Dec* d = (Dec*)jd->device;
  if (!alive()) return 0;
  // A big picture takes seconds. Without breaks the core's idle task would starve, and the
  // task watchdog restarts the display after 5 s.
  if (!r->left && millis() - d->rested > 200) {
    vTaskDelay(pdMS_TO_TICKS(2));
    d->rested = millis();
  }
  const uint8_t* px = (const uint8_t*)bmp;   // blue, green, red
  const int w = r->right - r->left + 1, h = r->bottom - r->top + 1;
  const int x0 = (r->left * d->outW + d->srcW - 1) / d->srcW;
  for (int oy = (r->top * d->outH + d->srcH - 1) / d->srcH; oy < d->outH; oy++) {
    int sy = oy * d->srcH / d->outH - r->top;
    if (sy >= h) break;
    const int y1 = min(sy + d->boxH, h);
    uint16_t* out = d->px + (size_t)oy * d->outW;
    for (int ox = x0; ox < d->outW; ox++) {
      int sx = d->xmap[ox] - r->left;
      if (sx >= w) break;
      const int x1 = min(sx + d->boxW, w);
      uint32_t sr = 0, sg = 0, sb = 0;
      for (int y = sy; y < y1; y++) {
        const uint8_t* p = px + (y * w + sx) * 3;
        for (int x = sx; x < x1; x++, p += 3) { sb += p[0]; sg += p[1]; sr += p[2]; }
      }
      const uint32_t n = (y1 - sy) * (x1 - sx);
      if (n > 1) { sr /= n; sg /= n; sb /= n; }
      out[ox] = ((sr & 0xF8) << 8) | ((sg & 0xFC) << 3) | (sb >> 3);
    }
  }
  return 1;
}

// size of a picture that fits into maxW x maxH with the right proportions on the glass
static void fitSize(Dec& d, int maxW, int maxH) {
  float hFromW = (float)maxW * d.srcH / (d.srcW * PIX_ASPECT);
  if (hFromW <= maxH) { d.outW = maxW; d.outH = (int)hFromW; }
  else { d.outH = maxH; d.outW = (int)((float)maxH * d.srcW * PIX_ASPECT / d.srcH); }
  d.outW = constrain(d.outW, 1, SCREEN_W);
  d.outH = constrain(d.outH, 1, SCREEN_H);
}

// picture into a new buffer (d.px, RGB565)
static bool decodeJpeg(Dec& d, int maxW, int maxH) {
  const size_t POOL = 8192;
  uint8_t* pool = (uint8_t*)heap_caps_malloc(POOL + SCREEN_W * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!pool) { setMsg("Out of memory"); return false; }
  d.xmap = (uint16_t*)(pool + POOL);
  JDEC jd;
  JRESULT rc = jd_prepare(&jd, jpgIn, pool, POOL, &d);
  if (rc == JDR_OK) {
    d.srcW = jd.width;
    d.srcH = jd.height;
    fitSize(d, maxW, maxH);
    const size_t need = (size_t)d.outW * d.outH * 2;
    if (job.halfFor != maxW && heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > need + PSRAM_SPARE)
      d.px = (uint16_t*)heap_caps_malloc(need, MALLOC_CAP_SPIRAM);
    if (!d.px) {   // memory is short (8 printers with previews): half the size, the UI enlarges it
      job.halfFor = maxW;
      fitSize(d, maxW / 2, maxH / 2);
      d.px = (uint16_t*)heap_caps_malloc((size_t)d.outW * d.outH * 2, MALLOC_CAP_SPIRAM);
    }
    if (d.px) {
      d.boxW = max(1, d.srcW / d.outW);
      d.boxH = max(1, d.srcH / d.outH);
      for (int x = 0; x < d.outW; x++) d.xmap[x] = x * d.srcW / d.outW;
      rc = jd_decomp(&jd, jpgOut, 0);
    }
  }
  heap_caps_free(pool);
  if (rc == JDR_OK && d.px) return true;
  if (rc == JDR_OK) setMsg("Out of memory");
  else snprintf(job.msg, sizeof(job.msg), "Unsupported camera picture (%d)", (int)rc);
  free(d.px);
  d.px = nullptr;
  return false;
}

// Decodes one received picture and hands it to the UI. False: stop reading from this camera.
static bool showFrame(const uint8_t* jpg, size_t len) {
  for (;;) {   // the UI has not taken the previous picture yet
    LOCK();
    bool waiting = camPx != nullptr;
    UNLOCK();
    if (!waiting) break;
    if (!pauseMs(10)) return false;
  }
  LOCK();
  int maxW = camMaxW, maxH = camMaxH;
  UNLOCK();
  Dec d = {};
  d.src = jpg;
  d.len = len;
  uint32_t t0 = millis();
  d.rested = t0;
  if (!decodeJpeg(d, maxW, maxH)) return alive() && ++job.bad < 3;   // one may be incomplete: try the next
  uint32_t t1 = millis();
  job.bad = 0;
  LOCK();
  bool ok = alive();
  if (ok) {
    camPx = d.px;
    camW = d.outW;
    camH = d.outH;
    camState = CAM_LIVE;
  }
  UNLOCK();
  if (!ok) { free(d.px); return false; }
  job.logDecode += t1 - t0;
  if (!job.frames++ || t1 - job.logAt > 10000) {
    uint32_t n = job.frames - job.logFrames;
    Serial.printf("[%s] camera: %d x %d (%u KB) shown as %d x %d, %.1f pictures/s, decoding %lu ms\n", job.pc.name, d.srcW,
                  d.srcH, (unsigned)(len / 1024), d.outW, d.outH, job.frames > 1 ? n * 1000.0f / (t1 - job.logAt) : 0.0f,
                  (unsigned long)(job.logDecode / n));
    job.logAt = t1;
    job.logFrames = job.frames;
    job.logDecode = 0;
  }
  return pauseMs(20);   // time for the other tasks on this core
}

// ---------------------------------------------------------------------
//  Bambu Lab A1 / P1: port 6000
// ---------------------------------------------------------------------
static bool readN(WiFiClientSecure& c, uint8_t* buf, size_t n) {
  size_t got = 0;
  uint32_t t0 = millis();
  while (got < n && alive()) {
    int av = c.available();
    if (av > 0) {
      int r = c.read(buf + got, min((size_t)av, n - got));
      if (r > 0) { got += r; t0 = millis(); }
    } else {
      if (!c.connected() || millis() - t0 > job.idleMs) return false;
      vTaskDelay(pdMS_TO_TICKS(5));
    }
  }
  return got == n;
}

static const char* const NEEDS_BAMBUDDY = "This camera needs Bambuddy (Settings > Camera)";

static void bambuCamera() {
  IPAddress ip;
  if (!ip.fromString(job.pc.ip)) { setMsg("Invalid IP address"); return; }
  WiFiClientSecure c;
  c.setInsecure();   // self-signed printer certificate
  c.setHandshakeTimeout(8);
  if (!c.connect(ip, 6000, 5000)) { setMsg("Camera not reachable"); return; }
  uint8_t auth[80] = {};
  auth[0] = 0x40;          // payload size
  auth[5] = 0x30;          // 0x3000: login
  strlcpy((char*)auth + 16, "bblp", 32);
  strlcpy((char*)auth + 48, job.pc.code, 32);
  c.write(auth, sizeof(auth));
  for (;;) {
    uint8_t hdr[16];
    if (!readN(c, hdr, 16)) { setMsg("No picture from the camera"); break; }
    uint32_t size = hdr[0] | (hdr[1] << 8) | (hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
    if (size < 100 || size > JPG_MAX) {
      // H2 / X1 series answer with an error here: their camera is an RTSPS video stream
      setMsg(NEEDS_BAMBUDDY);
      break;
    }
    if (!reserve(size)) break;
    if (!readN(c, job.jpg, size)) { setMsg("No picture from the camera"); break; }
    if (!showFrame(job.jpg, size)) break;
  }
  c.stop();
}

// ---------------------------------------------------------------------
//  HTTP cameras: MJPEG stream (multipart) or a single JPEG that is asked for again and again
// ---------------------------------------------------------------------
struct BodyReader {
  HttpAnswer& a;
  uint8_t buf[512];
  int pos = 0, len = 0;
  BodyReader(HttpAnswer& ans) : a(ans) {}

  // some bytes of the body; 0: the stream ended, stalled or the view was closed
  int some(uint8_t* dst, size_t n) {
    uint32_t t0 = millis();
    while (alive() && millis() - t0 < job.idleMs) {
      int r = http_read(a, dst, n);
      if (r > 0) return r;
      if (r < 0) return 0;
      vTaskDelay(pdMS_TO_TICKS(3));
    }
    return 0;
  }
  int get() {
    if (pos >= len) { pos = 0; len = some(buf, sizeof(buf)); }
    return pos < len ? buf[pos++] : -1;
  }
  bool bytes(uint8_t* dst, size_t n) {
    size_t k = min((size_t)(len - pos), n);   // what is already here
    memcpy(dst, buf + pos, k);
    pos += k;
    while (k < n) {
      int r = some(dst + k, n - k);
      if (!r) return false;
      k += r;
    }
    return true;
  }
  bool line(char* out, size_t n) {
    size_t k = 0;
    for (int ch; (ch = get()) >= 0;) {
      if (ch == '\n') { out[k] = 0; return true; }
      if (ch != '\r' && k < n - 1) out[k++] = (char)ch;
    }
    return false;
  }
};

// "--boundary", header lines, empty line, JPEG, and so on
static void readMjpeg(HttpAnswer& a) {
  BodyReader r(a);
  setMsg("No picture from the camera");   // if it ends before the first one
  for (;;) {
    char line[100];
    long len = -1;
    bool head = false;
    for (;;) {
      if (!r.line(line, sizeof(line))) return;
      if (!line[0]) { if (head) break; continue; }   // an empty line also ends the picture before
      head = true;
      if (!strncasecmp(line, "Content-Length:", 15)) len = atol(line + 15);
    }
    if (len > 0) {
      if (!reserve(len) || !r.bytes(job.jpg, len)) return;
    } else {   // no length given: from the start mark (FF D8) to the end mark (FF D9)
      int ch, prev = -1;
      for (len = 0; (ch = r.get()) >= 0; prev = ch) {
        if (!len) {
          if (prev != 0xFF || ch != 0xD8) continue;
          if (!reserve(2)) return;
          job.jpg[len++] = 0xFF;
        }
        if (!reserve(len + 1)) return;
        job.jpg[len++] = (uint8_t)ch;
        if (prev == 0xFF && ch == 0xD9) break;
      }
      if (ch < 0) return;
    }
    if (!showFrame(job.jpg, len)) return;
  }
}

// Reads from one address as long as it works. Returns the last HTTP status (< 0: not reachable).
static int httpCamera(const CamUrl& u, const char* user, const char* pass) {
  int st = 0;
  while (alive()) {
    HttpAnswer a;
    uint32_t t0 = millis();
    st = http_open(a, u.host, u.port, "GET", u.path, user, pass, 8000);
    if (st != 200 || !alive()) break;
    if (strcasestr(a.ctype, "multipart/")) { readMjpeg(a); break; }
    BodyReader r(a);
    size_t n = 0;
    while (millis() < a.deadline && reserve(n + 4096)) {
      int k = r.some(job.jpg + n, job.cap - n);
      if (!k) break;
      n += k;
      if (n >= 2 && (job.jpg[0] != 0xFF || job.jpg[1] != 0xD8)) break;   // not a JPEG: a web page, a video ...
    }
    a.c.stop();
    if (n < 100 || job.jpg[0] != 0xFF || job.jpg[1] != 0xD8) { setMsg("Camera picture format not supported"); break; }
    if (!showFrame(job.jpg, n)) break;
    uint32_t took = millis() - t0;
    if (took < SNAP_MS && !pauseMs(SNAP_MS - took)) break;
  }
  const char* secret = strstr(u.path, "token=");   // not into the log
  Serial.printf("[%s] camera: http://%s:%u%.*s -> %d\n", job.pc.name, u.host, u.port,
                (int)(secret ? secret - u.path : strlen(u.path)), u.path, st);
  return st;
}

static void addUrl(const char* host, uint16_t port, const char* path) {
  if (job.urls >= sizeof(job.url) / sizeof(job.url[0])) return;
  CamUrl& u = job.url[job.urls++];
  strlcpy(u.host, host, sizeof(u.host));
  u.port = port;
  snprintf(u.path, sizeof(u.path), "%s%s", path[0] == '/' ? "" : "/", path);
}

// "host:port" (port may be missing) -> host, port
static void splitHost(const char* s, size_t len, char* host, size_t n, uint16_t& port) {
  strlcpy(host, s, min(n, len + 1));
  char* col = strchr(host, ':');
  if (col) { *col = 0; port = (uint16_t)atoi(col + 1); }
}

// a webcam address from Moonraker: "http://host:port/path" or "/path" (same host, web server on port 80)
static void addWebcamUrl(const char* url) {
  if (!url[0]) return;
  if (strncmp(url, "http://", 7)) {
    if (!strstr(url, "://")) addUrl(job.pc.ip, 80, url);   // https, rtsp, webrtc: cannot be shown
    return;
  }
  const char* h = url + 7;
  const char* sl = strchr(h, '/');
  char host[64];
  uint16_t port = 80;
  splitHost(h, sl ? sl - h : strlen(h), host, sizeof(host), port);
  bool self = !host[0] || !strcmp(host, "localhost") || !strcmp(host, "127.0.0.1");
  addUrl(self ? job.pc.ip : host, port, sl ? sl : "/");
}

// Klipper: Moonraker knows the addresses of the (first) webcam
static void findWebcam(uint16_t mport) {
  const size_t N = 16384;
  if (!reserve(N)) return;
  size_t n = 0;
  if (http_request(job.pc.ip, mport, "GET", "/server/webcams/list", "", job.secret, job.jpg, N, &n, nullptr, 0, 4000) == 200) {
    JsonDocument doc;
    if (!deserializeJson(doc, (const char*)job.jpg, n))
      for (JsonObjectConst w : doc["result"]["webcams"].as<JsonArrayConst>()) {
        if (!(w["enabled"] | true)) continue;
        addWebcamUrl(w["stream_url"] | "");
        addWebcamUrl(w["snapshot_url"] | "");
        if (job.urls) return;
      }
  }
  addUrl(job.pc.ip, 80, "/webcam/?action=stream");   // the usual place
  addUrl(job.pc.ip, 80, "/webcam/?action=snapshot");
}

static void httpCameras() {
  const char *user = "", *pass = "";
  const bool sdcp = job.brand == BRAND_ELEGOO && !uses_moonraker(job.brand, job.pc.model);
  if (job.brand == BRAND_ANYCUBIC) { setMsg("Camera of Anycubic printers: not supported yet"); return; }
  if (sdcp && elegoo_is_resin(job.pc.model)) { setMsg("This printer's camera sends H.264 video - not supported"); return; }
  if (sdcp) {
    elegoo_command(job.slot, "video 1");   // the camera has to be switched on first
    if (!pauseMs(1000)) return;
  }
  if (job.brand == BRAND_PRUSA) { user = job.pc.serial; pass = job.secret; }
  if (!job.urls) {
    if (sdcp) addUrl(job.pc.ip, 3031, "/video");
    else if (job.brand == BRAND_CREALITY) {
      addUrl(job.pc.ip, 8080, "/?action=stream");
      addUrl(job.pc.ip, 8080, "/?action=snapshot");
    } else if (job.brand == BRAND_PRUSA) addUrl(job.pc.ip, 80, "/api/v1/cameras/snap");
    else {
      uint16_t mport = moonraker_port(job.slot);
      if (!mport) { setMsg("Printer not connected yet"); return; }
      findWebcam(mport);
    }
  }
  for (uint8_t i = 0; i < job.urls && alive(); i++) {
    uint32_t before = job.frames;
    job.bad = 0;
    int st = httpCamera(job.url[i], user, pass);
    if (job.frames > before) {   // this one works: the only one from now on
      if (i) job.url[0] = job.url[i];
      job.urls = 1;
      return;
    }
    if (st < 0 && job.brand == BRAND_CREALITY) {   // K2, SparkX: only WebRTC
      setMsg("This printer's camera sends H.264 video - not supported");
      return;
    }
    if (st != 200) setMsg("No camera found on this printer");
  }
}

// ---------------------------------------------------------------------
//  Bambu Lab over Bambuddy
//    GET  /api/v1/printers/                         all printers: which one has our serial number?
//    POST /api/v1/printers/camera/stream-token      with an API key: pass for the camera
//    GET  /api/v1/printers/<id>/camera/stream       MJPEG, 1920 x 1080
//  Bambuddy reads the printer's camera once and shares it between all viewers.
// ---------------------------------------------------------------------
bool bambuddy_address(const char* in, char* out, size_t n) {
  while (*in == ' ') in++;
  if (!strncasecmp(in, "http://", 7)) in += 7;
  size_t len = strcspn(in, "/ ");
  if (strstr(in, "://") || !len || in[0] == ':' || len + 6 > n) return false;   // https: not possible here
  strlcpy(out, in, len + 1);
  const char* col = strchr(out, ':');
  if (!col) strlcat(out, ":8000", n);
  else if (atoi(col + 1) < 1 || atoi(col + 1) > 65535) return false;
  return true;
}

static void bambuddyCamera() {
  char host[64], token[80] = "";
  uint16_t port = 8000;
  splitHost(job.bbAddr, strlen(job.bbAddr), host, sizeof(host), port);
  const size_t N = 96 * 1024;   // about 1 KB per printer
  if (!reserve(N)) return;
  size_t n = 0;
  int st = http_request(host, port, "GET", "/api/v1/printers/", "", job.bbKey, job.jpg, N, &n, nullptr, 0, 6000);
  if (!alive()) return;
  int id = -1;
  if (st == 200) {
    JsonDocument filter, doc;
    filter[0]["id"] = true;
    filter[0]["serial_number"] = true;
    if (!deserializeJson(doc, (const char*)job.jpg, n, DeserializationOption::Filter(filter)))
      for (JsonObjectConst p : doc.as<JsonArrayConst>())
        if (!strcasecmp(p["serial_number"] | "", job.pc.serial)) id = p["id"] | -1;
  }
  if (st == 200 && id >= 0 && job.bbKey[0]) {
    st = http_request(host, port, "POST", "/api/v1/printers/camera/stream-token", "", job.bbKey, job.jpg, N, &n, nullptr, 0, 6000);
    JsonDocument doc;
    if (st == 200 && !deserializeJson(doc, (const char*)job.jpg, n)) strlcpy(token, doc["token"] | "", sizeof(token));
    if (!alive()) return;
  }
  if (st != 200 || id < 0) {
    Serial.printf("[%s] camera: Bambuddy %s:%u -> %d, printer %d\n", job.pc.name, host, port, st, id);
    setMsg(st < 0 ? "Bambuddy not reachable (Settings > Camera)"
           : st == 401 || st == 403 ? (job.bbKey[0] ? "Bambuddy refuses the API key (Settings > Camera)"
                                                    : "Bambuddy needs an API key (Settings > Camera)")
           : st != 200 ? "No Bambuddy at this address (Settings > Camera)"
                       : "This printer is not in Bambuddy");
    return;
  }
  CamUrl u;
  strlcpy(u.host, host, sizeof(u.host));
  u.port = port;
  // 5 pictures/s is more than the display can show; Bambuddy skips what is too much
  snprintf(u.path, sizeof(u.path), "/api/v1/printers/%d/camera/stream?fps=5%s%s", id, token[0] ? "&token=" : "", token);
  uint32_t before = job.frames;
  job.idleMs = BAMBUDDY_MS;
  st = httpCamera(u, "", "");
  job.idleMs = IDLE_MS;
  if (job.frames == before && !job.bad)
    setMsg(st == 401 || st == 403 ? "Bambuddy refuses the API key (Settings > Camera)" : "Bambuddy gets no picture from the printer");
}

// models whose camera sends only H.264 video (X1, X1E, X2, P2S, H2 and H3 series)
static bool sendsVideo(const char* model) {
  for (const char* m : { "BL-P001", "BL-P002", "C13", "N6", "N7", "N10" })
    if (!strcmp(model, m)) return true;
  return !strncmp(model, "O1", 2) || !strncmp(model, "O2", 2);
}

static void bambuCameras() {
  if (!job.bbAddr[0]) {
    if (sendsVideo(job.pc.model)) setMsg(NEEDS_BAMBUDDY);
    else bambuCamera();
    return;
  }
  // Bambuddy first, also for A1 / P1: most printers serve only one viewer at a time
  uint32_t before = job.frames;
  bambuddyCamera();
  if (job.frames > before || !alive() || sendsVideo(job.pc.model)) return;
  char why[sizeof(job.msg)];
  strlcpy(why, job.msg, sizeof(why));
  job.bad = 0;
  bambuCamera();
  if (job.frames == before) setMsg(why);
}

// ---------------------------------------------------------------------
//  Task
// ---------------------------------------------------------------------
static void runView() {
  int fails = 0;
  while (alive()) {
    uint32_t before = job.frames;
    job.bad = 0;
    if (g_demo) setMsg("Not available in test mode");
    else if (WiFi.status() != WL_CONNECTED) setMsg("No WiFi connection");
    else if (job.brand == BRAND_BAMBU) bambuCameras();
    else httpCameras();
    if (!alive()) break;
    // It never worked: say why. It worked before: connect again a few times.
    fails = job.frames > before ? 0 : fails + 1;
    if (!job.frames) { report(CAM_FAILED); break; }
    if (fails >= MAX_RETRIES) { setMsg("Camera connection lost"); report(CAM_FAILED); break; }
    report(CAM_LOST);
    pauseMs(RETRY_MS);
  }
  Serial.printf("[%s] camera closed after %lu pictures%s%s\n", job.pc.name, (unsigned long)job.frames, alive() ? ": " : "",
                alive() ? job.msg : "");
  free(job.jpg);
  job.jpg = nullptr;
  job.cap = 0;
}

static void camTask(void*) {
  uint32_t done = 0;
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    LOCK();
    int slot = camSlot;
    memset(&job, 0, sizeof(job));
    job.gen = camGen;
    job.idleMs = IDLE_MS;
    strlcpy(job.bbAddr, g_set.bbAddr, sizeof(job.bbAddr));
    strlcpy(job.bbKey, g_set.bbKey, sizeof(job.bbKey));
    if (slot >= 0) {
      job.slot = slot;
      job.pc = g_slots[slot].cfg;
      job.brand = g_slots[slot].brand;
      strlcpy(job.secret, g_slots[slot].secret, sizeof(job.secret));
    }
    UNLOCK();
    if (slot < 0 || job.gen == done) continue;
    done = job.gen;
    runView();
  }
}

// ---------------------------------------------------------------------
//  UI side
// ---------------------------------------------------------------------
static void newView(int slot) {   // locked
  camGen = camGen + 1;
  camSlot = slot;
  free(camPx);
  camPx = nullptr;
  camState = CAM_LOADING;
  camMsg[0] = 0;
}

void camera_start(uint8_t slot, int maxW, int maxH) {
  if (!camTaskH &&
      xTaskCreatePinnedToCoreWithCaps(camTask, "cam", 12288, nullptr, 1, &camTaskH, 0, MALLOC_CAP_SPIRAM) != pdPASS &&
      xTaskCreatePinnedToCore(camTask, "cam", 12288, nullptr, 1, &camTaskH, 0) != pdPASS)
    camTaskH = nullptr;
  LOCK();
  newView(slot);
  camMaxW = maxW;
  camMaxH = maxH;
  if (!camTaskH) {
    camState = CAM_FAILED;
    strlcpy(camMsg, "Out of memory", sizeof(camMsg));
  }
  UNLOCK();
  if (camTaskH) xTaskNotifyGive(camTaskH);
}

void camera_resize(int maxW, int maxH) {
  LOCK();
  camMaxW = maxW;
  camMaxH = maxH;
  UNLOCK();
}

void camera_stop() {
  LOCK();
  newView(-1);
  UNLOCK();
}

CamState camera_poll(uint16_t*& px, int& w, int& h, char* msg, size_t n) {
  LOCK();
  CamState st = camState;
  px = camPx;
  w = camW;
  h = camH;
  camPx = nullptr;
  strlcpy(msg, camMsg, n);
  UNLOCK();
  return st;
}
