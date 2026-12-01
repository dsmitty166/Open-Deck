// Screensaver (shown after the set idle time when no printer is preparing / printing / paused):
//  - background: "slicer layer" contour lines in emerald / cyan, a soft aurora glow,
//    vignette and a glowing divider - rendered once into an image on core 0 (static)
//  - glowing particles drifting slowly upwards (25 updates per second, sub-pixel smooth)
//  - big clock with pulsing cyan colon dots, seconds, date
//  - one slim pill per reachable printer: status dot, name, percent + hairline progress
// Tap anywhere to close.
#include "ui.h"
#include <esp_heap_caps.h>
#include <freertos/idf_additions.h>
#include <esp_random.h>

#define CLOCK_Y    112
#define DATE_Y     296
#define DIVIDER_Y  330
#define PILL_Y     418
#define PILL_H     46
#define N_PART     30

// ---------------------------------------------------------------------
//  Background rendering
//  The static part (base color, aurora glow, vignette, dithering) is computed once into
//  baseBuf (~2 s, on core 0). Each wave update only copies it and blends the 22 contour
//  lines and the divider on top (~50 ms). One display buffer, updated in place.
// ---------------------------------------------------------------------
#define LAYERS 22
static uint16_t*      baseBuf = nullptr;
static uint16_t*      bgBuf = nullptr;
static lv_image_dsc_t bgDsc;
static volatile bool  bgReady = false;   // new picture in bgBuf
static volatile bool  bgBusy = false;
static float          bgPhase = 0;

static inline float vignette(int x, int y) {
  const int W = SCREEN_W, H = SCREEN_H;
  float vy = y / (float)H;
  float lin = vy < 0.24f ? 0.45f + 0.55f * (vy / 0.24f) : (vy > 0.64f ? 1 - 0.75f * ((vy - 0.64f) / 0.36f) : 1);
  float ex = (x - W * 0.5f) / (W * 0.36f), ey = (y - H * 0.44f) / (H * 0.31f);
  float e = sqrtf(ex * ex + ey * ey);
  float u = fminf(fmaxf((e - 0.3f) / 1.2f, 0.0f), 1.0f);
  return (1 - 0.6f * u * u * (3 - 2 * u)) * lin;   // smooth, no visible edge
}

static void computeBase(uint16_t* out) {
  const int W = SCREEN_W, H = SCREEN_H;
  static const uint8_t bayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
  const float acx = W * 0.5f, acy = H * 0.46f;
  for (int y = 0; y < H; y++) {
    for (int x = 0; x < W; x++) {
      float r = 5, g = 8, b = 10;
      float dx = (x - acx) / PIX_ASPECT, dy = y - acy;
      float d = sqrtf(dx * dx + dy * dy) / 440.0f;
      if (d < 1) {   // aurora glow (ellipse corrected for the non-square pixels)
        float k = 1 - d, k2 = 0.09f * k * k, k1 = 0.07f * k;
        r += 6 * k2 + 5 * k1; g += 182 * k2 + 150 * k1; b += 212 * k2 + 105 * k1;
      }
      float m = vignette(x, y);
      float dd = (bayer[y & 3][x & 3] - 7.5f) / 16.0f;   // dithering against banding
      int R = (int)(r * m / 8.0f + dd), G = (int)(g * m / 4.0f + dd), B = (int)(b * m / 8.0f + dd);
      R = constrain(R, 0, 31); G = constrain(G, 0, 63); B = constrain(B, 0, 31);
      out[(size_t)y * W + x] = (R << 11) | (G << 5) | B;
    }
  }
}

static inline void blend565(uint16_t* px, float r, float g, float b, float a) {
  uint16_t v = *px;
  int R = ((v >> 11) & 31) + (int)(r * a / 8.0f + 0.5f);
  int G = ((v >> 5) & 63) + (int)(g * a / 4.0f + 0.5f);
  int B = (v & 31) + (int)(b * a / 8.0f + 0.5f);
  *px = (min(R, 31) << 11) | (min(G, 63) << 5) | min(B, 31);
}

