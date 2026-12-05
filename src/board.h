#pragma once
// Waveshare ESP32-S3-Touch-LCD-7: 800x480 RGB panel (ST7262), GT911 touch,
// CH422G IO expander (backlight, resets, USB/CAN select).
// Waveshare ESP32-S3-Touch-LCD-7B (beta): 1024x600 panel, other IO expander; detected at
// start, the 800x480 interface is shown in the middle of the panel.
#include <Arduino.h>

// size of the interface (on the 7B the panel is bigger)
#define SCREEN_W 800
#define SCREEN_H 480

bool board_is_7b();

void board_init();               // expander, panel, touch, LVGL display + input
void board_backlight(bool on);   // only on / off: the backlight of this board cannot be dimmed
bool board_backlight_on();
void board_sd_select(bool on);   // SD card chip select (IO expander)
void board_resync();             // call after flash writes: re-aligns the picture
void board_set_pclk(uint32_t hz);
void board_perf(uint32_t& renderUs, uint32_t& waitUs);   // timing of the last screen refresh
uint32_t board_resync_count();
void board_fake_touch(int x, int y, uint32_t ms);   // simulated finger press (serial "tap")
const uint16_t* board_screen_pixels();   // RGB565 picture on screen (call from the UI task)
int board_screen_stride();               // pixels per line of that picture (7B: 1024)
void board_sync_info(int32_t& baseline, int32_t& minD, int32_t& maxD);   // timing (CPU cycles) since last call   // how often a shifted picture was corrected (diagnostics)
