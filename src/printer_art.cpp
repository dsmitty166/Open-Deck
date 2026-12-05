// Simplified printer drawings, one per printer type, built from rectangles and lines in a
// 100 x 100 grid and scaled to the requested size. Each keeps the silhouette that makes the
// real printer recognizable: closed box with glass door (X1 / P1S), open frame (P1P), wide
// box with one or two toolheads (H2), portal gantry (A1), single column (A1 mini).
#include <Arduino.h>
#include "printer_art.h"
#include "model.h"
#include <string.h>

uint8_t printer_pic_auto(const char* code, uint8_t brand) {
  if (!code) code = "";
  if (brand == BRAND_CREALITY) {   // board codes (F0xx) or names ("K1C", "CR-K1 Max")
    if (strcasestr(code, "max")) return PIC_CR_K1MAX;
    if (strcasestr(code, "K1")) return PIC_CR_K1;
    if (strcasestr(code, "K2") || !strcmp(code, "F021") || !strcmp(code, "F012") || !strcmp(code, "F008")) return PIC_CR_K2;
    if (strcasestr(code, "ender") || !strcmp(code, "F005") || !strcmp(code, "F002") || !strcmp(code, "F001")) return PIC_CR_ENDER3V3;
    if (!strcmp(code, "F018") || !strcasecmp(code, "Hi")) return PIC_CR_HI;
    if (!strcmp(code, "F022") || strcasestr(code, "sparkx")) return PIC_CR_SPARKX;
    return PIC_CR_K1;
  }
  if (brand == BRAND_SNAPMAKER) return !strcmp(code, "U1") ? PIC_SM_U1 : PIC_KLIPPER;
  if (brand == BRAND_ELEGOO) {   // codes from elegoo_model_code(): ECC, ES4U, EM5U, EN4 ...
    if (!strncmp(code, "ES", 2) || !strncmp(code, "EJ", 2)) return PIC_EL_SATURN;
    if (!strncmp(code, "EM", 2)) return PIC_EL_MARS;
    if (!strncmp(code, "EN", 2) || !strcmp(code, "EOS")) return PIC_EL_NEPTUNE;
    return PIC_EL_CC;
  }
  if (brand == BRAND_ANYCUBIC) {   // "AK<model id>" (Kobra), "AP..." (Photon)
    if (!strncmp(code, "AP", 2)) return PIC_AC_PHOTON;
    if (!strcmp(code, "AK20025") || !strcmp(code, "AK20029")) return PIC_AC_S1;   // Kobra S1 / S1 Max
    return PIC_AC_KOBRA;
  }
  if (brand == BRAND_PRUSA) {
    if (strcasestr(code, "mini")) return PIC_PR_MINI;
    if (strcasestr(code, "xl")) return PIC_PR_XL;
    if (strcasestr(code, "core")) return PIC_PR_COREONE;
    return PIC_PR_MK4;   // MK4 / MK4S / MK3.9 / MK3.5 / MK3S
  }
  if (!strcmp(code, "C12") || !strcmp(code, "N7")) return PIC_P1S;   // P1S, P2S (closed box)
  if (!strcmp(code, "C11")) return PIC_P1P;
  if (!strcmp(code, "N2S")) return PIC_A1;
  if (!strcmp(code, "N1")) return PIC_A1MINI;
  if (!strcmp(code, "O1D")) return PIC_H2D;
  if (!strcmp(code, "O1S") || !strcmp(code, "N10")) return PIC_H2S;   // H2S, H3C
  return PIC_X1;                                                       // X1C, X1, X1E, unknown
}

const char* printer_pic_name(uint8_t pic) {
  static const char* const N[PIC_COUNT] = {
    "Auto", "X1", "P1S / P2S", "P1P", "A1", "A1 mini", "H2D", "H2S / H3C",
    "K1 / K1C", "K1 Max", "K2", "Ender-3 V3", "Hi", "SparkX i7",
    "MK4 / MK3", "MINI", "XL", "Core One",
    "Open Deck", "Smiley",
    "U1", "Klipper",
    "Centauri", "Neptune 4", "Saturn", "Mars",
    "Kobra 3", "Kobra S1", "Photon" };
  return pic < PIC_COUNT ? N[pic] : "";
}