static void renderBg(uint16_t* out, float t) {
  const int W = SCREEN_W, H = SCREEN_H;
  memcpy(out, baseBuf, (size_t)W * H * 2);
  // slicer-layer contour lines, anti-aliased over two rows
  for (int i = 0; i < LAYERS; i++) {
    float prog = i / (float)(LAYERS - 1);
    float baseY = 58 + prog * 365;
    bool cyan = i % 3 == 0;
    float a = 1.35f * fmaxf(0.05f, 0.26f - fabsf(prog - 0.46f) * 0.22f);
    float r = cyan ? 34 : 16, g = cyan ? 211 : 185, b = cyan ? 238 : 129;
    float wide = (i % 4 == 0) ? 1.35f : 0.9f;
    for (int x = 0; x < W; x++) {
      float nx = x / (float)W;
      float w1 = sinf(nx * 4.2f + t + i * 0.22f) * 16;
      float w2 = cosf(nx * 7.5f - t * 0.75f + i * 0.14f) * 7.5f;
      float rg = sinf(nx * 2.1f + i * 0.32f - t * 0.4f) * 12;
      float env = sinf(nx * 3.14159f);
      float yy = baseY + (w1 + w2 + rg) * (0.45f + env * 0.65f);
      int y0 = (int)floorf(yy);
      float f = yy - y0;
      float cov[3] = { (1 - f) * wide, f * wide, wide > 1.2f ? 0.35f : 0 };
      int rows[3] = { y0, y0 + 1, y0 - 1 };
      for (int k = 0; k < 3; k++) {
        int py = rows[k];
        if (py < 0 || py >= H || cov[k] <= 0) continue;
        blend565(out + (size_t)py * W + x, r, g, b, a * fminf(cov[k], 1.0f) * vignette(x, py));
      }
    }
  }
  // glowing divider under the date
  for (int y = DIVIDER_Y - 3; y <= DIVIDER_Y + 3; y++) {
    float vyd = (y == DIVIDER_Y) ? 1.0f : 0.18f / fabsf((float)(y - DIVIDER_Y));
    for (int x = W / 2 - 170; x <= W / 2 + 170; x++) {
      float u = fabsf(x - W / 2.0f) / 170.0f;
      float k = (u < 0.6f) ? 1 - u * 0.9f : (1 - u) * 1.15f;
      if (u < 0.35f) blend565(out + (size_t)y * W + x, 34, 211, 238, 0.75f * k * vyd);
      else blend565(out + (size_t)y * W + x, 16, 185, 129, 0.5f * k * vyd);
    }
  }
}

