#include "ui.h"

lv_obj_t* ui_label(lv_obj_t* parent, const lv_font_t* f, lv_color_t c, const char* text) {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, c, 0);
  lv_label_set_text(l, text);
  return l;
}

lv_obj_t* ui_box(lv_obj_t* parent, int x, int y, int w, int h) {
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  return o;
}

lv_obj_t* ui_panel(lv_obj_t* parent, int x, int y, int w, int h) {
  lv_obj_t* o = ui_box(parent, x, y, w, h);
  lv_obj_set_style_bg_color(o, C_PANEL, 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(o, 12, 0);
  return o;
}

// Flat Bambu-style button: grey with white text, or filled with the accent color
lv_obj_t* ui_button(lv_obj_t* parent, const char* text, lv_color_t col, bool filled) {
  lv_obj_t* b = lv_button_create(parent);
  lv_obj_remove_style_all(b);
  lv_obj_set_height(b, 40);
  lv_obj_set_style_pad_hor(b, 18, 0);
  lv_obj_set_style_radius(b, 8, 0);
  lv_obj_set_style_bg_color(b, filled ? col : C_PANEL2, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(b, filled ? lv_color_darken(col, 40) : C_PRESSED, LV_STATE_PRESSED);
  lv_obj_t* l = ui_label(b, S14, filled ? lv_color_white() : col, text);
  lv_obj_center(l);
  lv_obj_set_width(b, LV_SIZE_CONTENT);
  return b;
}

lv_obj_t* ui_icon_button(lv_obj_t* parent, const char* icon, const lv_font_t* f, lv_color_t col) {
  lv_obj_t* b = lv_button_create(parent);
  lv_obj_remove_style_all(b);
  lv_obj_set_size(b, 40, 40);
  lv_obj_set_style_radius(b, 8, 0);
  lv_obj_set_style_bg_color(b, C_PRESSED, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
  lv_obj_t* l = ui_label(b, f, col, icon);
  lv_obj_center(l);
  return b;
}

// ---------------------------------------------------------------------
//  Full-screen overlay sheets (setup, forms)
// ---------------------------------------------------------------------
static void overlayCloseCb(lv_event_t* e) { ui_overlay_close((lv_obj_t*)lv_event_get_user_data(e)); }

lv_obj_t* ui_overlay(const char* title, bool closable) {
  lv_obj_t* ov = ui_box(lv_layer_top(), 0, 0, SCREEN_W, SCREEN_H);
  lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(ov, C_BG, 0);
  lv_obj_set_style_bg_opa(ov, LV_OPA_COVER, 0);
  lv_obj_t* hdr = ui_box(ov, 0, 0, SCREEN_W, HEADER_H + 6);
  lv_obj_t* t = ui_label(hdr, B24, C_TEXT, title);
  lv_obj_align(t, LV_ALIGN_LEFT_MID, 24, 0);
  if (closable) {
    lv_obj_t* x = ui_icon_button(hdr, ICO_CLOSE, I28, C_TEXT);
    lv_obj_align(x, LV_ALIGN_RIGHT_MID, -14, 0);
    lv_obj_add_event_cb(x, overlayCloseCb, LV_EVENT_CLICKED, ov);
  }
  lv_obj_t* body = ui_box(ov, 0, HEADER_H + 6, SCREEN_W, SCREEN_H - HEADER_H - 6);
  lv_obj_set_user_data(ov, body);
  return ov;
}

lv_obj_t* ui_overlay_body(lv_obj_t* ov) { return (lv_obj_t*)lv_obj_get_user_data(ov); }

void ui_overlay_close(lv_obj_t* ov) {
  if (ov) lv_obj_delete_async(ov);
}

// ---------------------------------------------------------------------
lv_obj_t* ui_textarea(lv_obj_t* parent, const char* placeholder, bool password) {
  lv_obj_t* ta = lv_textarea_create(parent);
  lv_textarea_set_one_line(ta, true);
  lv_textarea_set_placeholder_text(ta, placeholder);
  lv_textarea_set_password_mode(ta, password);
  lv_obj_set_height(ta, 44);
  lv_obj_set_style_text_font(ta, F16, 0);
  lv_obj_set_style_text_color(ta, C_TEXT, 0);
  lv_obj_set_style_bg_color(ta, C_PANEL, 0);
  lv_obj_set_style_border_width(ta, 2, 0);
  lv_obj_set_style_border_color(ta, C_PANEL, 0);
  lv_obj_set_style_border_color(ta, C_GREEN, LV_STATE_FOCUSED);
  lv_obj_set_style_radius(ta, 8, 0);
  lv_obj_set_style_pad_ver(ta, 10, 0);
  lv_obj_set_style_text_color(ta, C_FAINT, LV_PART_TEXTAREA_PLACEHOLDER);
  lv_obj_set_style_bg_color(ta, C_GREEN, LV_PART_CURSOR);
  return ta;
}

// ---------------------------------------------------------------------
//  Keyboard: number row always visible; the bottom-left key switches between
//  letters and symbols and stays in the same place in both layouts.
// ---------------------------------------------------------------------
#define K  4                                   // normal key width
#define KF (LV_BUTTONMATRIX_CTRL_NO_REPEAT | LV_BUTTONMATRIX_CTRL_CLICK_TRIG)
#define KC (KF | LV_BUTTONMATRIX_CTRL_CHECKED) // function key (darker)

static const char* const MAP_LC[] = {
  "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
  "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
  "a", "s", "d", "f", "g", "h", "j", "k", "l", "-", "\n",
  LV_SYMBOL_UP, "z", "x", "c", "v", "b", "n", "m", ".", LV_SYMBOL_BACKSPACE, "\n",
  "#+=", "@", "_", " ", "/", LV_SYMBOL_OK, "" };
static const char* const MAP_UC[] = {
  "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
  "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
  "A", "S", "D", "F", "G", "H", "J", "K", "L", "-", "\n",
  LV_SYMBOL_UP, "Z", "X", "C", "V", "B", "N", "M", ".", LV_SYMBOL_BACKSPACE, "\n",
  "#+=", "@", "_", " ", "/", LV_SYMBOL_OK, "" };
static const char* const MAP_SP[] = {
  "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
  "!", "\"", "#", "$", "%", "&", "'", "(", ")", "*", "\n",
  "+", ",", ":", ";", "<", "=", ">", "?", "[", "]", "\n",
  "\\", "^", "`", "{", "|", "}", "~", "\xE2\x82\xAC", "\xC2\xA7", LV_SYMBOL_BACKSPACE, "\n",
  "abc", "@", "_", " ", "/", LV_SYMBOL_OK, "" };

#define KS (lv_buttonmatrix_ctrl_t)(K)
#define KB (lv_buttonmatrix_ctrl_t)(KF | K)
#define KM (lv_buttonmatrix_ctrl_t)(KC | K)
#define KMODE (lv_buttonmatrix_ctrl_t)(KC | 6)
#define KSPACE (lv_buttonmatrix_ctrl_t)(14)
#define KOK (lv_buttonmatrix_ctrl_t)(KC | 8)
#define ROW10 KS, KS, KS, KS, KS, KS, KS, KS, KS, KS

static const lv_buttonmatrix_ctrl_t CTRL_LC[] = {
  ROW10, ROW10, ROW10,
  KM, KS, KS, KS, KS, KS, KS, KS, KS, KB,
  KMODE, KS, KS, KSPACE, KS, KOK };
static const lv_buttonmatrix_ctrl_t CTRL_UC[] = {
  ROW10, ROW10, ROW10,
  KB, KS, KS, KS, KS, KS, KS, KS, KS, KB,   // shift lit while upper case is on
  KMODE, KS, KS, KSPACE, KS, KOK };
static const lv_buttonmatrix_ctrl_t CTRL_SP[] = {
  ROW10, ROW10, ROW10,
  KS, KS, KS, KS, KS, KS, KS, KS, KS, KB,
  KMODE, KS, KS, KSPACE, KS, KOK };

static void kbEvent(lv_event_t* e) {
  lv_obj_t* kb = (lv_obj_t*)lv_event_get_target(e);
  uint32_t id = lv_buttonmatrix_get_selected_button(kb);
  if (id == LV_BUTTONMATRIX_BUTTON_NONE) return;
  const char* t = lv_buttonmatrix_get_button_text(kb, id);
  if (!t) return;
  lv_obj_t* ta = lv_keyboard_get_textarea(kb);
  lv_keyboard_mode_t mode = lv_keyboard_get_mode(kb);
  if (!strcmp(t, "#+=")) { lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_SPECIAL); return; }
  if (!strcmp(t, "abc")) { lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_LOWER); return; }
  if (!strcmp(t, LV_SYMBOL_UP)) {
    lv_keyboard_set_mode(kb, mode == LV_KEYBOARD_MODE_TEXT_UPPER ? LV_KEYBOARD_MODE_TEXT_LOWER
                                                                  : LV_KEYBOARD_MODE_TEXT_UPPER);
    return;
  }
  if (!strcmp(t, LV_SYMBOL_OK)) { lv_obj_send_event(kb, LV_EVENT_READY, nullptr); return; }
  if (!ta) return;
  if (!strcmp(t, LV_SYMBOL_BACKSPACE)) { lv_textarea_delete_char(ta); return; }
  lv_textarea_add_text(ta, t);
}

lv_obj_t* ui_keyboard(lv_obj_t* parent, lv_obj_t* ta) {
  lv_obj_t* kb = lv_keyboard_create(parent);
  lv_obj_remove_event_cb(kb, lv_keyboard_def_event_cb);
  lv_obj_add_event_cb(kb, kbEvent, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_LOWER, MAP_LC, CTRL_LC);
  lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_UPPER, MAP_UC, CTRL_UC);
  lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_SPECIAL, MAP_SP, CTRL_SP);
  lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_LOWER);
  lv_obj_set_size(kb, SCREEN_W, 236);
  lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_set_style_bg_color(kb, C_SIDEBAR, 0);
  lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(kb, 0, 0);
  lv_obj_set_style_radius(kb, 0, 0);
  lv_obj_set_style_pad_all(kb, 6, 0);
  lv_obj_set_style_pad_gap(kb, 6, 0);
  // built-in font: it contains LVGL's keyboard symbols (backspace, enter, shift)
  lv_obj_set_style_text_font(kb, &lv_font_montserrat_20, LV_PART_ITEMS);
  lv_obj_set_style_text_color(kb, C_TEXT, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(kb, C_PANEL2, LV_PART_ITEMS);
  lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, LV_PART_ITEMS);
  lv_obj_set_style_radius(kb, 6, LV_PART_ITEMS);
  lv_obj_set_style_border_width(kb, 0, LV_PART_ITEMS);
  lv_obj_set_style_shadow_width(kb, 0, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(kb, C_PANEL, LV_PART_ITEMS | LV_STATE_CHECKED);
  lv_obj_set_style_text_color(kb, C_TEXT, LV_PART_ITEMS | LV_STATE_CHECKED);
  lv_obj_set_style_bg_color(kb, C_GREEN, LV_PART_ITEMS | LV_STATE_PRESSED);
  if (ta) lv_keyboard_set_textarea(kb, ta);
  return kb;
}