int printer_pic_brand(uint8_t pic) {
  if (pic >= PIC_X1 && pic <= PIC_H2S) return BRAND_BAMBU;
  if (pic >= PIC_CR_K1 && pic <= PIC_CR_SPARKX) return BRAND_CREALITY;
  if (pic >= PIC_PR_MK4 && pic <= PIC_PR_COREONE) return BRAND_PRUSA;
  if (pic == PIC_SM_U1 || pic == PIC_KLIPPER) return BRAND_SNAPMAKER;
  if (pic >= PIC_EL_CC && pic <= PIC_EL_MARS) return BRAND_ELEGOO;
  if (pic >= PIC_AC_KOBRA && pic <= PIC_AC_PHOTON) return BRAND_ANYCUBIC;
  return -1;
}

// colors
static const uint32_t EDGE   = 0xB4B9BE;   // outline
static const uint32_t GLASS  = 0x182128;
static const uint32_t GEDGE  = 0x5E666D;
static const uint32_t PART   = 0xC9CDD1;   // toolhead, bed
static const uint32_t SCREEN = 0x00AE42;   // Bambu Lab green
static const uint32_t CR_SCR = 0x2EA3F2;   // Creality: blue screens
static const uint32_t PRUSA  = 0xFA6831;   // Prusa orange
static const uint32_t DARK   = 0x2C2E31;
static const uint32_t FRAME  = 0x3A3D41;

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
  void head(float x, float y, float w = 12, uint32_t col = PART) {
    rect(x - w / 2, y - 6, x + w / 2, y + 6, col, 2);
    rect(x - 1.6f, y + 6, x + 1.6f, y + 9.5f, PART);
  }

  // outline only (transparent inside)
  void frame(float x1, float y1, float x2, float y2, uint32_t col, float w, float radius = 0) {
    rect(x1, y1, x2, y2, col, radius, w, col, LV_OPA_TRANSP);
  }

  // part of an ellipse as a line (degrees, 0 = right, 90 = down)
  void arc(float cx, float cy, float rx, float ry, float a0, float a1, uint32_t col, float w) {
    const int N = 16;
    float px = cx + rx * cosf(a0 * 0.0174533f), py = cy + ry * sinf(a0 * 0.0174533f);
    for (int i = 1; i <= N; i++) {
      float a = (a0 + (a1 - a0) * i / N) * 0.0174533f;
      float x = cx + rx * cosf(a), y = cy + ry * sinf(a);
      line(px, py, x, y, col, w);
      px = x; py = y;
    }
  }
};

// Closed printer: housing, top frame with the screen on the left, big glass door with a
// handle, toolhead(s) and bed visible through the glass.
static void drawEnclosed(Painter& p, float x1, float y1, float x2, float y2, uint32_t body, float screenW,
                         bool buttons, int heads) {
  p.rect(x1, y1, x2, y2, body, 5, 1.6f, EDGE);                            // housing
  p.rect(x1 + 5, y1 + 3.5f, x1 + 5 + screenW, y1 + 9, SCREEN, 1);         // screen in the top frame
  if (buttons) {                                                          // P1S: two buttons next to it
    p.rect(x1 + 7 + screenW, y1 + 5, x1 + 9.5f + screenW, y1 + 7.5f, EDGE, 1.2f);
    p.rect(x1 + 11 + screenW, y1 + 5, x1 + 13.5f + screenW, y1 + 7.5f, EDGE, 1.2f);
  }
  p.rect(x1 + 5, y1 + 13, x2 - 5, y2 - 8, GLASS, 3, 1.2f, GEDGE);         // glass door
  float mid = (y1 + 13 + y2 - 8) / 2;
  p.rect(x2 - 10, mid - 9, x2 - 8, mid + 9, EDGE, 1);                     // door handle
  float cx = (x1 + x2) / 2, hy = y1 + 26;
  p.line(x1 + 10, hy, x2 - 12, hy, GEDGE, 1.2f);                          // gantry
  if (heads == 2) { p.head(cx - 6, hy, 10); p.head(cx + 6, hy, 10); }
  else p.head(cx, hy, 11);
  p.rect(x1 + 15, y2 - 24, x2 - 17, y2 - 21, PART, 1);                    // bed
  p.rect(x1 + 4, y2, x1 + 12, y2 + 3, EDGE, 1);                           // feet
  p.rect(x2 - 12, y2, x2 - 4, y2 + 3, EDGE, 1);
}

