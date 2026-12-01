// Simplified printer drawings, one per model family, built from rectangles and lines in a
// 100 x 100 grid and scaled to the requested size. Neutral greys with Bambu green for the
// screen, so they sit well on the dark cards.
#include <Arduino.h>
#include "printer_art.h"
#include "model.h"
#include <string.h>

enum Family : uint8_t { FAM_BOX, FAM_OPEN, FAM_WIDE_DUAL, FAM_WIDE, FAM_A1, FAM_A1MINI, FAM_COUNT };

static Family familyOf(const char* code) {
  if (!code) return FAM_BOX;
  if (!strcmp(code, "C11")) return FAM_OPEN;                              // P1P
  if (!strcmp(code, "O1D")) return FAM_WIDE_DUAL;                         // H2D
  if (!strcmp(code, "O1S") || !strcmp(code, "N10")) return FAM_WIDE;      // H2S, H3C
  if (!strcmp(code, "N2S")) return FAM_A1;                                // A1
  if (!strcmp(code, "N1")) return FAM_A1MINI;                             // A1 mini
  return FAM_BOX;                                                         // X1C, X1, X1E, P1S, unknown
}

// colors
static const uint32_t BODY   = 0x46494D;
static const uint32_t EDGE   = 0xB4B9BE;
static const uint32_t GLASS  = 0x1B252D;
static const uint32_t GEDGE  = 0x6E757C;
static const uint32_t PART   = 0xC9CDD1;
static const uint32_t SCREEN = 0x00AE42;

// ---------------------------------------------------------------------
struct Painter {
  lv_layer_t* layer;
  float s;            // pixels per grid unit (vertical)
  float sx;           // pixels per grid unit (horizontal, corrected for the non-square pixels)
  float k = 1.0f;     // extra shrink around (50, 60) for the mini model

  int X(float v) const { return (int)((50 + (v - 50) * k) * sx + 0.5f); }
  int Y(float v) const { return (int)((60 + (v - 60) * k) * s + 0.5f); }

  void rect(float x1, float y1, float x2, float y2, uint32_t fill, float radius = 0, float border = 0,
            uint32_t bcol = 0, lv_opa_t opa = LV_OPA_COVER) {
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(fill);
    d.bg_opa = opa;
    d.radius = (int32_t)(radius * s * k);
    if (border > 0) {
      d.border_width = max(1, (int)(border * s * k + 0.5f));
      d.border_color = lv_color_hex(bcol);
      d.border_opa = LV_OPA_COVER;
    }
    lv_area_t a = { X(x1), Y(y1), X(x2) - 1, Y(y2) - 1 };
    lv_draw_rect(layer, &d, &a);
  }

  void line(float x1, float y1, float x2, float y2, uint32_t col, float w) {
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(col);
    d.width = max(1, (int)(w * s * k + 0.5f));
    d.round_start = 1;
    d.round_end = 1;
    d.p1.x = X(x1); d.p1.y = Y(y1);
    d.p2.x = X(x2); d.p2.y = Y(y2);
    lv_draw_line(layer, &d);
  }

  void tri(float x1, float y1, float x2, float y2, float x3, float y3, lv_color_t col) {
    lv_draw_triangle_dsc_t d;
    lv_draw_triangle_dsc_init(&d);
    d.bg_color = col;
    d.bg_opa = LV_OPA_COVER;
    d.p[0].x = X(x1); d.p[0].y = Y(y1);
    d.p[1].x = X(x2); d.p[1].y = Y(y2);
    d.p[2].x = X(x3); d.p[2].y = Y(y3);
    lv_draw_triangle(layer, &d);
  }

  // toolhead with nozzle, centered at x
  void head(float x, float y, float w = 12) {
    rect(x - w / 2, y - 6, x + w / 2, y + 6, PART, 2);
    rect(x - 1.6f, y + 6, x + 1.6f, y + 9.5f, PART);
  }
};

