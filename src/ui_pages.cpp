// Filament, History and Settings tabs.
#include "ui.h"
#include <WiFi.h>
#include <FFat.h>

// =====================================================================
//  Filament: one printer at a time (selector row on top), 4 slots per row
// =====================================================================
#define SLOT_W ((CONTENT_W - 24 - 3 * 10) / 4)

static lv_obj_t* filList = nullptr;
static int8_t    filSel = -1;   // selected printer slot

static void slotChip(lv_obj_t* parent, const Tray& t, bool active, const char* name) {
  lv_obj_t* c = ui_box(parent, 0, 0, SLOT_W, 76);
  lv_obj_set_style_radius(c, 12, 0);
  lv_obj_set_style_bg_color(c, C_PANEL, 0);
  lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(c, C_GREEN, 0);
  lv_obj_set_style_border_width(c, active ? 2 : 0, 0);
  lv_obj_t* dot = ui_box(c, 14, 16, TW(44), 44);   // TW: looks round on the panel
  lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(dot, lv_color_hex(t.color), 0);
  lv_obj_set_style_bg_opa(dot, t.present ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_color(dot, C_FAINT, 0);
  lv_obj_set_style_border_width(dot, t.present ? 1 : 2, 0);
  lv_obj_t* n = ui_label(c, F11, active ? C_GREEN : C_DIM, active ? "IN USE" : name);
  lv_obj_set_pos(n, 70, 12);
  if (active) {
    lv_obj_t* n2 = ui_label(c, F11, C_DIM, name);
    lv_obj_set_pos(n2, 116, 12);
  }
  lv_obj_t* ty = ui_label(c, B18, t.present ? C_TEXT : C_FAINT, t.present ? t.type : "Empty");
  lv_obj_set_pos(ty, 70, 28);
  if (t.present && t.remain >= 0) {
    char b[16];
    snprintf(b, sizeof(b), "%d%%", t.remain);
    lv_obj_t* r = ui_label(c, F12, C_DIM, b);
    lv_obj_set_pos(r, 70, 52);
  }
}

static void selCb(lv_event_t* e) {
  filSel = (int8_t)(intptr_t)lv_event_get_user_data(e);
  ui_show_tab(TAB_FILAMENT);
}

void ui_show_filament(uint8_t slot) {
  filSel = slot;
  ui_show_tab(TAB_FILAMENT);
}

static void buildFilamentList() {
  lv_obj_clean(filList);
  if (filSel < 0 || !g_snapUsed[filSel]) filSel = g_orderCount ? g_order[0] : -1;
  if (filSel < 0) {
    ui_label(filList, F14, C_DIM, "No printers added yet.");
    return;
  }
  uint8_t s = filSel;
  const PrinterState& st = g_snap[s];
  if (!ui_online(s) || !st.trayCount) {
    ui_label(filList, F14, C_DIM, ui_online(s) ? "No filament information from this printer." : "Printer offline.");
    return;
  }
  int aAms = -1, aSlot = -1;
  bool aok = ui_active_tray(st, aAms, aSlot);
  uint8_t units[MAX_TRAYS];
  uint8_t nu = 0;
  for (uint8_t i = 0; i < st.trayCount; i++) {
    bool seen = false;
    for (uint8_t k = 0; k < nu; k++) if (units[k] == st.trays[i].ams) seen = true;
    if (!seen) units[nu++] = st.trays[i].ams;
  }
  for (uint8_t k = 0; k < nu; k++) {
    uint8_t id = units[k];
    char title[80];
    if (id >= 254) snprintf(title, sizeof(title), "External spool");
    else if (id >= 128) snprintf(title, sizeof(title), "AMS HT %d", id - 127);
    else if (id < 4) snprintf(title, sizeof(title), "AMS %c", 'A' + id);
    else snprintf(title, sizeof(title), "AMS %d", id);
    for (uint8_t a = 0; a < st.amsCount; a++) {
      if (st.ams[a].id != id) continue;
      char h[32];
      if (st.ams[a].humidity >= 0) {
        if (st.ams[a].humidityIsLevel) snprintf(h, sizeof(h), "     " ICO_WATER " level %d", st.ams[a].humidity);
        else snprintf(h, sizeof(h), "     " ICO_WATER " %d%%", st.ams[a].humidity);
        strlcat(title, h, sizeof(title));
      }
      if (st.ams[a].temp > -100) {
        snprintf(h, sizeof(h), "     " ICO_THERMO " %d\xC2\xB0" "C", st.ams[a].temp);
        strlcat(title, h, sizeof(title));
      }
    }
    lv_obj_t* ut = ui_label(filList, S14, C_DIM, title);
    lv_obj_set_width(ut, lv_pct(100));
    for (uint8_t i = 0; i < st.trayCount; i++) {
      const Tray& t = st.trays[i];
      if (t.ams != id) continue;
      char nm[16];
      if (id >= 254) snprintf(nm, sizeof(nm), "EXT");
      else if (id >= 128) snprintf(nm, sizeof(nm), "HT%d", id - 127);
      else if (id < 4) snprintf(nm, sizeof(nm), "%c%d", 'A' + id, t.slot + 1);
      else snprintf(nm, sizeof(nm), "%d", t.slot + 1);
      slotChip(filList, t, aok && t.ams == aAms && t.slot == aSlot, nm);
    }
  }
}

void page_filament_build(lv_obj_t* parent) {
  if (filSel < 0 || !g_snapUsed[filSel]) filSel = g_orderCount ? g_order[0] : -1;
  // printer selector
  lv_obj_t* sel = ui_box(parent, 12, 8, CONTENT_W - 24, 40);
  lv_obj_set_flex_flow(sel, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(sel, 8, 0);
  lv_obj_add_flag(sel, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(sel, LV_DIR_HOR);
  lv_obj_set_scrollbar_mode(sel, LV_SCROLLBAR_MODE_OFF);
  for (uint8_t p = 0; p < g_orderCount; p++) {
    uint8_t s = g_order[p];
    bool on = s == filSel;
    lv_obj_t* b = ui_button(sel, g_snapCfg[s].name, on ? C_GREEN : C_TEXT, on);
    lv_obj_add_event_cb(b, selCb, LV_EVENT_CLICKED, (void*)(intptr_t)s);
  }

  filList = lv_obj_create(parent);
  lv_obj_remove_style_all(filList);
  lv_obj_set_size(filList, CONTENT_W - 24, LV_SIZE_CONTENT);
  lv_obj_set_pos(filList, 12, 60);
  lv_obj_set_flex_flow(filList, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_row(filList, 10, 0);
  lv_obj_set_style_pad_column(filList, 10, 0);
  lv_obj_remove_flag(filList, LV_OBJ_FLAG_SCROLLABLE);
  buildFilamentList();
}

void page_filament_update() {
  if (!filList) return;
  int y = lv_obj_get_scroll_y(ui_content());
  buildFilamentList();
  lv_obj_update_layout(ui_content());
  lv_obj_scroll_to_y(ui_content(), y, LV_ANIM_OFF);
}
// =====================================================================
//  History (FFat: /hist.bin with fixed records + /h<end>.bin preview images)
// =====================================================================
#define HIST_FILE  "/hist.bin"
#define HIST_MAX   100
#define HIST_THUMB 56
#define HIST_TW    TW(HIST_THUMB)   // stored narrower: panel pixels are not square

struct HistRec {
  uint32_t start, end;
  uint8_t  result, hasThumb, pad[2];
  char     name[64];
  char     printer[32];
};

static void thumbPath(uint32_t end, char* p, size_t n) { snprintf(p, n, "/h%lu.bin", (unsigned long)end); }

void history_store(const HistoryEvent& e) {
  HistRec r = {};
  r.start = e.start;
  r.end = e.end;
  r.result = e.result;
  strlcpy(r.name, e.name[0] ? e.name : "Unnamed", sizeof(r.name));
  strlcpy(r.printer, e.printer, sizeof(r.printer));
  // small copy of the preview image
  if (e.slot < MAX_PRINTERS && g_hasThumb[e.slot] && g_thS[e.slot].data) {
    uint8_t* px = (uint8_t*)malloc(HIST_TW * HIST_THUMB * 4);
    if (px) {
      const uint8_t* src = g_thS[e.slot].data;
      int sw = g_thS[e.slot].header.w, sh = g_thS[e.slot].header.h;
      for (int y = 0; y < HIST_THUMB; y++)
        for (int x = 0; x < HIST_TW; x++)
          memcpy(px + (y * HIST_TW + x) * 4, src + ((y * sh / HIST_THUMB) * sw + x * sw / HIST_TW) * 4, 4);
      char p[24];
      thumbPath(r.end, p, sizeof(p));
      File f = FFat.open(p, FILE_WRITE);
      if (f) { f.write(px, HIST_TW * HIST_THUMB * 4); f.close(); r.hasThumb = 1; }
      free(px);
    }
  }
  File f = FFat.open(HIST_FILE, FILE_APPEND);
  if (!f) return;
  f.write((const uint8_t*)&r, sizeof(r));
  size_t n = f.size() / sizeof(HistRec);
  f.close();
  if (n > HIST_MAX) {   // keep the newest 80
    File in = FFat.open(HIST_FILE, FILE_READ);
    size_t keep = 80, drop = n - keep;
    HistRec* all = (HistRec*)malloc(n * sizeof(HistRec));
    if (in && all) {
      in.read((uint8_t*)all, n * sizeof(HistRec));
      in.close();
      for (size_t i = 0; i < drop; i++) {
        if (all[i].hasThumb) { char p[24]; thumbPath(all[i].end, p, sizeof(p)); FFat.remove(p); }
      }
      File out = FFat.open(HIST_FILE, FILE_WRITE);
      if (out) { out.write((const uint8_t*)(all + drop), keep * sizeof(HistRec)); out.close(); }
    }
    free(all);
  }
}

// removes all entries of one printer (serial command "histdel <printer name>", for tests);
// returns the number of removed entries
int history_remove_printer(const char* printer) {
  File in = FFat.open(HIST_FILE, FILE_READ);
  if (!in) return 0;
  size_t n = in.size() / sizeof(HistRec);
  HistRec* all = (HistRec*)malloc(n * sizeof(HistRec) + 1);
  if (!all) { in.close(); return 0; }
  in.read((uint8_t*)all, n * sizeof(HistRec));
  in.close();
  size_t k = 0;
  int removed = 0;
  for (size_t i = 0; i < n; i++) {
    if (!strcmp(all[i].printer, printer)) {
      if (all[i].hasThumb) { char p[24]; thumbPath(all[i].end, p, sizeof(p)); FFat.remove(p); }
      removed++;
    } else {
      all[k++] = all[i];
    }
  }
  if (removed) {
    File out = FFat.open(HIST_FILE, FILE_WRITE);
    if (out) { out.write((const uint8_t*)all, k * sizeof(HistRec)); out.close(); }
  }
  free(all);
  return removed;
}

static lv_image_dsc_t histImg[20];

static void clearHistory(void*) {
  File f = FFat.open(HIST_FILE, FILE_READ);
  if (f) {
    HistRec r;
    while (f.read((uint8_t*)&r, sizeof(r)) == sizeof(r))
      if (r.hasThumb) { char p[24]; thumbPath(r.end, p, sizeof(p)); FFat.remove(p); }
    f.close();
  }
  FFat.remove(HIST_FILE);
  ui_show_tab(TAB_HISTORY);
}
static void clearCb(lv_event_t*) {
  ui_confirm("Clear history?", "All entries of the print history will be deleted.", "Clear", C_RED, clearHistory, nullptr);
}
static void histDelete(lv_event_t*) {
  for (auto& d : histImg) { if (d.data) free((void*)d.data); memset(&d, 0, sizeof(d)); }
}

// statistics over the whole history: prints, success rate, print time; per printer
static void historyStats(lv_obj_t* parent) {
  File f = FFat.open(HIST_FILE, FILE_READ);
  if (!f) return;
  struct P { char name[32]; uint16_t n, ok; uint32_t sec; } per[MAX_PRINTERS + 4] = {};
  int np = 0, total = 0, ok = 0;
  uint32_t sec = 0;
  HistRec r;
  while (f.read((uint8_t*)&r, sizeof(r)) == sizeof(r)) {
    uint32_t d = (r.start && r.end > r.start && r.end - r.start < 14 * 86400) ? r.end - r.start : 0;
    total++;
    if (!r.result) ok++;
    sec += d;
    int k = 0;
    while (k < np && strcmp(per[k].name, r.printer)) k++;
    if (k == np && np < (int)(sizeof(per) / sizeof(per[0]))) { strlcpy(per[np].name, r.printer, sizeof(per[np].name)); np++; }
    if (k < np) { per[k].n++; if (!r.result) per[k].ok++; per[k].sec += d; }
  }
  f.close();
  if (!total) return;
  lv_obj_t* box = ui_panel(parent, 12, 8, CONTENT_W - 24 - 182, 58);
  lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  char b[160];
  snprintf(b, sizeof(b), ICO_BAR_CHART "  %d prints   \xC2\xB7   %d %% successful   \xC2\xB7   %lu h %02lu min printing", total,
           ok * 100 / total, (unsigned long)(sec / 3600), (unsigned long)(sec % 3600 / 60));
  lv_obj_t* l = ui_label(box, S14, C_TEXT, b);
  lv_obj_set_pos(l, 12, 8);
  // per printer, most print time first
  for (int i = 0; i < np; i++)
    for (int j = i + 1; j < np; j++)
      if (per[j].sec > per[i].sec) { P t = per[i]; per[i] = per[j]; per[j] = t; }
  b[0] = 0;
  for (int i = 0; i < np && i < 5; i++) {
    char t[64];
    snprintf(t, sizeof(t), "%s%s %lu h (%u)", i ? "   \xC2\xB7   " : "", per[i].name, (unsigned long)(per[i].sec / 3600),
             per[i].n);
    strlcat(b, t, sizeof(b));
  }
  l = ui_label(box, F12, C_DIM, b);
  lv_obj_set_pos(l, 12, 32);
  lv_obj_set_width(l, CONTENT_W - 24 - 182 - 24);
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
}

void page_history_build(lv_obj_t* parent) {
  lv_obj_t* clr = ui_button(parent, ICO_DELETE " Clear history", C_TEXT, false);
  lv_obj_set_pos(clr, CONTENT_W - 12 - 170, 8);
  lv_obj_set_width(clr, 170);
  lv_obj_add_event_cb(clr, clearCb, LV_EVENT_CLICKED, nullptr);
  historyStats(parent);

  lv_obj_t* list = lv_obj_create(parent);
  lv_obj_remove_style_all(list);
  lv_obj_set_size(list, CONTENT_W - 24, LV_SIZE_CONTENT);
  lv_obj_set_pos(list, 12, 76);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(list, 8, 0);
  lv_obj_remove_flag(list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(list, histDelete, LV_EVENT_DELETE, nullptr);

  File f = FFat.open(HIST_FILE, FILE_READ);
  size_t n = f ? f.size() / sizeof(HistRec) : 0;
  if (!n) {
    lv_obj_t* ico = ui_label(parent, I48, C_FAINT, ICO_HISTORY);
    lv_obj_align(ico, LV_ALIGN_CENTER, 0, -30);
    lv_obj_t* t = ui_label(parent, F14, C_DIM, "Finished and failed prints will show up here.");
    lv_obj_align(t, LV_ALIGN_CENTER, 0, 20);
    if (f) f.close();
    return;
  }
  // newest first, at most 20 rows
  int shown = 0;
  for (long i = (long)n - 1; i >= 0 && shown < 20; i--, shown++) {
    HistRec r;
    f.seek(i * sizeof(HistRec));
    if (f.read((uint8_t*)&r, sizeof(r)) != sizeof(r)) break;
    lv_obj_t* row = ui_panel(list, 0, 0, CONTENT_W - 24, 66);
    lv_obj_set_pos(row, 0, 0);
    lv_obj_t* box = ui_box(row, 8, 4, HIST_THUMB, HIST_THUMB);
    lv_obj_set_style_radius(box, 8, 0);
    lv_obj_set_style_bg_color(box, C_CARD2, 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    bool img = false;
    if (r.hasThumb) {
      char p[24];
      thumbPath(r.end, p, sizeof(p));
      File tf = FFat.open(p, FILE_READ);
      uint8_t* px = (uint8_t*)malloc(HIST_TW * HIST_THUMB * 4);
      if (tf && px && tf.size() == HIST_TW * HIST_THUMB * 4 && tf.read(px, HIST_TW * HIST_THUMB * 4) == HIST_TW * HIST_THUMB * 4) {
        lv_image_dsc_t& d = histImg[shown];
        d.header.magic = LV_IMAGE_HEADER_MAGIC;
        d.header.cf = LV_COLOR_FORMAT_ARGB8888;
        d.header.w = HIST_TW;
        d.header.h = HIST_THUMB;
        d.header.stride = HIST_TW * 4;
        d.data_size = HIST_TW * HIST_THUMB * 4;
        d.data = px;
        px = nullptr;
        lv_obj_t* im = lv_image_create(box);
        lv_obj_center(im);
        lv_image_set_src(im, &d);
        img = true;
      }
      if (tf) tf.close();
      free(px);
    }
    if (!img) {
      lv_obj_t* ph = ui_label(box, I32, C_FAINT, ICO_PRINT);
      lv_obj_center(ph);
    }
    lv_obj_t* nm = ui_label(row, B16, C_TEXT, r.name);
    lv_obj_set_pos(nm, 80, 12);
    lv_obj_set_width(nm, 480);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
    char sub[96], when[24], dur[16] = "";
    time_t e = r.end;
    struct tm t;
    localtime_r(&e, &t);
    strftime(when, sizeof(when), "%d.%m.%Y %H:%M", &t);
    if (r.start && r.end > r.start) {
      ui_fmt_duration((r.end - r.start) / 60, dur, sizeof(dur));
      snprintf(sub, sizeof(sub), "%s   \xC2\xB7   %s   \xC2\xB7   " ICO_TIMER " %s", r.printer, when, dur);
    } else {
      snprintf(sub, sizeof(sub), "%s   \xC2\xB7   %s", r.printer, when);
    }
    lv_obj_t* sl = ui_label(row, F12, C_DIM, sub);
    lv_obj_set_pos(sl, 80, 36);
    lv_color_t rc = r.result ? C_RED : C_BLUE;
    lv_obj_t* chip = ui_box(row, 0, 0, LV_SIZE_CONTENT, 28);
    lv_obj_set_style_radius(chip, 14, 0);
    lv_obj_set_style_bg_color(chip, rc, 0);
    lv_obj_set_style_bg_opa(chip, LV_OPA_20, 0);
    lv_obj_set_style_pad_hor(chip, 12, 0);
    lv_obj_t* cl = ui_label(chip, B14, rc, r.result ? ICO_PRIORITY " FAILED" : ICO_CHECK " FINISHED");
    lv_obj_align(cl, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_align(chip, LV_ALIGN_RIGHT_MID, -14, 0);
  }
  f.close();
}

// =====================================================================
//  Settings
// =====================================================================
static const char* const TZ_NAMES =
  "Central Europe (Berlin, Paris)\nUK, Ireland, Portugal\nEastern Europe (Helsinki, Athens)\nMoscow\n"
  "UTC\nUS Eastern (New York)\nUS Central (Chicago)\nUS Mountain (Denver)\nUS Pacific (Los Angeles)\n"
  "India\nChina, Singapore\nJapan, Korea\nAustralia East (Sydney)";
static const char* const TZ_VALUES[] = {
  "CET-1CEST,M3.5.0,M10.5.0/3", "GMT0BST,M3.5.0/1,M10.5.0", "EET-2EEST,M3.5.0/3,M10.5.0/4", "MSK-3",
  "UTC0", "EST5EDT,M3.2.0,M11.1.0", "CST6CDT,M3.2.0,M11.1.0", "MST7MDT,M3.2.0,M11.1.0", "PST8PDT,M3.2.0,M11.1.0",
  "IST-5:30", "CST-8", "JST-9", "AEST-10AEDT,M10.1.0,M4.1.0/3",
};
static const uint8_t SAVER_MIN[] = { 0, 1, 2, 5, 10, 30 };

static lv_obj_t* section(lv_obj_t* list, const char* icon, const char* title) {
  lv_obj_t* p = lv_obj_create(list);
  lv_obj_remove_style_all(p);
  lv_obj_set_size(p, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_set_style_bg_color(p, C_CARD, 0);
  lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(p, 12, 0);
  lv_obj_set_style_pad_all(p, 14, 0);
  lv_obj_set_style_pad_row(p, 10, 0);
  lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
  lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
  char t[64];
  snprintf(t, sizeof(t), "%s  %s", icon, title);
  ui_label(p, B18, C_TEXT, t);
  return p;
}

static lv_obj_t* row(lv_obj_t* parent, int h) {
  lv_obj_t* r = ui_box(parent, 0, 0, 10, h);
  lv_obj_set_width(r, lv_pct(100));
  return r;
}

static lv_obj_t* dropdown(lv_obj_t* parent, const char* opts, int sel, int w) {
  lv_obj_t* d = lv_dropdown_create(parent);
  lv_dropdown_set_options(d, opts);
  lv_dropdown_set_selected(d, sel);
  lv_dropdown_set_symbol(d, ICO_EXPAND_MORE);
  lv_obj_set_size(d, w, 40);
  lv_obj_set_style_text_font(d, F14, 0);
  lv_obj_set_style_text_color(d, C_TEXT, 0);
  lv_obj_set_style_bg_color(d, C_CARD2, 0);
  lv_obj_set_style_border_color(d, C_BORDER, 0);
  lv_obj_set_style_radius(d, 10, 0);
  lv_obj_set_style_pad_ver(d, 11, 0);
  lv_obj_t* l = lv_dropdown_get_list(d);
  lv_obj_set_style_text_font(l, F14, 0);
  lv_obj_set_style_bg_color(l, C_CARD2, 0);
  lv_obj_set_style_text_color(l, C_TEXT, 0);
  lv_obj_set_style_border_color(l, C_BORDER, 0);
  lv_obj_set_style_bg_color(l, C_GREEN, LV_PART_SELECTED | LV_STATE_CHECKED);
  lv_obj_set_style_max_height(l, 260, 0);
  return d;
}

static void wifiChange(lv_event_t*) { setup_wifi_open(false); }
static void addPrinter(lv_event_t*) { setup_add_printer_open(); }
static void editPrinter(lv_event_t* e) { setup_printer_form((int)(intptr_t)lv_event_get_user_data(e), nullptr); }
static void removeConfirmed(void* u) {
  printers_remove((uint8_t)(intptr_t)u, "Settings > Remove (confirmed)");
  ui_rebuild_printers();
  ui_toast("Printer removed");
}
static void removePrinter(lv_event_t* e) {
  int s = (int)(intptr_t)lv_event_get_user_data(e);
  char t[96];
  snprintf(t, sizeof(t), "%s will be removed from this display.", g_snapCfg[s].name);
  ui_confirm("Remove printer?", t, "Remove", C_RED, removeConfirmed, (void*)(intptr_t)s);
}
static void tzChanged(lv_event_t* e) {
  int i = lv_dropdown_get_selected((lv_obj_t*)lv_event_get_target(e));
  strlcpy(g_set.tz, TZ_VALUES[i], sizeof(g_set.tz));
  setenv("TZ", g_set.tz, 1);
  tzset();
  storage_save_settings();
}
static void saverChanged(lv_event_t* e) {
  g_set.saverMin = SAVER_MIN[lv_dropdown_get_selected((lv_obj_t*)lv_event_get_target(e))];
  storage_save_settings();
}
static void saverOffChanged(lv_event_t* e) {
  g_set.saverOff = lv_dropdown_get_selected((lv_obj_t*)lv_event_get_target(e)) ? 1 : 0;
  storage_save_settings();
}
static void restartCb(lv_event_t*) { ESP.restart(); }

static const uint8_t BRIGHT[] = { 100, 85, 70, 55, 40 };
static void brightChanged(lv_event_t* e) {
  g_set.bright = BRIGHT[lv_dropdown_get_selected((lv_obj_t*)lv_event_get_target(e))];
  storage_save_settings();
}
static void nightModeChanged(lv_event_t* e) {
  g_set.nightMode = lv_dropdown_get_selected((lv_obj_t*)lv_event_get_target(e));
  storage_save_settings();
}
static void nightFromChanged(lv_event_t* e) {
  g_set.nightFrom = lv_dropdown_get_selected((lv_obj_t*)lv_event_get_target(e));
  storage_save_settings();
}
static void nightToChanged(lv_event_t* e) {
  g_set.nightTo = lv_dropdown_get_selected((lv_obj_t*)lv_event_get_target(e));
  storage_save_settings();
}
static void saverBgChanged(lv_event_t* e) {
  lv_obj_t* dd = (lv_obj_t*)lv_event_get_target(e);
  int i = lv_dropdown_get_selected(dd);
  if (i == 0) g_set.saverBg[0] = 0;
  else if (i == 1) strlcpy(g_set.saverBg, "*", sizeof(g_set.saverBg));
  else lv_dropdown_get_selected_str(dd, g_set.saverBg, sizeof(g_set.saverBg));
  storage_save_settings();
}

// look: the colors are set when the UI is built, so the display restarts
static uint8_t pendingTheme;
static void themeConfirmed(void*) {
  g_set.theme = pendingTheme;
  storage_save_settings();
  delay(100);
  ESP.restart();
}
static void themeCancel(void*) { ui_show_tab(TAB_SETTINGS); }
static void themeChanged(lv_event_t* e) {
  pendingTheme = lv_dropdown_get_selected((lv_obj_t*)lv_event_get_target(e));
  if (pendingTheme == g_set.theme) return;
  char t[96];
  snprintf(t, sizeof(t), "The display restarts with the look \"%s\".", theme_name(pendingTheme));
  ui_confirm2("Change look?", t, "Restart", C_GREEN, themeConfirmed, themeCancel, nullptr);
}

// backup / restore (SD card)
static void backupCb(lv_event_t*) {
  ui_toast(backup_write() ? "Backup saved on the SD card" : "Backup failed");
  ui_show_tab(TAB_SETTINGS);
}
static void restoreConfirmed(void*) {
  if (backup_restore()) {
    ui_toast("Restored - restarting...");
    lv_refr_now(nullptr);
    delay(800);
    ESP.restart();
  } else {
    ui_toast("No usable backup on the SD card");
  }
}
static void restoreCb(lv_event_t*) {
  ui_confirm("Restore from SD card?",
             "Printers and settings are replaced by the backup on the SD card. The display restarts.",
             "Restore", C_ORANGE, restoreConfirmed, nullptr);
}

// test mode: switch -> confirm -> save the flag and restart
static void demoConfirmed(void* on) {
  storage_set_demo(on != nullptr);
  delay(100);
  ESP.restart();
}
static void demoSwitch(lv_event_t* e) {
  lv_obj_t* sw = (lv_obj_t*)lv_event_get_target(e);
  bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
  if (on == g_demo) return;
  if (on) lv_obj_remove_state(sw, LV_STATE_CHECKED);   // stays off unless confirmed
  else lv_obj_add_state(sw, LV_STATE_CHECKED);
  ui_confirm(on ? "Start test mode?" : "End test mode?",
             on ? "The display restarts and shows 8 sample printers. Your settings and printers are kept."
                : "The display restarts and connects to your printers again.",
             "Restart", C_ORANGE, demoConfirmed, on ? (void*)1 : nullptr);
}


// dashboard name: small sheet with keyboard
static lv_obj_t *nameOv = nullptr, *nameTa = nullptr;
static void nameOvDeleted(lv_event_t*) { nameOv = nullptr; nameTa = nullptr; }
static void nameSave(lv_event_t*) {
  const char* t = lv_textarea_get_text(nameTa);
  strlcpy(g_set.appName, t[0] ? t : DEFAULT_APP_NAME, sizeof(g_set.appName));
  storage_save_settings();
  ui_overlay_close(nameOv);
  ui_rebuild_printers();
  ui_toast("Name saved");
}
static void nameEdit(lv_event_t*) { settings_name_edit(); }
void settings_name_edit() {
  if (nameOv) return;
  nameOv = ui_overlay("Dashboard name", true);
  lv_obj_add_event_cb(nameOv, nameOvDeleted, LV_EVENT_DELETE, nullptr);
  lv_obj_t* b = ui_overlay_body(nameOv);
  nameTa = ui_textarea(b, "e.g. My Print Farm", false);
  lv_textarea_set_max_length(nameTa, sizeof(g_set.appName) - 1);
  lv_textarea_set_text(nameTa, g_set.appName);
  lv_obj_set_pos(nameTa, 24, 20);
  lv_obj_set_width(nameTa, SCREEN_W - 48 - 140);
  ui_textarea_autocap(nameTa);
  ui_focus(nameTa);
  lv_obj_t* save = ui_button(b, ICO_CHECK " Save", C_GREEN, true);
  lv_obj_set_pos(save, SCREEN_W - 24 - 124, 22);
  lv_obj_set_width(save, 124);
  lv_obj_add_event_cb(save, nameSave, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* kb = ui_keyboard(b, nameTa);
  lv_obj_add_event_cb(kb, nameSave, LV_EVENT_READY, nullptr);
}

// Bambuddy (camera.cpp): address and API key
static lv_obj_t *bbOv = nullptr, *bbAddrTa, *bbKeyTa, *bbMsg, *bbKb;
static void bbFocus(lv_event_t* e) { ui_keyboard_attach(bbKb, (lv_obj_t*)lv_event_get_target(e)); }
static void bbSave(lv_event_t*) {
  const char* t = lv_textarea_get_text(bbAddrTa);
  char addr[sizeof(g_set.bbAddr)] = "";
  if (t[0] && !bambuddy_address(t, addr, sizeof(addr))) {
    lv_label_set_text(bbMsg, strcasestr(t, "https:") ? "https is not possible here. Use the address in your network, e.g. 192.168.1.20"
                                                     : "Please enter an address, e.g. 192.168.1.20");
    lv_obj_set_style_text_color(bbMsg, C_RED, 0);
    return;
  }
  LOCK();
  strlcpy(g_set.bbAddr, addr, sizeof(g_set.bbAddr));
  strlcpy(g_set.bbKey, addr[0] ? lv_textarea_get_text(bbKeyTa) : "", sizeof(g_set.bbKey));
  UNLOCK();
  storage_save_settings();
  ui_overlay_close(bbOv);
  ui_show_tab(TAB_SETTINGS);
  ui_toast(addr[0] ? "Bambuddy saved" : "Bambuddy removed");
}
static lv_obj_t* bbField(lv_obj_t* b, int x, int w, const char* cap, const char* ph, const char* val, size_t max) {
  lv_obj_set_pos(ui_label(b, F12, C_DIM, cap), x, 4);
  lv_obj_t* ta = ui_textarea(b, ph, false);
  lv_obj_set_pos(ta, x, 22);
  lv_obj_set_width(ta, w);
  lv_textarea_set_max_length(ta, max - 1);
  lv_textarea_set_text(ta, val);
  lv_obj_add_event_cb(ta, bbFocus, LV_EVENT_FOCUSED, nullptr);
  return ta;
}
static void bbEdit(lv_event_t*) {
  if (bbOv) return;
  bbOv = ui_overlay("Camera over Bambuddy", true);
  lv_obj_add_event_cb(bbOv, [](lv_event_t*) { bbOv = nullptr; }, LV_EVENT_DELETE, nullptr);
  lv_obj_t* b = ui_overlay_body(bbOv);
  const int w = (SCREEN_W - 48 - 16) / 2;
  bbKb = ui_keyboard(b, nullptr);
  lv_obj_add_event_cb(bbKb, bbSave, LV_EVENT_READY, nullptr);
  bbAddrTa = bbField(b, 24, w, "ADDRESS", "e.g. 192.168.1.20", g_set.bbAddr, sizeof(g_set.bbAddr));
  bbKeyTa = bbField(b, 24 + w + 16, w, "API KEY", "only if Bambuddy has a login", g_set.bbKey, sizeof(g_set.bbKey));
  bbMsg = ui_label(b, F12, C_DIM, "The address you open Bambuddy with, without https (port 8000 can be left out). Your printers are found by their serial number. "
                                  "API key: Bambuddy > Settings > API keys (read only is enough).");
  lv_obj_set_pos(bbMsg, 24, 78);
  lv_obj_set_width(bbMsg, SCREEN_W - 48 - 140);
  lv_label_set_long_mode(bbMsg, LV_LABEL_LONG_WRAP);
  lv_obj_t* save = ui_button(b, ICO_CHECK " Save", C_GREEN, true);
  lv_obj_set_pos(save, SCREEN_W - 24 - 124, 76);
  lv_obj_set_width(save, 124);
  lv_obj_add_event_cb(save, bbSave, LV_EVENT_CLICKED, nullptr);
  ui_focus(bbAddrTa);
}

void page_settings_build(lv_obj_t* parent) {
  lv_obj_t* list = lv_obj_create(parent);
  lv_obj_remove_style_all(list);
  lv_obj_set_size(list, CONTENT_W - 24, LV_SIZE_CONTENT);
  lv_obj_set_pos(list, 12, 4);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(list, 10, 0);
  lv_obj_remove_flag(list, LV_OBJ_FLAG_SCROLLABLE);
  char b[128];

  // ---- WiFi ----
  lv_obj_t* s = section(list, ICO_WIFI, "WiFi");
  lv_obj_t* r = row(s, 40);
  if (WiFi.status() == WL_CONNECTED)
    snprintf(b, sizeof(b), "Connected to %s   \xC2\xB7   %s   \xC2\xB7   %d dBm", g_set.ssid, WiFi.localIP().toString().c_str(),
             (int)WiFi.RSSI());
  else
    snprintf(b, sizeof(b), "Not connected (%s)", g_set.ssid[0] ? g_set.ssid : "no network set");
  lv_obj_t* l = ui_label(r, F14, C_DIM, b);
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t* btn = ui_button(r, "Change", C_GREEN, false);
  lv_obj_align(btn, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_event_cb(btn, wifiChange, LV_EVENT_CLICKED, nullptr);

  // ---- Printers ----
  s = section(list, ICO_PRINT, "Printers");
  for (uint8_t p = 0; p < g_orderCount; p++) {
    uint8_t slot = g_order[p];
    r = row(s, 48);
    lv_obj_t* n = ui_label(r, B16, C_TEXT, g_snapCfg[slot].name);
    lv_obj_set_pos(n, 0, 2);
    char mt[48];
    brandModelText(printer_brand(slot), g_snapCfg[slot].model, mt, sizeof(mt));
    snprintf(b, sizeof(b), "%s   \xC2\xB7   %s   \xC2\xB7   %s", mt, g_snapCfg[slot].ip, ui_state_text(slot));
    lv_obj_t* d = ui_label(r, F12, C_DIM, b);
    lv_obj_set_pos(d, 0, 26);
    lv_obj_t* del = ui_button(r, ICO_DELETE, C_RED, false);
    lv_obj_align(del, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(del, removePrinter, LV_EVENT_CLICKED, (void*)(intptr_t)slot);
    lv_obj_t* ed = ui_button(r, ICO_EDIT "  Edit", C_TEXT, false);
    lv_obj_align(ed, LV_ALIGN_RIGHT_MID, -70, 0);
    lv_obj_add_event_cb(ed, editPrinter, LV_EVENT_CLICKED, (void*)(intptr_t)slot);
  }
  r = row(s, 40);
  btn = ui_button(r, ICO_ADD "  Add Printer", C_GREEN, false);
  lv_obj_align(btn, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_add_event_cb(btn, addPrinter, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* hint = ui_label(r, F12, C_FAINT, "Hold the " "\xE2\xA0\xBF" " dots on a card to reorder");
  lv_label_set_text(hint, "Tip: hold the 6 dots on a printer card and drag it to reorder.");
  lv_obj_align(hint, LV_ALIGN_RIGHT_MID, 0, 0);

  // ---- Camera ----
  s = section(list, ICO_CAMERA, "Camera");
  r = row(s, 44);
  if (g_set.bbAddr[0]) snprintf(b, sizeof(b), "Bambuddy:  %s", g_set.bbAddr);
  else strlcpy(b, "Bambu Lab X1, H2 and P2S: the live camera needs Bambuddy,\na free program on a computer in your network.", sizeof(b));
  l = ui_label(r, F14, C_DIM, b);
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
  btn = ui_button(r, g_set.bbAddr[0] ? ICO_EDIT " Change" : ICO_ADD " Set up", g_set.bbAddr[0] ? C_TEXT : C_GREEN, false);
  lv_obj_align(btn, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_event_cb(btn, bbEdit, LV_EVENT_CLICKED, nullptr);

  // ---- Display ----
  s = section(list, ICO_SCHEDULE, "Display & Time");
  r = row(s, 44);
  snprintf(b, sizeof(b), "Dashboard name:  %s", g_set.appName);
  l = ui_label(r, F14, C_DIM, b);
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
  btn = ui_button(r, ICO_EDIT " Change", C_TEXT, false);
  lv_obj_align(btn, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_event_cb(btn, nameEdit, LV_EVENT_CLICKED, nullptr);
  r = row(s, 44);
  l = ui_label(r, F14, C_DIM, "Screensaver when no print is running");
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
  int sel = 0;
  for (int i = 0; i < 6; i++) if (SAVER_MIN[i] == g_set.saverMin) sel = i;
  lv_obj_t* dd = dropdown(r, "Off\nAfter 1 minute\nAfter 2 minutes\nAfter 5 minutes\nAfter 10 minutes\nAfter 30 minutes", sel, 260);
  lv_obj_align(dd, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_event_cb(dd, saverChanged, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_t* pv = ui_button(r, ICO_VISIBILITY " Preview", C_TEXT, false);
  lv_obj_align(pv, LV_ALIGN_RIGHT_MID, -270, 0);
  lv_obj_add_event_cb(pv, [](lv_event_t*) { saver_preview(); }, LV_EVENT_CLICKED, nullptr);
  r = row(s, 44);
  l = ui_label(r, F14, C_DIM, "Screensaver shows");
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
  dd = dropdown(r, "Clock and printers\nNothing - screen off (tap to wake)", g_set.saverOff ? 1 : 0, 340);
  lv_obj_align(dd, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_event_cb(dd, saverOffChanged, LV_EVENT_VALUE_CHANGED, nullptr);
  r = row(s, 44);
  l = ui_label(r, F14, C_DIM, "Time zone");
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
  sel = 0;
  for (int i = 0; i < (int)(sizeof(TZ_VALUES) / sizeof(TZ_VALUES[0])); i++)
    if (!strcmp(TZ_VALUES[i], g_set.tz)) sel = i;
  dd = dropdown(r, TZ_NAMES, sel, 340);
  lv_obj_align(dd, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_event_cb(dd, tzChanged, LV_EVENT_VALUE_CHANGED, nullptr);

  // look
  r = row(s, 44);
  l = ui_label(r, F14, C_DIM, "Look");
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
  {
    char opts[96] = "";
    for (uint8_t i = 0; i < THEME_COUNT; i++) {
      if (i) strlcat(opts, "\n", sizeof(opts));
      strlcat(opts, theme_name(i), sizeof(opts));
    }
    dd = dropdown(r, opts, g_set.theme < THEME_COUNT ? g_set.theme : 0, 260);
  }
  lv_obj_align(dd, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_event_cb(dd, themeChanged, LV_EVENT_VALUE_CHANGED, nullptr);

  // brightness
  r = row(s, 44);
  l = ui_label(r, F14, C_DIM, "Brightness");
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
  sel = 0;
  for (int i = 0; i < 5; i++) if (BRIGHT[i] == g_set.bright) sel = i;
  dd = dropdown(r, "100 %\n85 %\n70 %\n55 %\n40 %", sel, 260);
  lv_obj_align(dd, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_event_cb(dd, brightChanged, LV_EVENT_VALUE_CHANGED, nullptr);

  // night mode
  r = row(s, 44);
  l = ui_label(r, F14, C_DIM, "Night mode");
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
  dd = dropdown(r, "Off\nDarker\nScreen off (tap to wake)", g_set.nightMode <= 2 ? g_set.nightMode : 0, 250);
  lv_obj_align(dd, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_event_cb(dd, nightModeChanged, LV_EVENT_VALUE_CHANGED, nullptr);
  static char hours[24 * 6];
  if (!hours[0]) {
    for (int h = 0; h < 24; h++) {
      char t[8];
      snprintf(t, sizeof(t), h ? "\n%02d:00" : "%02d:00", h);
      strlcat(hours, t, sizeof(hours));
    }
  }
  lv_obj_t* hTo = dropdown(r, hours, g_set.nightTo % 24, 110);
  lv_obj_align(hTo, LV_ALIGN_RIGHT_MID, -262, 0);
  lv_obj_add_event_cb(hTo, nightToChanged, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_t* hFrom = dropdown(r, hours, g_set.nightFrom % 24, 110);
  lv_obj_align(hFrom, LV_ALIGN_RIGHT_MID, -400, 0);
  lv_obj_add_event_cb(hFrom, nightFromChanged, LV_EVENT_VALUE_CHANGED, nullptr);
  l = ui_label(r, F14, C_DIM, "to");
  lv_obj_align(l, LV_ALIGN_RIGHT_MID, -378, 0);

  // ---- SD card ----
  s = section(list, ICO_SD, "SD card");
  if (!sd_ok()) {
    r = row(s, 40);
    l = ui_label(r, F14, C_DIM, "No SD card found. With a card (FAT32): own screensaver backgrounds,\n"
                                "preview images kept over restarts and a backup of printers and settings.");
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_height(r, 48);
  } else {
    r = row(s, 44);
    char inf[128];
    sd_info(inf, sizeof(inf));
    l = ui_label(r, F14, C_DIM, inf);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    btn = ui_button(r, ICO_DELETE " Clear previews", C_TEXT, false);
    lv_obj_align(btn, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(btn, [](lv_event_t*) {
      char t[48];
      snprintf(t, sizeof(t), "%d preview images deleted", sd_clear_cache());
      ui_toast(t);
      ui_show_tab(TAB_SETTINGS);
    }, LV_EVENT_CLICKED, nullptr);
    r = row(s, 44);
    l = ui_label(r, F14, C_DIM, "Screensaver background (JPG files in /backgrounds)");
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    static char names[16][40];
    int nb = sd_list_backgrounds(names, 16);
    static char opts[16 * 42 + 32];
    strlcpy(opts, "Standard\nRandom", sizeof(opts));
    sel = !strcmp(g_set.saverBg, "*") ? 1 : 0;
    for (int i = 0; i < nb; i++) {
      strlcat(opts, "\n", sizeof(opts));
      strlcat(opts, names[i], sizeof(opts));
      if (!strcmp(g_set.saverBg, names[i])) sel = i + 2;
    }
    dd = dropdown(r, opts, sel, 260);
    lv_obj_align(dd, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(dd, saverBgChanged, LV_EVENT_VALUE_CHANGED, nullptr);
    r = row(s, 56);
    char info[180];
    backup_info(info, sizeof(info));
    l = ui_label(r, F12, C_DIM, info);
    lv_obj_set_width(l, 450);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    btn = ui_button(r, ICO_RESTART " Restore", C_TEXT, false);
    lv_obj_align(btn, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(btn, restoreCb, LV_EVENT_CLICKED, nullptr);
    btn = ui_button(r, ICO_SD " Back up now", C_TEXT, false);
    lv_obj_align(btn, LV_ALIGN_RIGHT_MID, -140, 0);
    lv_obj_add_event_cb(btn, backupCb, LV_EVENT_CLICKED, nullptr);
  }

  // ---- Test mode ----
  s = section(list, ICO_INFO, "Test mode");
  r = row(s, 56);
  l = ui_label(r, F14, C_DIM,
               g_demo ? "Test mode is ON: 8 sample printers step through every status.\nWiFi and your printers are paused."
                      : "Shows 8 sample printers that step through every status.\nWiFi and your printers are paused while it is on.");
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t* sw = lv_switch_create(r);
  lv_obj_set_size(sw, 64, 34);
  lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_set_style_bg_color(sw, C_PANEL2, 0);
  lv_obj_set_style_bg_color(sw, C_ORANGE, LV_PART_INDICATOR | LV_STATE_CHECKED);
  if (g_demo) lv_obj_add_state(sw, LV_STATE_CHECKED);
  lv_obj_add_event_cb(sw, demoSwitch, LV_EVENT_VALUE_CHANGED, nullptr);

  // ---- Firmware ----
  s = section(list, ICO_UPDATE, "Firmware");
  r = row(s, 60);
  snprintf(b, sizeof(b), "Version " FW_VERSION "\nUpdate over WiFi: Arduino IDE > Tools > Port > \"" OTA_HOSTNAME "\"");
  l = ui_label(r, F14, C_DIM, b);
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
  btn = ui_button(r, ICO_RESTART " Restart", C_TEXT, false);
  lv_obj_align(btn, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_event_cb(btn, restartCb, LV_EVENT_CLICKED, nullptr);
}