// P1P: open frame, no panels
static void drawOpen(Painter& p) {
  const uint32_t B = 0x34373B;
  p.rect(14, 8, 21, 92, B, 2, 1.6f, EDGE);                                // left post
  p.rect(79, 8, 86, 92, B, 2, 1.6f, EDGE);                                // right post
  p.rect(14, 8, 86, 19, B, 3, 1.6f, EDGE);                                // top frame
  p.rect(14, 84, 86, 92, B, 2, 1.6f, EDGE);                               // base frame
  p.rect(19, 11.5f, 31, 16, SCREEN, 1);                                   // screen
  p.line(21, 34, 79, 34, PART, 1.6f);                                     // gantry
  p.head(50, 34, 11);
  p.rect(28, 64, 72, 67, PART, 1);                                        // bed
  p.line(50, 67, 50, 84, GEDGE, 1.2f);                                    // z rod
}

// A1: bed slinger with a portal gantry, screen on the right of the base
static void drawA1(Painter& p) {
  const uint32_t B = 0x3A3D41;
  p.rect(8, 84, 92, 94, B, 3, 1.6f, EDGE);                                // base
  p.rect(12, 14, 19, 85, B, 2, 1.6f, EDGE);                               // left upright
  p.rect(81, 14, 88, 85, B, 2, 1.6f, EDGE);                               // right upright
  p.rect(12, 12, 88, 19, B, 2, 1.6f, EDGE);                               // top bar
  p.line(19, 42, 81, 42, PART, 1.6f);                                     // x gantry
  p.head(54, 42, 11);
  p.rect(20, 76, 80, 80, PART, 1);                                        // bed
  p.rect(76, 87, 87, 91, SCREEN, 1);                                      // screen
  p.line(70, 12, 70, 6, EDGE, 1.4f);                                      // spool holder
  p.rect(63, 3, 77, 7, EDGE, 2);
}

// A1 mini: one column on the left, arm across, small base
static void drawA1Mini(Painter& p) {
  const uint32_t B = 0x3A3D41;
  p.rect(10, 84, 80, 94, B, 3, 1.6f, EDGE);                               // base
  p.rect(12, 12, 21, 85, B, 2, 1.6f, EDGE);                               // column
  p.rect(12, 26, 66, 33, B, 2, 1.6f, EDGE);                               // arm
  p.head(54, 39, 11);                                                     // toolhead below the arm
  p.rect(26, 76, 74, 80, PART, 1);                                        // bed
  p.rect(66, 87, 76, 91, SCREEN, 1);                                      // screen
  p.line(16.5f, 12, 16.5f, 6, EDGE, 1.4f);                                // spool holder
  p.rect(10, 3, 23, 7, EDGE, 2);
}

// ---------------------------------------------------------------------
//  Creality
// ---------------------------------------------------------------------
// K1 / K1C / K1 SE / K1 Max: dark cube, glass door and glass top, screen bottom left
static void drawCrK1(Painter& p, bool max) {
  float x1 = max ? 6 : 14, x2 = max ? 94 : 86, y1 = max ? 5 : 10;
  p.rect(x1, y1, x2, 92, DARK, 5, 1.6f, EDGE);                            // housing
  p.rect(x1 + 4, y1 + 3, x2 - 4, y1 + 8, GLASS, 1.5f, 1, GEDGE);          // glass lid
  p.rect(x1 + 5, y1 + 12, x2 - 5, 79, GLASS, 3, 1.2f, GEDGE);             // glass door
  float cx = (x1 + x2) / 2;
  p.line(x1 + 10, y1 + 22, x2 - 10, y1 + 22, GEDGE, 1.2f);                // gantry
  p.head(cx, y1 + 22, 11);
  p.rect(x1 + 16, 64, x2 - 16, 67, PART, 1);                              // bed
  p.rect(x1 + 5, 82.5f, x1 + 19, 89, CR_SCR, 1.2f);                       // screen
  p.line(x1 + 26, 86, x2 - 6, 86, GEDGE, 1);
  p.rect(x1 + 4, 92, x1 + 12, 95, EDGE, 1);                               // feet
  p.rect(x2 - 12, 92, x2 - 4, 95, EDGE, 1);
}

