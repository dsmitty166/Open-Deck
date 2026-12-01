// Looks (Settings > Display > Look). The status colors stay recognizable in every look:
// green = printing, yellow = paused, red = failed, blue = finished, orange = wrong code.
#include "ui.h"

#define H(x) lv_color_hex(x)

static const Theme THEMES[THEME_COUNT] = {
  // Bambu Lab: flat dark greys, Bambu green
  { "Bambu Lab",
    H(0x1B1B1B), H(0x262626), H(0x2C2C2C), H(0x3A3A3A), H(0x4A4A4A), H(0x232323), H(0xDCDCDC),
    H(0xFFFFFF), H(0xA3A3A3), H(0x6A6A6A), H(0x3C3C3C),
    H(0x00AE42), H(0x00AE42), H(0xF4B400), H(0x3A8DFF), H(0xE8473B), H(0xF26A1B), H(0xA3A3A3), H(0x6A6A6A),
    16, false },
  // White: light grey background, white cards, dark text
  { "White",
    H(0xEEF0F3), H(0xFFFFFF), H(0xFFFFFF), H(0xE4E7EB), H(0xD3D7DC), H(0xF4F5F7), H(0xD5D9DE),
    H(0x1C1F23), H(0x5E6670), H(0x9AA1AA), H(0xD9DDE2),
    H(0x00A13D), H(0x00A13D), H(0xDB9C00), H(0x2F7FE8), H(0xD93B30), H(0xE5631A), H(0x5E6670), H(0xA6ADB5),
    16, true },
  // Prusa: dark with Prusa orange
  { "Prusa",
    H(0x161616), H(0x1F1F1F), H(0x262626), H(0x343434), H(0x464646), H(0x1D1D1D), H(0xD6D6D6),
    H(0xFFFFFF), H(0xA8A8A8), H(0x686868), H(0x383838),
    H(0xFA6831), H(0x2BB673), H(0xF4B400), H(0x3A8DFF), H(0xE8473B), H(0xFA6831), H(0xA8A8A8), H(0x686868),
    12, false },
  // Colorful: deep purple, candy colors, rounder cards
  { "Colorful",
    H(0x1B1236), H(0x241850), H(0x2C1F5E), H(0x3C2C7C), H(0x4E3C96), H(0x23184A), H(0xD9D2FF),
    H(0xFFFFFF), H(0xC4BBF0), H(0x8B7DC8), H(0x47369A),
    H(0xFF4FA3), H(0x2EE59D), H(0xFFC83D), H(0x4FB3FF), H(0xFF5A6A), H(0xFF8A3D), H(0xC4BBF0), H(0x7F71BC),
    24, false },
};

Theme g_theme = THEMES[THEME_BAMBU];

void theme_apply(uint8_t id) { g_theme = THEMES[id < THEME_COUNT ? id : THEME_BAMBU]; }
const char* theme_name(uint8_t id) { return id < THEME_COUNT ? THEMES[id].name : ""; }