void ui_toast(const char* text) {
  lv_obj_t* t = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(t);
  lv_obj_set_size(t, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_style_bg_color(t, C_PANEL2, 0);
  lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(t, 8, 0);
  lv_obj_set_style_pad_hor(t, 20, 0);
  lv_obj_set_style_pad_ver(t, 12, 0);
  ui_label(t, S14, C_TEXT, text);
  lv_obj_align(t, LV_ALIGN_BOTTOM_MID, SIDEBAR_W / 2, -20);
  lv_obj_delete_delayed(t, 2600);
}

// ---------------------------------------------------------------------
//  Confirm dialog
// ---------------------------------------------------------------------
struct ConfirmCtx {
  ui_cb_t cb;
  void*   user;
  lv_obj_t* bg;
};

static void confirmBtn(lv_event_t* e) {
  ConfirmCtx* c = (ConfirmCtx*)lv_event_get_user_data(e);
  lv_obj_t* btn = (lv_obj_t*)lv_event_get_target(e);
  bool ok = lv_obj_get_user_data(btn) != nullptr;
  if (ok && c->cb) c->cb(c->user);
  lv_obj_delete_async(c->bg);
}
static void confirmFree(lv_event_t* e) { delete (ConfirmCtx*)lv_event_get_user_data(e); }

void ui_confirm(const char* title, const char* text, const char* ok, lv_color_t okCol, ui_cb_t cb, void* user) {
  ConfirmCtx* c = new ConfirmCtx{ cb, user, nullptr };
  lv_obj_t* bg = ui_box(lv_layer_top(), 0, 0, SCREEN_W, SCREEN_H);
  c->bg = bg;
  lv_obj_add_flag(bg, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(bg, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(bg, LV_OPA_60, 0);
  lv_obj_add_event_cb(bg, confirmFree, LV_EVENT_DELETE, c);

  lv_obj_t* box = ui_panel(bg, 0, 0, 440, 210);
  lv_obj_center(box);
  lv_obj_t* t = ui_label(box, B20, C_TEXT, title);
  lv_obj_set_pos(t, 24, 22);
  lv_obj_t* tx = ui_label(box, F14, C_DIM, text);
  lv_obj_set_width(tx, 392);
  lv_label_set_long_mode(tx, LV_LABEL_LONG_WRAP);
  lv_obj_set_pos(tx, 24, 60);

  lv_obj_t* cancel = ui_button(box, "Cancel", C_TEXT, false);
  lv_obj_align(cancel, LV_ALIGN_BOTTOM_RIGHT, -140, -20);
  lv_obj_add_event_cb(cancel, confirmBtn, LV_EVENT_CLICKED, c);
  lv_obj_t* okb = ui_button(box, ok, okCol, true);
  lv_obj_set_user_data(okb, (void*)1);
  lv_obj_align(okb, LV_ALIGN_BOTTOM_RIGHT, -20, -20);
  lv_obj_add_event_cb(okb, confirmBtn, LV_EVENT_CLICKED, c);
}

// 6 dots, 3 in a row, 2 rows: the drag handle
lv_obj_t* ui_drag_dots(lv_obj_t* parent, lv_color_t col) {
  lv_obj_t* h = ui_box(parent, 0, 0, 26, 18);
  for (int r = 0; r < 2; r++)
    for (int c = 0; c < 3; c++) {
      lv_obj_t* d = ui_box(h, 3 + c * 8, 3 + r * 8, 4, 4);
      lv_obj_set_style_radius(d, 2, 0);
      lv_obj_set_style_bg_color(d, col, 0);
      lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
      lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
    }
  return h;
}

// Row of small colored rectangles, one per filament slot (like the printer's own screen).
// The slot in use is drawn taller.
lv_obj_t* ui_color_squares(lv_obj_t* parent, const PrinterState& s, int maxCount, int w, int h) {
  lv_obj_t* row = ui_box(parent, 0, 0, LV_SIZE_CONTENT, h + 4);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  lv_obj_set_style_pad_column(row, 5, 0);
  lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);   // taps go to the parent
  int aAms = -1, aSlot = -1;
  bool aok = ui_active_tray(s, aAms, aSlot);
  int n = 0;
  for (uint8_t i = 0; i < s.trayCount && n < maxCount; i++) {
    const Tray& t = s.trays[i];
    bool active = aok && t.ams == aAms && t.slot == aSlot;
    lv_obj_t* q = ui_box(row, 0, 0, w, active ? h + 4 : h);
    lv_obj_remove_flag(q, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(q, 2, 0);
    if (t.present) {
      lv_obj_set_style_bg_color(q, lv_color_hex(t.color), 0);
      lv_obj_set_style_bg_opa(q, LV_OPA_COVER, 0);
    } else {
      lv_obj_set_style_border_color(q, C_FAINT, 0);
      lv_obj_set_style_border_width(q, 1, 0);
    }
    n++;
  }
  return row;
}