// K2 / K2 Pro / K2 Plus: big closed printer with the CFS filament box on top
static void drawCrK2(Painter& p) {
  p.rect(8, 4, 92, 22, FRAME, 4, 1.6f, EDGE);                             // CFS box
  for (int k = 0; k < 4; k++) {                                           // four spools
    float cx = 22 + k * 18.7f;
    p.rect(cx - 6, 8, cx + 6, 18, 0x23262A, 6, 1.2f, GEDGE);
    p.rect(cx - 2, 11.5f, cx + 2, 14.5f, EDGE, 2);
  }
  p.rect(8, 25, 92, 93, DARK, 5, 1.6f, EDGE);                             // housing
  p.rect(14, 30, 86, 80, GLASS, 3, 1.2f, GEDGE);                          // glass door
  p.line(19, 40, 81, 40, GEDGE, 1.2f);
  p.head(50, 40, 11);
  p.rect(24, 67, 76, 70, PART, 1);
  p.rect(14, 84, 28, 90, CR_SCR, 1.2f);                                   // screen
  p.rect(12, 93, 20, 96, EDGE, 1);
  p.rect(80, 93, 88, 96, EDGE, 1);
}

// Ender-3 V3 KE / Plus: classic open bed slinger, two uprights, screen on the right
static void drawCrEnder(Painter& p) {
  p.rect(6, 84, 94, 94, FRAME, 3, 1.6f, EDGE);                            // base
  p.rect(14, 12, 20, 85, FRAME, 1.5f, 1.4f, EDGE);                        // uprights
  p.rect(80, 12, 86, 85, FRAME, 1.5f, 1.4f, EDGE);
  p.rect(14, 10, 86, 16, FRAME, 1.5f, 1.4f, EDGE);                        // top bar
  p.line(20, 44, 80, 44, PART, 1.8f);                                     // x gantry
  p.head(46, 44, 12);
  p.rect(18, 75, 82, 79, PART, 1);                                        // bed
  p.rect(84, 72, 97, 82, CR_SCR, 1.5f, 1.2f, EDGE);                       // screen on an arm, right
  p.line(50, 10, 50, 5, EDGE, 1.4f);                                      // spool holder
  p.rect(42, 2, 58, 5, EDGE, 2);
}

// Hi: bed slinger with a rounded one-piece gantry and the screen on the left
static void drawCrHi(Painter& p) {
  p.rect(6, 84, 94, 94, FRAME, 3, 1.6f, EDGE);                            // base
  p.frame(13, 10, 87, 90, FRAME, 6, 12);                                  // rounded gantry (thick outline)
  p.frame(13, 10, 87, 90, EDGE, 1.2f, 12);
  p.line(19, 42, 81, 42, PART, 1.8f);
  p.head(52, 42, 12);
  p.rect(20, 75, 80, 79, PART, 1);
  p.rect(8, 86, 24, 92, CR_SCR, 1.2f);                                    // screen left
  p.rect(88, 30, 98, 58, 0x23262A, 4, 1.2f, GEDGE);                       // spool on the side
}

// SparkX i7: compact bed slinger, single column with the screen on top (simplified)
static void drawCrSparkx(Painter& p) {
  p.rect(8, 84, 92, 94, FRAME, 3, 1.6f, EDGE);                            // base
  p.rect(10, 10, 22, 85, FRAME, 3, 1.6f, EDGE);                           // column
  p.rect(10, 24, 76, 32, FRAME, 3, 1.6f, EDGE);                           // arm
  p.head(60, 38, 12);
  p.rect(26, 75, 84, 79, PART, 1);                                        // bed
  p.rect(9, 4, 23, 12, CR_SCR, 1.5f, 1.2f, EDGE);                         // screen on top of the column
  p.rect(78, 86, 90, 92, CR_SCR, 1);                                      // light bar
}

// ---------------------------------------------------------------------
//  Prusa (black frame, orange parts)
// ---------------------------------------------------------------------
static void prusaLcd(Painter& p, float x1, float y1, float x2, float y2) {
  p.rect(x1, y1, x2, y2, 0x1E2124, 1.5f, 1, GEDGE);                       // LCD
  p.rect(x1 + 2, y1 + 1.6f, x2 - 9, y2 - 1.6f, 0xE8EEF2, 1);              // white display
  p.rect(x2 - 7, y1 + 0.8f, x2 - 1, y2 - 0.8f, PRUSA, 3);                 // orange knob
}

