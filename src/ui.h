#pragma once
#include <lvgl.h>
#include "model.h"
#include "fonts.h"
#include "board.h"

// ---------------------------------------------------------------------
//  Colors - flat greys with Bambu green as the only accent
// ---------------------------------------------------------------------
#define C_BG        lv_color_hex(0x1B1B1B)
#define C_SIDEBAR   lv_color_hex(0x262626)
#define C_PANEL     lv_color_hex(0x2C2C2C)
#define C_PANEL2    lv_color_hex(0x3A3A3A)   // raised: image tiles, keys, buttons
#define C_PRESSED   lv_color_hex(0x4A4A4A)
#define C_STRIP     lv_color_hex(0x232323)   // name strip under images
#define C_TRACK     lv_color_hex(0xDCDCDC)   // progress bar background
#define C_TEXT      lv_color_hex(0xFFFFFF)
#define C_DIM       lv_color_hex(0xA3A3A3)
#define C_FAINT     lv_color_hex(0x6A6A6A)
#define C_BORDER    lv_color_hex(0x3C3C3C)
#define C_GREEN     lv_color_hex(0x00AE42)
#define C_PREPARE   lv_color_hex(0x00AE42)
#define C_YELLOW    lv_color_hex(0xF4B400)
#define C_BLUE      lv_color_hex(0x3A8DFF)
#define C_RED       lv_color_hex(0xE8473B)
#define C_ORANGE    lv_color_hex(0xF26A1B)
#define C_IDLE      lv_color_hex(0xA3A3A3)
#define C_OFFLINE   lv_color_hex(0x6A6A6A)
// old names used by the setup screens
#define C_CARD      C_PANEL
#define C_CARD2     C_PANEL2
#define C_HEADER    C_SIDEBAR

// ---------------------------------------------------------------------
//  Layout: top bar (name, tabs, clock, settings), content below
// ---------------------------------------------------------------------
#define SIDEBAR_W  0
#define TOP_H      56
#define CONTENT_X  SIDEBAR_W
#define CONTENT_Y  TOP_H
#define CONTENT_W  (SCREEN_W - SIDEBAR_W)
#define CONTENT_H  (SCREEN_H - TOP_H)
#define HEADER_H   TOP_H          // overlays (setup screens)

enum Tab { TAB_PRINTERS, TAB_FILAMENT, TAB_HISTORY, TAB_SETTINGS };

// ---------------------------------------------------------------------
//  Shared UI state (ui_main.cpp) - only used from the UI task
// ---------------------------------------------------------------------
extern PrinterState  g_snap[MAX_PRINTERS];     // copies of g_state, refreshed by ui_tick
extern PrinterConfig g_snapCfg[MAX_PRINTERS];
extern bool          g_snapUsed[MAX_PRINTERS];
extern lv_image_dsc_t g_thS[MAX_PRINTERS], g_thF[MAX_PRINTERS], g_thL[MAX_PRINTERS];
extern bool          g_hasThumb[MAX_PRINTERS];

void ui_init();
void ui_tick();
void ui_show_tab(Tab t);
void ui_rebuild_printers();          // printer list changed (add / remove / order)
lv_obj_t* ui_content();              // area right of the sidebar, below the top bar
lv_obj_t* ui_title_right();          // container in the top bar for page buttons
void ui_set_title(const char* text, bool back);   // kept for compatibility (no title row any more)
bool ui_finished_visible(uint8_t slot);            // "Finished"/"Failed" not dismissed yet
void ui_dismiss(uint8_t slot);                     // dismiss "Finished"/"Failed" -> printer counts as idle

// effective visual state of a printer
JobState  ui_job(uint8_t slot);
bool      ui_online(uint8_t slot);
lv_color_t ui_state_color(uint8_t slot);
const char* ui_state_text(uint8_t slot);
const char* ui_wifi_icon(uint8_t slot);                    // signal bars / not connected
lv_color_t ui_wifi_color(uint8_t slot);
void ui_fmt_duration(int minutes, char* out, size_t n);   // "2h 18m"
void ui_fmt_temp(float t, char* out, size_t n);           // "220°C" / "—"
void ui_tray_text(const PrinterState& s, char* out, size_t n, uint32_t& color, bool& ok);
bool ui_active_tray(const PrinterState& s, int& ams, int& slot);
void ui_set_text(lv_obj_t* label, const char* text);      // only redraws when the text changed

// ---- helpers (ui_common.cpp) ----
lv_obj_t* ui_label(lv_obj_t* parent, const lv_font_t* f, lv_color_t c, const char* text);
lv_obj_t* ui_box(lv_obj_t* parent, int x, int y, int w, int h);   // plain container, no style
lv_obj_t* ui_panel(lv_obj_t* parent, int x, int y, int w, int h); // flat grey panel
lv_obj_t* ui_button(lv_obj_t* parent, const char* text, lv_color_t col, bool filled);
lv_obj_t* ui_icon_button(lv_obj_t* parent, const char* icon, const lv_font_t* f, lv_color_t col);
lv_obj_t* ui_overlay(const char* title, bool closable);   // full-screen sheet on top
lv_obj_t* ui_overlay_body(lv_obj_t* ov);
void      ui_overlay_close(lv_obj_t* ov);
lv_obj_t* ui_textarea(lv_obj_t* parent, const char* placeholder, bool password);
lv_obj_t* ui_keyboard(lv_obj_t* parent, lv_obj_t* ta);
void      ui_toast(const char* text);
typedef void (*ui_cb_t)(void* user);
void      ui_confirm(const char* title, const char* text, const char* ok, lv_color_t okCol, ui_cb_t cb, void* user);
lv_obj_t* ui_drag_dots(lv_obj_t* parent, lv_color_t col);
lv_obj_t* ui_color_squares(lv_obj_t* parent, const PrinterState& s, int maxCount, int w, int h);

// ---- cards (ui_cards.cpp) ----
void cards_build(lv_obj_t* parent);
void cards_update(uint8_t slot);
void cards_update_thumb(uint8_t slot);

// ---- detail (ui_detail.cpp) ----
void detail_open(uint8_t slot);
void detail_close();
void detail_update(uint8_t slot);
void detail_update_thumb(uint8_t slot);
void printer_menu(uint8_t slot, lv_obj_t* anchor);
void cmd_pause_resume(uint8_t slot);
void cmd_stop(uint8_t slot);
void cmd_light(uint8_t slot);
void cmd_speed(uint8_t slot, int level);

// ---- pages (ui_pages.cpp) ----
void page_filament_build(lv_obj_t* parent);
void ui_show_filament(uint8_t slot);   // open the Filament tab with this printer selected
void page_filament_update();
void page_history_build(lv_obj_t* parent);
void page_settings_build(lv_obj_t* parent);
void history_store(const HistoryEvent& e);

// ---- screensaver (saver.cpp) ----
void saver_build();
void saver_show();
void saver_hide();
void saver_update();
bool saver_active();
bool saver_is_preview();
void saver_preview();                // show now; stays until touched (ignores running prints)

// ---- setup (ui_setup.cpp) ----
void setup_wifi_open(bool firstRun);
void setup_add_printer_open();
void setup_printer_form(int slot, const Discovered* d);   // slot -1 = new
void setup_tick();
