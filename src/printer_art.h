#pragma once
// Simplified vector drawing of a printer, shown when the printer is idle.
// Drawn once per model family and size with LVGL shapes, then cached as an image.
#include <lvgl.h>

// Pictures to choose from (Settings > printer > Edit), grouped by maker. PIC_AUTO follows the
// model the printer reports. The numbers are stored (NVS "g<slot>"): only append new ones.
enum PrinterPic : uint8_t {
  PIC_AUTO,
  PIC_X1, PIC_P1S, PIC_P1P, PIC_A1, PIC_A1MINI, PIC_H2D, PIC_H2S,                 // Bambu Lab
  PIC_CR_K1, PIC_CR_K1MAX, PIC_CR_K2, PIC_CR_ENDER3V3, PIC_CR_HI, PIC_CR_SPARKX,    // Creality
  PIC_PR_MK4, PIC_PR_MINI, PIC_PR_XL, PIC_PR_COREONE,                              // Prusa
  PIC_LOGO, PIC_SMILE,                                                             // for every maker
  PIC_SM_U1,                                                                       // Klipper: Snapmaker U1
  PIC_KLIPPER,                                                                     // Klipper: generic CoreXY
  PIC_EL_CC, PIC_EL_NEPTUNE, PIC_EL_SATURN, PIC_EL_MARS,                           // Elegoo
  PIC_AC_KOBRA, PIC_AC_S1, PIC_AC_PHOTON,                                          // Anycubic
  PIC_COUNT
};
const char* printer_pic_name(uint8_t pic);                  // "X1", "K1 / K1C", "MK4" ...
int         printer_pic_brand(uint8_t pic);                 // Brand, or -1 for Auto and the fun pictures
uint8_t     printer_pic_auto(const char* modelCode, uint8_t brand);   // picture that fits the model
const lv_image_dsc_t* printer_pic(uint8_t pic, const char* modelCode, int size, uint8_t brand = 0);
inline const lv_image_dsc_t* printer_art(const char* modelCode, int size) { return printer_pic(PIC_AUTO, modelCode, size); }

// Small drawn icons that Material Icons does not have (Bambu style)
enum ArtIcon { ART_NOZZLE, ART_BED, ART_UV };   // ART_UV: UV LED of a resin printer
const lv_image_dsc_t* icon_art(ArtIcon kind, int size, lv_color_t col);