// MK4 / MK4S / MK3.9 / MK3S: the classic i3 frame with the window in the middle
static void drawPrMk4(Painter& p) {
  p.rect(6, 78, 94, 88, FRAME, 2, 1.4f, EDGE);                            // y frame / base
  p.frame(18, 6, 82, 74, 0x2A2C2E, 8, 2);                                 // black frame plate
  p.frame(18, 6, 82, 74, EDGE, 1.2f, 2);
  p.frame(26, 14, 74, 66, EDGE, 1.0f, 1);
  p.line(10, 34, 90, 34, PART, 1.8f);                                     // x axis
  p.head(50, 34, 14, PRUSA);                                              // orange extruder
  p.rect(12, 69, 88, 73, PART, 1);                                        // bed
  p.rect(10, 74, 16, 78, PRUSA, 1);                                       // orange corners
  p.rect(84, 74, 90, 78, PRUSA, 1);
  prusaLcd(p, 34, 89, 66, 96);
}

// MINI / MINI+: one column, arm across
static void drawPrMini(Painter& p) {
  p.rect(8, 84, 84, 94, FRAME, 3, 1.6f, EDGE);                            // base
  p.rect(10, 8, 20, 85, 0x2A2C2E, 2, 1.6f, EDGE);                         // column
  p.rect(10, 24, 68, 31, 0x2A2C2E, 2, 1.6f, EDGE);                        // arm
  p.head(54, 37, 13, PRUSA);
  p.rect(24, 75, 80, 79, PART, 1);                                        // bed
  p.rect(9, 6, 21, 11, PRUSA, 1.5f);                                      // orange top part
  prusaLcd(p, 30, 86.5f, 58, 92.5f);
}

// XL: big cube frame, tool changer with docked heads at the back
static void drawPrXl(Painter& p) {
  p.frame(6, 6, 94, 92, 0x2A2C2E, 5, 3);                                  // frame
  p.frame(6, 6, 94, 92, EDGE, 1.2f, 3);
  for (int k = 0; k < 5; k++) p.rect(16 + k * 15, 13, 24 + k * 15, 21, PRUSA, 1.5f);   // 5 docked tools
  p.line(10, 36, 90, 36, PART, 1.8f);
  p.head(50, 36, 14, PRUSA);
  p.rect(14, 68, 86, 72, PART, 1);                                        // big bed
  prusaLcd(p, 62, 80, 88, 87);
}

// Core One: closed cube, big glass door, orange handle
static void drawPrCoreOne(Painter& p) {
  p.rect(10, 6, 90, 92, 0x2A2C2E, 5, 1.6f, EDGE);                         // housing
  p.rect(15, 12, 85, 78, GLASS, 3, 1.2f, GEDGE);                          // glass door
  p.rect(79, 34, 82, 56, PRUSA, 1.5f);                                    // handle
  p.line(20, 26, 76, 26, GEDGE, 1.2f);
  p.head(48, 26, 13, PRUSA);
  p.rect(24, 62, 72, 65, PART, 1);
  prusaLcd(p, 16, 82, 44, 89);
  p.rect(14, 92, 22, 95, EDGE, 1);
  p.rect(78, 92, 86, 95, EDGE, 1);
}

// ---------------------------------------------------------------------
//  Klipper (Moonraker): Snapmaker U1 and a generic CoreXY printer
// ---------------------------------------------------------------------
// U1: light gray cube-shaped CoreXY toolchanger, four toolheads parked along the front of
// the top, big front opening, screen in the base on the right
static void drawSmU1(Painter& p) {
  const uint32_t BODY = 0xD9DCDF, INNER = 0x23272B, SM_BLUE = 0x2D7FF9;
  p.rect(8, 6, 92, 92, BODY, 5, 1.6f, 0x9EA4AA);                          // housing
  p.rect(14, 12, 86, 78, INNER, 3, 1.2f, GEDGE);                          // open front
  for (int k = 0; k < 4; k++) {                                           // four parked toolheads
    float cx = 25 + k * 16.7f;
    p.rect(cx - 6, 15, cx + 6, 25, 0x4A5056, 2, 1, EDGE);
    p.rect(cx - 1.4f, 25, cx + 1.4f, 28, PART);
  }
  p.line(18, 40, 82, 40, GEDGE, 1.2f);                                    // gantry
  p.head(46, 40, 11);                                                     // the active tool
  p.rect(22, 64, 78, 67, PART, 1);                                        // bed
  p.rect(66, 82, 84, 88.5f, SM_BLUE, 1.2f);                               // screen
  p.rect(16, 84, 40, 86, 0x9EA4AA, 1);                                    // front edge detail
  p.rect(12, 92, 20, 95, EDGE, 1);                                        // feet
  p.rect(80, 92, 88, 95, EDGE, 1);
}