static void bgTask(void*) {
  uint32_t t0 = millis();
  bool first = !baseBuf;
  if (!baseBuf) {
    baseBuf = (uint16_t*)heap_caps_malloc((size_t)SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    if (baseBuf) computeBase(baseBuf);
  }
  if (baseBuf) {
    renderBg(bgBuf, bgPhase);
    bgReady = true;
  }
  Serial.printf("[saver] background %s in %lu ms\n", first ? "built" : "updated", (unsigned long)(millis() - t0));
  bgBusy = false;
  vTaskDelete(nullptr);
}

static bool startBgRender() {
  if (bgBusy) return false;
  if (!bgBuf) {
    bgBuf = (uint16_t*)heap_caps_malloc((size_t)SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    if (!bgBuf) return false;
    memset(bgBuf, 0, (size_t)SCREEN_W * SCREEN_H * 2);
    bgDsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    bgDsc.header.cf = LV_COLOR_FORMAT_RGB565;
    bgDsc.header.w = SCREEN_W;
    bgDsc.header.h = SCREEN_H;
    bgDsc.header.stride = SCREEN_W * 2;
    bgDsc.data_size = SCREEN_W * SCREEN_H * 2;
    bgDsc.data = (const uint8_t*)bgBuf;
  }
  bgBusy = true;
  if (xTaskCreatePinnedToCoreWithCaps(bgTask, "saverbg", 6144, nullptr, 1, nullptr, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
    bgBusy = false;
    return false;
  }
  return true;
}
// ---------------------------------------------------------------------
//  Particles
// ---------------------------------------------------------------------
// Glowing dots: bright core + soft gradient. Objects can only sit on whole pixels, so each
// color is pre-rendered with 4 x 4 quarter-pixel offsets; per frame the variant matching
// the exact position is used -> smooth movement instead of jumping from pixel to pixel.
#define SPR_H   28
#define SPR_SUB 4
static lv_image_dsc_t sprDsc[2][SPR_SUB * SPR_SUB];

static void makeSprites(int ci, uint8_t r, uint8_t g, uint8_t b) {
  const int H = SPR_H, W = TW(SPR_H);
  for (int qy = 0; qy < SPR_SUB; qy++)
    for (int qx = 0; qx < SPR_SUB; qx++) {
      uint8_t* buf = (uint8_t*)heap_caps_calloc(W * H, 4, MALLOC_CAP_SPIRAM);
      if (!buf) return;
      float cx = (W - 1) * 0.5f + qx / (float)SPR_SUB, cy = (H - 1) * 0.5f + qy / (float)SPR_SUB;
      for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
          float dx = (x - cx) / PIX_ASPECT, dy = y - cy;
          float d = sqrtf(dx * dx + dy * dy) / (H * 0.5f);   // 0 center .. 1 edge
          float core = expf(-(d / 0.13f) * (d / 0.13f));
          float glow = 0.5f * expf(-(d / 0.45f) * (d / 0.45f));
          float a = fminf(1.0f, core + glow);
          if (d >= 1) a = 0;
          uint8_t* p = buf + (y * W + x) * 4;
          p[0] = (uint8_t)(b + (250 - b) * core);   // core tints to near-white
          p[1] = (uint8_t)(g + (253 - g) * core);
          p[2] = (uint8_t)(r + (240 - r) * core);
          p[3] = (uint8_t)(a * 255);
        }
      lv_image_dsc_t& d = sprDsc[ci][qy * SPR_SUB + qx];
      d.header.magic = LV_IMAGE_HEADER_MAGIC;
      d.header.cf = LV_COLOR_FORMAT_ARGB8888;
      d.header.w = W;
      d.header.h = H;
      d.header.stride = W * 4;
      d.data_size = W * H * 4;
      d.data = buf;
    }
}

struct Particle { float x, y, vy, ph, fr, amp, alpha, pulse, scale; uint8_t color; int8_t sub; lv_obj_t* img; };
static Particle parts[N_PART];

static float frand() { return (esp_random() & 0xFFFF) / 65535.0f; }

static void resetParticle(Particle& p, bool anyY) {
  p.x = frand() * SCREEN_W;
  p.y = anyY ? frand() * SCREEN_H : SCREEN_H + SPR_H;
  p.vy = -(0.12f + frand() * 0.3f);       // pixels per frame (20 frames/s)
  p.ph = frand() * 6.28f;
  p.fr = 0.01f + frand() * 0.02f;
  p.amp = 0.15f + frand() * 0.3f;
  p.alpha = 0.35f + frand() * 0.5f;
  p.pulse = frand() * 6.28f;
}
// ---------------------------------------------------------------------
//  UI
// ---------------------------------------------------------------------
static lv_obj_t *root = nullptr, *bgImg, *hh, *mm, *ss, *date, *dots[2], *pillRow;
static lv_timer_t* animTimer = nullptr;
static bool        active = false;
static bool        preview = false;   // opened from the settings: stays until touched
static uint32_t    lastBg = 0, lastPills = 0;
static char        pillKey[256];

static void onTap(lv_event_t*) { saver_hide(); }

static lv_obj_t* lbl(lv_obj_t* p, const lv_font_t* f, lv_color_t c) {
  lv_obj_t* l = ui_label(p, f, c, "");
  lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE);
  return l;
}

void saver_build() {
  root = ui_box(lv_layer_sys(), 0, 0, SCREEN_W, SCREEN_H);
  lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(root, lv_color_hex(0x05080A), 0);
  lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
  lv_obj_add_event_cb(root, onTap, LV_EVENT_CLICKED, nullptr);
  bgImg = lv_image_create(root);
  lv_obj_set_pos(bgImg, 0, 0);
  lv_obj_remove_flag(bgImg, LV_OBJ_FLAG_CLICKABLE);

  makeSprites(0, 34, 211, 238);    // cyan
  makeSprites(1, 16, 185, 129);    // emerald
  for (int i = 0; i < N_PART; i++) {
    parts[i].img = lv_image_create(root);
    parts[i].color = i % 3 == 0 ? 1 : 0;
    parts[i].sub = -1;
    lv_obj_remove_flag(parts[i].img, LV_OBJ_FLAG_CLICKABLE);
    resetParticle(parts[i], true);
  }

  // clock: HH : MM ss
  hh = lbl(root, B120, C_TEXT);
  mm = lbl(root, B120, C_TEXT);
  ss = lbl(root, S18, lv_color_hex(0x67C8D8));
  for (int i = 0; i < 2; i++) {
    dots[i] = ui_box(root, 0, 0, TW(16), 16);
    lv_obj_set_style_radius(dots[i], LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dots[i], lv_color_hex(0x22D3EE), 0);
    lv_obj_set_style_bg_opa(dots[i], LV_OPA_COVER, 0);
    lv_obj_remove_flag(dots[i], LV_OBJ_FLAG_CLICKABLE);
  }
  date = lbl(root, S14, lv_color_hex(0xB4BEC8));
  lv_obj_set_style_text_letter_space(date, 4, 0);

  pillRow = ui_box(root, 0, PILL_Y - 50, SCREEN_W, PILL_H * 2 + 60);
  lv_obj_remove_flag(pillRow, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
}

static void layoutClock() {
  lv_obj_update_layout(root);
  int wh = lv_obj_get_width(hh), wm = lv_obj_get_width(mm), wsec = lv_obj_get_width(ss);
  int gap = TW(16) + 26;
  int total = wh + gap + wm + 10 + wsec;
  int x = (SCREEN_W - total) / 2;
  lv_obj_set_pos(hh, x, CLOCK_Y);
  int cx = x + wh + gap / 2 - TW(16) / 2;
  lv_obj_set_pos(dots[0], cx, CLOCK_Y + 44);
  lv_obj_set_pos(dots[1], cx, CLOCK_Y + 100);
  lv_obj_set_pos(mm, x + wh + gap, CLOCK_Y);
  lv_obj_set_pos(ss, x + wh + gap + wm + 10, CLOCK_Y + 118);
  lv_obj_update_layout(date);
  lv_obj_set_pos(date, (SCREEN_W - lv_obj_get_width(date)) / 2, DATE_Y);
}

static void updateClock() {
  time_t now = time(nullptr);
  if (now < 1700000000) return;
  struct tm t;
  localtime_r(&now, &t);
  static const char* const DAYS[] = { "SUNDAY", "MONDAY", "TUESDAY", "WEDNESDAY", "THURSDAY", "FRIDAY", "SATURDAY" };
  static const char* const MON[] = { "JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC" };
  char b[48];
  bool relayout = false;
  snprintf(b, sizeof(b), "%02d", t.tm_hour);
  if (strcmp(lv_label_get_text(hh), b)) { lv_label_set_text(hh, b); relayout = true; }
  snprintf(b, sizeof(b), "%02d", t.tm_min);
  if (strcmp(lv_label_get_text(mm), b)) { lv_label_set_text(mm, b); relayout = true; }
  snprintf(b, sizeof(b), "%02d", t.tm_sec);
  ui_set_text(ss, b);
  snprintf(b, sizeof(b), "%s  \xE2\x80\xA2  %s %02d, %d", DAYS[t.tm_wday], MON[t.tm_mon], t.tm_mday, t.tm_year + 1900);
  if (strcmp(lv_label_get_text(date), b)) { lv_label_set_text(date, b); relayout = true; }
  if (relayout) layoutClock();
}

// pills for reachable printers, rebuilt only when something visible changes
static void updatePills(bool force) {
  char key[sizeof(pillKey)] = "";
  int n = 0;
  uint8_t list[MAX_PRINTERS];
  for (uint8_t p = 0; p < g_orderCount; p++) {
    uint8_t s = g_order[p];
    if (!ui_online(s)) continue;
    list[n++] = s;
    char k[24];
    snprintf(k, sizeof(k), "%u:%u:%d;", s, (unsigned)ui_job(s), g_snap[s].percent);
    strlcat(key, k, sizeof(key));
  }
  if (!force && !strcmp(key, pillKey)) return;
  strlcpy(pillKey, key, sizeof(pillKey));
  lv_obj_clean(pillRow);
  if (!n) return;
  const int pw = 172, gap = 10;
  int perRow = min(n, 4), rows = (n + 3) / 4;
  for (int i = 0; i < n; i++) {
    uint8_t s = list[i];
    JobState j = ui_job(s);
    lv_color_t col = j == ST_IDLE ? C_TEXT : ui_state_color(s);
    bool pct = jobActive(j);
    int row = i / 4, inRow = (row == rows - 1) ? n - row * 4 : perRow;
    int x0 = (SCREEN_W - (inRow * pw + (inRow - 1) * gap)) / 2;
    int y = 50 + (rows - 1 - row) * 0 + row * (PILL_H + 8) - (rows - 1) * (PILL_H + 8);
    lv_obj_t* p = ui_box(pillRow, x0 + (i % 4) * (pw + gap), y, pw, PILL_H);
    lv_obj_set_style_bg_color(p, lv_color_hex(0x0B1015), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_80, 0);
    lv_obj_set_style_radius(p, 10, 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_border_color(p, col, 0);
    lv_obj_set_style_border_opa(p, LV_OPA_40, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t* dot = ui_box(p, 12, pct ? 11 : 19, TW(9), 9);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, col, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_t* nm = ui_label(p, S14, C_TEXT, g_snapCfg[s].name);
    lv_obj_set_pos(nm, 28, pct ? 6 : 14);
    lv_obj_set_width(nm, pct ? 90 : pw - 40);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
    if (pct) {
      char b[12];
      snprintf(b, sizeof(b), "%d%%", g_snap[s].percent);
      lv_obj_t* pl = ui_label(p, B14, col, b);
      lv_obj_align(pl, LV_ALIGN_TOP_RIGHT, -12, 6);
      lv_obj_t* tr = ui_box(p, 12, 32, pw - 24, 2);
      lv_obj_set_style_bg_color(tr, lv_color_white(), 0);
      lv_obj_set_style_bg_opa(tr, LV_OPA_10, 0);
      int w = max(4, (pw - 24) * g_snap[s].percent / 100);
      lv_obj_t* br = ui_box(p, 12, 32, w, 2);
      lv_obj_set_style_bg_color(br, col, 0);
      lv_obj_set_style_bg_opa(br, LV_OPA_COVER, 0);
    }
  }
}

static void animate(lv_timer_t*) {
  if (!active) return;
  for (auto& p : parts) {
    p.y += p.vy;
    p.ph += p.fr;
    p.x += sinf(p.ph) * p.amp;
    p.pulse += 0.04f;
    if (p.y < -SPR_H) resetParticle(p, false);
    float a = p.alpha * (0.65f + 0.35f * sinf(p.pulse));
    // whole-pixel position + the pre-rendered quarter-pixel variant
    float fx = floorf(p.x), fy = floorf(p.y);
    int qx = (int)((p.x - fx) * SPR_SUB), qy = (int)((p.y - fy) * SPR_SUB);
    int sub = qy * SPR_SUB + qx;
    if (sub != p.sub) {
      p.sub = sub;
      lv_image_set_src(p.img, &sprDsc[p.color][sub]);
    }
    lv_obj_set_pos(p.img, (int)fx - TW(SPR_H) / 2, (int)fy - SPR_H / 2);
    lv_obj_set_style_image_opa(p.img, (lv_opa_t)(a * 255), 0);
  }
  // colon dots pulse (2 s period)
  float c = 0.71f + 0.29f * cosf(millis() * 0.00314f);
  for (auto d : dots) lv_obj_set_style_bg_opa(d, (lv_opa_t)(c * 255), 0);
}

bool saver_active() { return active; }
bool saver_is_preview() { return preview; }
void saver_preview() {
  saver_show();
  preview = true;
}

void saver_show() {
  if (active) return;
  active = true;
  pillKey[0] = 0;
  updateClock();
  updatePills(true);
  layoutClock();
  if (!bgReady && !lv_image_get_src(bgImg)) startBgRender();   // first time: built in the background
  lv_obj_remove_flag(root, LV_OBJ_FLAG_HIDDEN);
  lastBg = millis();
  if (!animTimer) animTimer = lv_timer_create(animate, 40, nullptr);
  else lv_timer_resume(animTimer);
}

void saver_hide() {
  if (!active) return;
  active = false;
  preview = false;
  lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
  if (animTimer) lv_timer_pause(animTimer);
  lv_display_trigger_activity(nullptr);
}

// called from ui_tick (every 200 ms)
void saver_update() {
  if (!active) return;
  updateClock();
  if (millis() - lastPills > 2000) { lastPills = millis(); updatePills(false); }
  if (bgReady) {   // a new background is ready
    bgReady = false;
    if (lv_image_get_src(bgImg) != &bgDsc) lv_image_set_src(bgImg, &bgDsc);
    lv_obj_invalidate(bgImg);
  }
}