static void drawBox(Painter& p, bool glass) {
  p.rect(14, 6, 86, 95, BODY, 6, 1.6f, EDGE);                     // housing
  p.line(16, 14, 84, 14, EDGE, 1);                                // lid
  if (glass) p.rect(20, 20, 80, 75, GLASS, 3, 1, GEDGE);          // door
  else {                                                          // open frame (P1P)
    p.rect(20, 20, 80, 75, 0x2A2D30, 2);
    p.line(20, 20, 20, 75, EDGE, 1.2f);
    p.line(80, 20, 80, 75, EDGE, 1.2f);
  }
  p.line(24, 31, 76, 31, PART, 1.4f);                             // gantry
  p.head(50, 31);
  p.rect(28, 64, 72, 67, PART, 1);                                // bed
  p.line(50, 67, 50, 74, GEDGE, 1.2f);                            // z rod
  p.rect(20, 81, 32, 89, SCREEN, 1.5f);                           // screen
  p.line(40, 85, 80, 85, GEDGE, 1);                               // vent
  p.rect(18, 95, 26, 98, EDGE, 1);                                // feet
  p.rect(74, 95, 82, 98, EDGE, 1);
}

static void drawWide(Painter& p, bool dual) {
  p.rect(5, 16, 95, 93, BODY, 6, 1.6f, EDGE);
  p.line(7, 23, 93, 23, EDGE, 1);
  p.rect(11, 28, 89, 75, GLASS, 3, 1, GEDGE);
  p.line(15, 38, 85, 38, PART, 1.4f);
  if (dual) { p.head(43, 38, 10); p.head(57, 38, 10); }
  else p.head(50, 38);
  p.rect(22, 65, 78, 68, PART, 1);
  p.line(50, 68, 50, 74, GEDGE, 1.2f);
  p.rect(11, 80, 25, 88, SCREEN, 1.5f);
  p.line(34, 84, 89, 84, GEDGE, 1);
  p.rect(9, 93, 18, 96, EDGE, 1);
  p.rect(82, 93, 91, 96, EDGE, 1);
}

static void drawA1(Painter& p) {
  p.rect(10, 82, 90, 93, BODY, 3, 1.6f, EDGE);                    // base
  p.rect(13, 12, 22, 83, BODY, 2, 1.6f, EDGE);                    // column
  p.rect(13, 26, 80, 33, BODY, 2, 1.6f, EDGE);                    // arm
  p.head(66, 39, 11);                                             // toolhead below the arm
  p.rect(26, 72, 86, 76, PART, 1);                                // bed
  p.line(30, 79, 82, 79, GEDGE, 1.2f);                            // y rail
  p.rect(76, 85, 86, 90, SCREEN, 1);                              // screen
  p.line(17, 7, 17, 12, EDGE, 1.2f);                              // spool holder
  p.rect(10, 4, 24, 8, EDGE, 2);
}

// ---------------------------------------------------------------------
struct Cached {
  int size;
  lv_draw_buf_t* buf;
  lv_image_dsc_t dsc;
};
static Cached cache[FAM_COUNT][3];

const lv_image_dsc_t* printer_art(const char* modelCode, int size) {
  Family f = familyOf(modelCode);
  for (auto& c : cache[f])
    if (c.buf && c.size == size) return &c.dsc;
  Cached* slot = nullptr;
  for (auto& c : cache[f])
    if (!c.buf) { slot = &c; break; }
  if (!slot) slot = &cache[f][0];
  if (slot->buf) lv_draw_buf_destroy(slot->buf);

  lv_draw_buf_t* buf = lv_draw_buf_create(TW(size), size, LV_COLOR_FORMAT_ARGB8888, 0);
  if (!buf) return nullptr;
  lv_draw_buf_clear(buf, nullptr);
  lv_obj_t* canvas = lv_canvas_create(lv_layer_sys());
  lv_obj_add_flag(canvas, LV_OBJ_FLAG_HIDDEN);
  lv_canvas_set_draw_buf(canvas, buf);
  lv_canvas_fill_bg(canvas, lv_color_black(), LV_OPA_TRANSP);
  lv_layer_t layer;
  lv_canvas_init_layer(canvas, &layer);
  Painter p{ &layer, size / 100.0f, TW(size) / 100.0f };
  switch (f) {
    case FAM_OPEN:      drawBox(p, false); break;
    case FAM_WIDE_DUAL: drawWide(p, true); break;
    case FAM_WIDE:      drawWide(p, false); break;
    case FAM_A1:        drawA1(p); break;
    case FAM_A1MINI:    p.k = 0.8f; drawA1(p); break;
    default:            drawBox(p, true); break;
  }
  lv_canvas_finish_layer(canvas, &layer);
  lv_obj_delete(canvas);

  slot->size = size;
  slot->buf = buf;
  lv_draw_buf_to_image(buf, &slot->dsc);
  return &slot->dsc;
}