// Generic Klipper printer (Voron-style): open CoreXY cube of aluminium extrusions, toolhead
// on the gantry, bed low in the frame, small screen on the front skirt
static void drawKlipper(Painter& p) {
  const uint32_t EXT = 0x2E3135, KL = 0xD9473B;   // extrusions, Klipper red
  p.rect(10, 80, 90, 93, EXT, 2, 1.4f, EDGE);                             // skirt
  p.rect(43, 83.5f, 57, 89.5f, 0x5BA8F5, 1.2f, 1, GEDGE);                 // screen
  p.rect(10, 6, 16, 82, EXT, 1.5f, 1.4f, EDGE);                           // left posts
  p.rect(84, 6, 90, 82, EXT, 1.5f, 1.4f, EDGE);                           // right posts
  p.rect(10, 6, 90, 12, EXT, 1.5f, 1.4f, EDGE);                           // top frame
  p.frame(16, 12, 84, 80, GEDGE, 1.0f, 1);                                // panels
  p.line(16, 30, 84, 30, PART, 1.8f);                                     // gantry
  p.rect(43, 22, 57, 36, KL, 2.5f, 1, EDGE);                              // toolhead
  p.rect(48.4f, 36, 51.6f, 39.5f, PART);
  p.rect(22, 62, 78, 65.5f, PART, 1);                                     // bed
  p.line(30, 65.5f, 30, 80, GEDGE, 1.2f);                                 // z rails
  p.line(70, 65.5f, 70, 80, GEDGE, 1.2f);
  p.rect(13, 93, 21, 96, EDGE, 1);                                        // feet
  p.rect(79, 93, 87, 96, EDGE, 1);
}

// ---------------------------------------------------------------------
//  Elegoo
// ---------------------------------------------------------------------
static const uint32_t EL_SCR = 0x3D8BFD;   // screens
static const uint32_t AMBER  = 0xF2A93B;   // UV cover of the resin printers

// Centauri Carbon: black closed CoreXY box, glass door with a slim handle, glass lid,
// screen in the front skirt on the right
static void drawElCc(Painter& p) {
  p.rect(10, 8, 90, 92, 0x1E2023, 5, 1.6f, EDGE);                         // housing
  p.rect(15, 11.5f, 85, 16, GLASS, 1.5f, 1, GEDGE);                       // glass lid
  p.rect(15, 19, 85, 78, GLASS, 3, 1.2f, GEDGE);                          // glass door
  p.rect(18, 45, 20, 60, EDGE, 1);                                        // handle (left)
  p.line(22, 30, 78, 30, GEDGE, 1.2f);                                    // gantry
  p.head(52, 30, 12);
  p.rect(26, 64, 74, 67, PART, 1);                                        // bed
  p.rect(64, 82, 84, 88.5f, EL_SCR, 1.2f);                                // screen
  p.rect(16, 84, 50, 86, GEDGE, 1);                                       // front edge detail
  p.rect(13, 92, 21, 95, EDGE, 1);                                        // feet
  p.rect(79, 92, 87, 95, EDGE, 1);
}

// Neptune 4 (Pro / Plus / Max): bed slinger, two uprights, big toolhead, screen on the
// right front of the base
static void drawElNeptune(Painter& p) {
  p.rect(6, 80, 94, 92, FRAME, 3, 1.6f, EDGE);                            // base
  p.rect(13, 10, 19, 81, FRAME, 1.5f, 1.4f, EDGE);                        // uprights
  p.rect(81, 10, 87, 81, FRAME, 1.5f, 1.4f, EDGE);
  p.rect(13, 8, 87, 14, FRAME, 1.5f, 1.4f, EDGE);                         // top bar
  p.line(19, 40, 81, 40, PART, 1.8f);                                     // x gantry
  p.rect(37, 31, 55, 47, 0x2A2D31, 3, 1.2f, EDGE);                        // big toolhead with fan
  p.rect(43, 36, 49, 42, GEDGE, 3);
  p.rect(44.4f, 47, 47.6f, 50.5f, PART);
  p.rect(16, 72, 84, 76, PART, 1);                                        // bed
  p.rect(70, 83, 90, 90, EL_SCR, 1.2f);                                   // screen
  p.line(50, 8, 50, 4, EDGE, 1.4f);                                       // spool holder
  p.rect(42, 1, 58, 4, EDGE, 2);
}

