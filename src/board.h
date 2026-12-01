#pragma once
// Waveshare ESP32-S3-Touch-LCD-7: 800x480 RGB panel (ST7262), GT911 touch,
// CH422G IO expander (backlight, resets, USB/CAN select).
#include <Arduino.h>

#define SCREEN_W 800
#define SCREEN_H 480

void board_init();               // expander, panel, touch, LVGL display + input
void board_backlight(bool on);
void board_resync();             // call after flash writes: re-aligns the picture
void board_set_pclk(uint32_t hz);
void board_perf(uint32_t& renderUs, uint32_t& waitUs);   // timing of the last screen refresh
uint32_t board_resync_count();
void board_sync_info(int32_t& baseline, int32_t& minD, int32_t& maxD);   // timing (CPU cycles) since last call   // how often a shifted picture was corrected (diagnostics)
