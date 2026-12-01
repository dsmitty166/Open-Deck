#pragma once
// Simplified vector drawing of a printer, shown when the printer is idle.
// Drawn once per model family and size with LVGL shapes, then cached as an image.
#include <lvgl.h>

const lv_image_dsc_t* printer_art(const char* modelCode, int size);

// Small drawn icons that Material Icons does not have (Bambu style)
enum ArtIcon { ART_NOZZLE, ART_BED };
const lv_image_dsc_t* icon_art(ArtIcon kind, int size, lv_color_t col);