// ---------------------------------------------------------------------
//  Icons in a 24 x 24 grid
// ---------------------------------------------------------------------
static void drawNozzle(Painter& p, uint32_t c) {
  p.rect(5, 2.5f, 19, 11.5f, c, 1.5f, 2.0f, c, LV_OPA_TRANSP);   // heater block (outline)
  p.line(9, 7, 15, 7, c, 1.6f);                                   // block detail
  lv_color_t col = lv_color_hex(c);
  p.tri(7.5f, 12, 16.5f, 12, 14, 17.5f, col);                     // nozzle cone
  p.tri(7.5f, 12, 14, 17.5f, 10, 17.5f, col);
  p.rect(10.8f, 17.5f, 13.2f, 21, c, 0.6f);                      // tip
}

static void drawBed(Painter& p, uint32_t c) {
  p.line(3, 20, 21, 20, c, 2.2f);                                 // plate
  for (int k = 0; k < 3; k++) {                                   // three heat waves
    float x0 = 7 + k * 5;
    float py = 3.5f, px = x0;
    for (int i = 1; i <= 10; i++) {
      float y = 3.5f + i * 1.25f;
      float x = x0 + 1.4f * sinf(i * 0.6283f);
      p.line(px, py, x, y, c, 1.6f);
      px = x; py = y;
    }
  }
}

struct IconCache { ArtIcon kind; int size; uint32_t col; lv_draw_buf_t* buf; lv_image_dsc_t dsc; };
static IconCache icons[8];

const lv_image_dsc_t* icon_art(ArtIcon kind, int size, lv_color_t color) {
  uint32_t c = lv_color_to_u32(color) & 0xFFFFFF;
  for (auto& ic : icons)
    if (ic.buf && ic.kind == kind && ic.size == size && ic.col == c) return &ic.dsc;
  IconCache* slot = nullptr;
  for (auto& ic : icons)
    if (!ic.buf) { slot = &ic; break; }
  if (!slot) return nullptr;
  lv_draw_buf_t* buf = lv_draw_buf_create(TW(size), size, LV_COLOR_FORMAT_ARGB8888, 0);
  if (!buf) return nullptr;
  lv_draw_buf_clear(buf, nullptr);
  lv_obj_t* canvas = lv_canvas_create(lv_layer_sys());
  lv_obj_add_flag(canvas, LV_OBJ_FLAG_HIDDEN);
  lv_canvas_set_draw_buf(canvas, buf);
  lv_canvas_fill_bg(canvas, lv_color_black(), LV_OPA_TRANSP);
  lv_layer_t layer;
  lv_canvas_init_layer(canvas, &layer);
  Painter p{ &layer, size / 24.0f, TW(size) / 24.0f };
  p.k = 1.0f;
  if (kind == ART_NOZZLE) drawNozzle(p, c);
  else drawBed(p, c);
  lv_canvas_finish_layer(canvas, &layer);
  lv_obj_delete(canvas);
  slot->kind = kind;
  slot->size = size;
  slot->col = c;
  slot->buf = buf;
  lv_draw_buf_to_image(buf, &slot->dsc);
  return &slot->dsc;
}