// resin printer: base with the screen, tinted UV cover with the z column and build plate
// inside, vat at the bottom. Saturn (big) and Mars (smaller)
static void drawElResin(Painter& p, bool big, uint32_t scr = EL_SCR) {
  float x1 = big ? 14 : 22, x2 = big ? 86 : 78, top = big ? 8 : 20;
  p.rect(x1 - 4, 72, x2 + 4, 92, 0x26292D, 3, 1.6f, EDGE);                // base
  p.rect((x1 + x2) / 2 - 10, 80, (x1 + x2) / 2 + 10, 87, scr, 1.2f);      // screen
  p.rect(x1, top, x2, 72, AMBER, 4, 1.4f, 0xC98418, LV_OPA_50);           // UV cover (see-through)
  float cx = (x1 + x2) / 2;
  p.rect(cx + 8, top + 6, cx + 13, 70, 0x3A3D41, 1, 1, GEDGE);            // z column at the back
  p.rect(cx - 16, top + 24, cx + 10, top + 28, PART, 1);                  // arm + build plate
  p.rect(cx - 14, top + 28, cx + 4, top + 31, EDGE, 0.8f);
  p.rect(x1 + 6, 63, x2 - 6, 71, 0x1C1F22, 1.5f, 1.2f, GEDGE);            // vat
  p.rect(x1 + 9, 66, x2 - 9, 69, AMBER, 1, 0, 0, LV_OPA_70);              // resin
}

// ---------------------------------------------------------------------
//  Anycubic
// ---------------------------------------------------------------------
static const uint32_t AC_SCR = 0x2F6BFF;   // screens

// Kobra 3 (Max / V2), Kobra 2 Pro / Plus / Max: bed slinger with a slim gantry, screen on
// an arm at the right front, filament box (ACE) next to it
static void drawAcKobra(Painter& p) {
  p.rect(6, 82, 86, 93, FRAME, 3, 1.6f, EDGE);                            // base
  p.rect(12, 12, 18, 83, FRAME, 1.5f, 1.4f, EDGE);                        // uprights
  p.rect(70, 12, 76, 83, FRAME, 1.5f, 1.4f, EDGE);
  p.rect(12, 9, 76, 15, FRAME, 1.5f, 1.4f, EDGE);                         // top bar
  p.line(18, 42, 70, 42, PART, 1.8f);                                     // x gantry
  p.rect(36, 34, 50, 49, 0xE6E8EA, 3, 1.2f, EDGE);                        // white toolhead
  p.rect(41.4f, 49, 44.6f, 52.5f, PART);
  p.rect(14, 74, 74, 78, PART, 1);                                        // bed
  p.rect(66, 85, 82, 91, AC_SCR, 1.2f);                                   // screen
  p.rect(80, 52, 97, 82, 0x2A2D31, 3, 1.2f, GEDGE);                       // ACE filament box
  p.rect(83, 56, 94, 64, GLASS, 2, 1, GEDGE);
}

// Kobra S1 (Max): closed CoreXY box with a glass door, screen in the front skirt
static void drawAcS1(Painter& p) {
  p.rect(10, 8, 90, 92, 0x1E2023, 5, 1.6f, EDGE);                         // housing
  p.rect(15, 13, 85, 78, GLASS, 3, 1.2f, GEDGE);                          // glass door
  p.rect(80, 38, 82, 54, EDGE, 1);                                        // handle (right)
  p.line(20, 28, 80, 28, GEDGE, 1.2f);                                    // gantry
  p.rect(41, 21, 55, 35, 0xE6E8EA, 3, 1, EDGE);                           // white toolhead
  p.rect(46.4f, 35, 49.6f, 38.5f, PART);
  p.rect(24, 63, 76, 66, PART, 1);                                        // bed
  p.rect(16, 82, 36, 88.5f, AC_SCR, 1.2f);                                // screen
  p.rect(13, 92, 21, 95, EDGE, 1);                                        // feet
  p.rect(79, 92, 87, 95, EDGE, 1);
}

// ---------------------------------------------------------------------
//  Fun
// ---------------------------------------------------------------------
// the Open Deck logo (as on the web installer): screen with two cards on a stand
static void drawLogo(Painter& p) {
  const uint32_t CY = 0x22D3EE;
  p.rect(8, 8, 92, 92, 0x15202A, 20, 1.4f, 0x2E4352);                     // tile
  p.frame(22, 24, 78, 62, CY, 3.2f, 5);                                   // display
  p.frame(29, 31, 45, 55, CY, 2.4f, 2.5f);                                // two printer cards
  p.frame(55, 31, 71, 55, CY, 2.4f, 2.5f);
  p.line(50, 62, 50, 74, CY, 3.2f);                                       // stand
  p.line(38, 76, 62, 76, CY, 3.2f);
}

