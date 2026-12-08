// JPEG decoder for the live camera. Two decoders:
//  - ESP_NEW_JPEG by Espressif (part of the ESP-IDF build): uses the vector instructions of the
//    ESP32-S3, several times faster. Can be switched off with CAMERA_FAST_JPEG in config.h.
//  - TJpgDec (part of LVGL) for everything the fast one refuses.
// Both deliver the picture in small pieces, which are scaled right away: a whole 1920 x 1080
// picture would need 4 MB.
#include "jpeg.h"
#include "model.h"
#include "board.h"
#include <esp_heap_caps.h>
#include <lvgl.h>
#include <libs/tjpgd/tjpgd.h>

#if CAMERA_FAST_JPEG && __has_include(<esp_jpeg_dec.h>)
#include <esp_jpeg_dec.h>
#define FAST_JPEG 1
#else
#define FAST_JPEG 0
#endif

#define PSRAM_SPARE    (256 * 1024)   // stays free for the printer connections and previews

// Internal RAM is scarce, and WiFi and the encrypted printer connections cannot work without it:
// every packet that is sent needs a piece. The decoders are a little faster with their working
// memory there (10 KB), but may only take what is not needed elsewhere - otherwise PSRAM.
#define INTERNAL_SPARE (24 * 1024)

static void* workMem(size_t n, size_t align) {   // zeroed
  void* p = nullptr;
  if (heap_caps_get_free_size(MALLOC_CAP_DMA) > n + INTERNAL_SPARE)
    p = heap_caps_aligned_calloc(align, 1, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  return p ? p : heap_caps_aligned_calloc(align, 1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

// ESP_NEW_JPEG itself takes internal RAM down to the last byte: these replace two of its
// functions (platformio.ini: --wrap)
extern "C" void* __wrap_jpeg_calloc_inner(size_t n) { return workMem(n, 16); }
extern "C" void* __wrap_jpeg_calloc_align_inner(size_t n, int align) { return workMem(n, align); }

struct Dec {
  JpegPicture& p;
  size_t   pos;           // TJpgDec: read position
  uint16_t xmap[SCREEN_W];   // output column -> source column
  uint32_t rested;        // millis() of the last break
};

// size of a picture that fits into maxW x maxH with the right proportions on the glass
static void fitSize(JpegPicture& p, int maxW, int maxH) {
  float hFromW = (float)maxW * p.srcH / (p.srcW * PIX_ASPECT);
  if (hFromW <= maxH) { p.w = maxW; p.h = (int)hFromW; }
  else { p.h = maxH; p.w = (int)((float)maxH * p.srcW * PIX_ASPECT / p.srcH); }
  p.w = constrain(p.w, 1, SCREEN_W);
  p.h = constrain(p.h, 1, SCREEN_H);
}

// the size of the JPEG is known: make the picture
static bool newPicture(Dec& d, int srcW, int srcH) {
  JpegPicture& p = d.p;
  p.srcW = srcW;
  p.srcH = srcH;
  fitSize(p, p.maxW, p.maxH);
  const size_t need = (size_t)p.w * p.h * 2;
  if (p.halfFor != p.maxW && heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > need + PSRAM_SPARE)
    p.px = (uint16_t*)heap_caps_malloc(need, MALLOC_CAP_SPIRAM);
  if (!p.px) {   // memory is short (8 printers with previews): half the size, the UI enlarges it
    p.halfFor = p.maxW;
    fitSize(p, p.maxW / 2, p.maxH / 2);
    p.px = (uint16_t*)heap_caps_malloc((size_t)p.w * p.h * 2, MALLOC_CAP_SPIRAM);
  }
  for (int x = 0; x < p.w; x++) d.xmap[x] = x * srcW / p.w;
  return p.px != nullptr;
}

static void drop(JpegPicture& p) {
  free(p.px);
  p.px = nullptr;
}

// A big picture takes seconds. Without breaks the core's idle task would starve, and the task
// watchdog restarts the display after 5 s. False: give up.
static bool rest(Dec& d) {
  if (millis() - d.rested > 200) {
    vTaskDelay(pdMS_TO_TICKS(2));
    d.rested = millis();
  }
  return d.p.alive();
}

// ---------------------------------------------------------------------
//  ESP_NEW_JPEG
// ---------------------------------------------------------------------
#if FAST_JPEG
static inline uint16_t mix(uint16_t a, uint16_t b) { return (a & b) + (((a ^ b) & 0xF7DE) >> 1); }   // average

// lines y0 .. y0 + n - 1 of the JPEG (RGB565): fill the output lines that lie in them
static void putLines(Dec& d, const uint16_t* src, int y0, int n) {
  JpegPicture& p = d.p;
  // making it smaller: the average of four pixels
  const int dx = p.srcW > p.w ? max(1, p.srcW / p.w / 2) : 0;
  const int dy = p.srcH > p.h ? max(1, p.srcH / p.h / 2) : 0;
  int full = p.w;                                    // columns whose right neighbor is inside the picture
  while (full > 0 && d.xmap[full - 1] + dx >= p.srcW) full--;
  for (int oy = (y0 * p.h + p.srcH - 1) / p.srcH; oy < p.h; oy++) {
    const int sy = oy * p.srcH / p.h - y0;
    if (sy >= n) break;
    const uint16_t* a = src + (size_t)sy * p.srcW;
    const uint16_t* b = src + (size_t)min(sy + dy, n - 1) * p.srcW;
    uint16_t* out = p.px + (size_t)oy * p.w;
    for (int x = 0; x < full; x++) {
      const int sx = d.xmap[x];
      out[x] = mix(mix(a[sx], a[sx + dx]), mix(b[sx], b[sx + dx]));
    }
    for (int x = full; x < p.w; x++) out[x] = mix(a[d.xmap[x]], b[d.xmap[x]]);
  }
}

static bool decodeFast(Dec& d) {
  JpegPicture& p = d.p;
  jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
  cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;
  cfg.block_enable = true;   // 8 or 16 lines at a time
  jpeg_dec_handle_t dec = nullptr;
  if (jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) return false;
  jpeg_dec_io_t io = {};
  io.inbuf = (uint8_t*)p.jpg;
  io.inbuf_len = (int)p.len;
  jpeg_dec_header_info_t info = {};
  int bytes = 0, blocks = 0;
  uint8_t* buf = nullptr;
  bool ok = jpeg_dec_parse_header(dec, &io, &info) == JPEG_ERR_OK && info.width && info.height &&
            info.width % 8 == 0 && info.height % 8 == 0 &&   // needed for block mode
            jpeg_dec_get_outbuf_len(dec, &bytes) == JPEG_ERR_OK && bytes > 0 &&
            jpeg_dec_get_process_count(dec, &blocks) == JPEG_ERR_OK && blocks > 0 &&
            (buf = (uint8_t*)heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM)) && newPicture(d, info.width, info.height);
  io.outbuf = buf;
  int y = 0;
  for (int i = 0; ok && i < blocks; i++) {
    ok = rest(d) && jpeg_dec_process(dec, &io) == JPEG_ERR_OK;
    const int n = min(io.out_size / (p.srcW * 2), p.srcH - y);
    ok = ok && n > 0;
    if (ok) putLines(d, (const uint16_t*)buf, y, n);
    y += n;
  }
  heap_caps_free(buf);
  jpeg_dec_close(dec);
  ok = ok && y == p.srcH;
  if (!ok) drop(p);
  return ok;
}
#endif

// ---------------------------------------------------------------------
//  TJpgDec
// ---------------------------------------------------------------------
static size_t jpgIn(JDEC* jd, uint8_t* buf, size_t n) {
  Dec* d = (Dec*)jd->device;
  size_t left = d->p.len - d->pos;
  if (n > left) n = left;
  if (buf) memcpy(buf, d->p.jpg + d->pos, n);
  d->pos += n;
  return n;
}

// one block (8 x 8 .. 16 x 16 pixels) of the JPEG: fill the output pixels that lie in it
static int jpgOut(JDEC* jd, void* bmp, JRECT* r) {
  Dec& d = *(Dec*)jd->device;
  JpegPicture& p = d.p;
  if (!r->left && !rest(d)) return 0;
  const uint8_t* px = (const uint8_t*)bmp;   // blue, green, red
  const int w = r->right - r->left + 1, h = r->bottom - r->top + 1;
  const int boxW = max(1, p.srcW / p.w), boxH = max(1, p.srcH / p.h);   // averaged into one output pixel
  const int x0 = (r->left * p.w + p.srcW - 1) / p.srcW;
  for (int oy = (r->top * p.h + p.srcH - 1) / p.srcH; oy < p.h; oy++) {
    int sy = oy * p.srcH / p.h - r->top;
    if (sy >= h) break;
    const int y1 = min(sy + boxH, h);
    uint16_t* out = p.px + (size_t)oy * p.w;
    for (int ox = x0; ox < p.w; ox++) {
      int sx = d.xmap[ox] - r->left;
      if (sx >= w) break;
      const int x1 = min(sx + boxW, w);
      uint32_t sr = 0, sg = 0, sb = 0;
      for (int y = sy; y < y1; y++) {
        const uint8_t* q = px + (y * w + sx) * 3;
        for (int x = sx; x < x1; x++, q += 3) { sb += q[0]; sg += q[1]; sr += q[2]; }
      }
      const uint32_t n = (y1 - sy) * (x1 - sx);
      if (n > 1) { sr /= n; sg /= n; sb /= n; }
      out[ox] = ((sr & 0xF8) << 8) | ((sg & 0xFC) << 3) | (sb >> 3);
    }
  }
  return 1;
}

static bool decodeSlow(Dec& d) {
  JpegPicture& p = d.p;
  const size_t POOL = 8192;
  void* pool = workMem(POOL, 16);
  JDEC jd;
  JRESULT rc = pool ? jd_prepare(&jd, jpgIn, pool, POOL, &d) : JDR_MEM1;
  if (rc == JDR_OK) rc = newPicture(d, jd.width, jd.height) ? jd_decomp(&jd, jpgOut, 0) : JDR_MEM1;
  heap_caps_free(pool);
  if (rc == JDR_OK) return true;
  if (rc == JDR_MEM1) strlcpy(p.msg, "Out of memory", sizeof(p.msg));
  else snprintf(p.msg, sizeof(p.msg), "Unsupported camera picture (%d)", (int)rc);
  drop(p);
  return false;
}

// ---------------------------------------------------------------------
bool jpeg_decode(JpegPicture& p) {
  p.px = nullptr;
  p.msg[0] = 0;
  Dec* d = (Dec*)workMem(sizeof(Dec), 16);
  if (!d) { strlcpy(p.msg, "Out of memory", sizeof(p.msg)); return false; }
  new (d) Dec{ p };
  d->rested = millis();
  p.fast = false;
#if FAST_JPEG
  if (p.refused < 3) {   // a camera with pictures it cannot decode: do not try every time
    p.fast = decodeFast(*d);
    p.refused = p.fast ? 0 : p.refused + 1;
  }
#endif
  bool ok = p.fast || (p.alive() && decodeSlow(*d));
  heap_caps_free(d);
  return ok;
}