// a happy face
static void drawSmile(Painter& p) {
  p.rect(10, 10, 90, 90, 0xFFC93C, 40, 1.6f, 0xE0A81E);                   // face
  p.rect(32, 32, 41, 50, 0x3B2A14, 5);                                    // eyes
  p.rect(59, 32, 68, 50, 0x3B2A14, 5);
  p.arc(50, 52, 22, 20, 20, 160, 0x3B2A14, 4.5f);                         // smile
  p.rect(22, 56, 30, 62, 0xFF8A65, 3, 0, 0, LV_OPA_60);                   // cheeks
  p.rect(70, 56, 78, 62, 0xFF8A65, 3, 0, 0, LV_OPA_60);
}

// ---------------------------------------------------------------------
struct Cached {
  int size;
  lv_draw_buf_t* buf;
  lv_image_dsc_t dsc;
};
static Cached cache[PIC_COUNT][3];

const lv_image_dsc_t* printer_pic(uint8_t pic, const char* modelCode, int size, uint8_t brand) {
  uint8_t f = (pic > PIC_AUTO && pic < PIC_COUNT) ? pic : printer_pic_auto(modelCode, brand);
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
    case PIC_P1S:    drawEnclosed(p, 12, 8, 88, 91, 0x4E5257, 9, true, 1); break;
    case PIC_P1P:    drawOpen(p); break;
    case PIC_A1:     drawA1(p); break;
    case PIC_A1MINI: drawA1Mini(p); break;
    case PIC_H2D:    drawEnclosed(p, 4, 16, 96, 91, 0x2E3134, 15, false, 2); break;
    case PIC_H2S:    drawEnclosed(p, 4, 16, 96, 91, 0x2E3134, 15, false, 1); break;
    case PIC_CR_K1:       drawCrK1(p, false); break;
    case PIC_CR_K1MAX:    drawCrK1(p, true); break;
    case PIC_CR_K2:       drawCrK2(p); break;
    case PIC_CR_ENDER3V3: drawCrEnder(p); break;
    case PIC_CR_HI:       drawCrHi(p); break;
    case PIC_CR_SPARKX:   drawCrSparkx(p); break;
    case PIC_PR_MK4:      drawPrMk4(p); break;
    case PIC_PR_MINI:     drawPrMini(p); break;
    case PIC_PR_XL:       drawPrXl(p); break;
    case PIC_PR_COREONE:  drawPrCoreOne(p); break;
    case PIC_LOGO:        drawLogo(p); break;
    case PIC_SMILE:       drawSmile(p); break;
    case PIC_SM_U1:       drawSmU1(p); break;
    case PIC_KLIPPER:     drawKlipper(p); break;
    case PIC_EL_CC:       drawElCc(p); break;
    case PIC_EL_NEPTUNE:  drawElNeptune(p); break;
    case PIC_EL_SATURN:   drawElResin(p, true); break;
    case PIC_EL_MARS:     drawElResin(p, false); break;
    case PIC_AC_KOBRA:    drawAcKobra(p); break;
    case PIC_AC_S1:       drawAcS1(p); break;
    case PIC_AC_PHOTON:   drawElResin(p, false, AC_SCR); break;
    default:         drawEnclosed(p, 12, 8, 88, 91, 0x2A2C2F, 14, false, 1); break;   // X1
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

// UV LED (resin printers): an LED with rays going down
static void drawUv(Painter& p, uint32_t c) {
  p.rect(8, 3, 16, 11, c, 4, 1.8f, c, LV_OPA_TRANSP);             // LED dome (outline)
  p.line(6.5f, 12, 17.5f, 12, c, 2.0f);                           // base
  p.line(12, 15, 12, 21, c, 1.6f);                                // rays
  p.line(8, 14.5f, 5, 20, c, 1.6f);
  p.line(16, 14.5f, 19, 20, c, 1.6f);
}

struct IconCache { ArtIcon kind; int size; uint32_t col; lv_draw_buf_t* buf; lv_image_dsc_t dsc; };
static IconCache icons[12];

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
  else if (kind == ART_UV) drawUv(p, c);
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