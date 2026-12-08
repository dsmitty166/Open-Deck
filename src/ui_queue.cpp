// Queue of one printer: what Bambuddy (bambuddy.cpp) prints next on it, below the print that is
// running now. Opened from the card, the card's menu or the detail page. Only to look at; the
// queue is changed in Bambuddy.
#include "ui.h"

#define ROW_W (CONTENT_W - 24)

static lv_obj_t   *page = nullptr, *sumLbl, *list, *nowName, *nowSub, *nowChip;
static int8_t     qSlot = -1;
static QueueItem* shown = nullptr;       // what the list shows now
static int        shownTotal;
static bool       shownJob;

void queue_close() {
  if (!page) return;
  lv_obj_delete(page);
  page = nullptr;
  free(shown);
  shown = nullptr;
  qSlot = -1;
}

// one line, "..." when it is too long
static lv_obj_t* line(lv_obj_t* parent, const lv_font_t* f, lv_color_t col, int x, int y, int w) {
  lv_obj_t* l = ui_label(parent, f, col, "");
  lv_obj_set_pos(l, x, y);
  lv_obj_set_size(l, w, lv_font_get_line_height(f));
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  return l;
}

// row: number or icon, name, line below; returns the row
static lv_obj_t* row(const char* mark, lv_color_t col, int h, lv_obj_t** name, lv_obj_t** sub, int subX) {
  lv_obj_t* r = ui_panel(list, 0, 0, ROW_W, h);
  lv_obj_t* box = ui_box(r, 0, 0, 60, 66);
  lv_obj_t* m = ui_label(box, B20, col, mark);
  lv_obj_center(m);
  *name = line(r, B16, C_TEXT, 60, 12, ROW_W - 60 - 190);
  *sub = line(r, F14, C_DIM, subX, 37, ROW_W - subX - 190);
  return r;
}

static lv_obj_t* chip(lv_obj_t* r, const char* text, lv_color_t col) {
  lv_obj_t* c = ui_box(r, 0, 0, LV_SIZE_CONTENT, 28);
  lv_obj_set_style_radius(c, 14, 0);
  lv_obj_set_style_bg_color(c, col, 0);
  lv_obj_set_style_bg_opa(c, LV_OPA_20, 0);
  lv_obj_set_style_pad_hor(c, 12, 0);
  lv_obj_t* l = ui_label(c, B14, col, text);
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_align(c, LV_ALIGN_TOP_RIGHT, -14, 19);
  return l;
}

static void addPart(char* out, size_t n, const char* part) {
  if (out[0]) strlcat(out, "   \xC2\xB7   ", n);
  strlcat(out, part, n);
}

static void itemRow(int i, const QueueItem& q, bool next) {
  char b[160] = "", t[32];
  snprintf(t, sizeof(t), "%d", i + 1);
  const int x = 60 + q.colorCount * 18 + (q.colorCount ? 4 : 0);   // the line below the name starts with the colors
  lv_obj_t *name, *sub;
  lv_obj_t* r = row(t, next ? C_GREEN : C_DIM, q.why[0] ? 84 : 66, &name, &sub, x);
  lv_label_set_text(name, q.name);
  for (uint8_t k = 0; k < q.colorCount; k++) {
    lv_obj_t* d = ui_box(r, 60 + k * 18, 38, TW(14), 14);
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(d, lv_color_hex(q.colors[k]), 0);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(d, C_FAINT, 0);
    lv_obj_set_style_border_width(d, 1, 0);
  }
  if (q.type[0]) addPart(b, sizeof(b), q.type);
  if (q.minutes >= 0) { ui_fmt_duration(q.minutes, t, sizeof(t)); addPart(b, sizeof(b), t); }
  if (q.grams) { snprintf(t, sizeof(t), "%u g", q.grams); addPart(b, sizeof(b), t); }
  if (q.plate) { snprintf(t, sizeof(t), "Plate %u", q.plate); addPart(b, sizeof(b), t); }
  if (q.any[0]) addPart(b, sizeof(b), q.any);
  lv_label_set_text(sub, b);
  if (q.why[0]) lv_label_set_text(line(r, F14, C_YELLOW, 60, 58, ROW_W - 74), q.why);

  time_t at = q.at, now = time(nullptr);
  if (q.manual) chip(r, "MANUAL START", C_YELLOW);
  else if (at > now) {
    struct tm a, n;
    localtime_r(&at, &a);
    localtime_r(&now, &n);
    bool today = a.tm_yday == n.tm_yday && a.tm_year == n.tm_year;
    strftime(b, sizeof(b), today ? "Today %H:%M" : "%d.%m. %H:%M", &a);
    chip(r, b, C_BLUE);
  } else if (next) chip(r, "NEXT", C_GREEN);
}

static void build(int n) {
  int y = lv_obj_get_scroll_y(list);
  lv_obj_clean(list);
  nowName = nullptr;
  if (shownJob) {
    lv_obj_t* r = row(ICO_PRINT, C_RUN, 66, &nowName, &nowSub, 60);
    nowChip = chip(r, "", C_RUN);
  }
  int next = queue_next(shown, n);
  for (int i = 0; i < n; i++) itemRow(i, shown[i], i == next);
  char b[96] = "";
  if (shownTotal > n && n) {
    snprintf(b, sizeof(b), "and %d more", shownTotal - n);
    ui_label(list, F14, C_DIM, b);
  } else if (shownTotal <= 0) {
    lv_obj_t* l = ui_label(list, F14, C_DIM, shownTotal < 0 ? "No queue from Bambuddy at the moment." : "The queue is empty. Prints are added in Bambuddy.");
    lv_obj_set_style_pad_all(l, 12, 0);
  }

  // "3 prints · 5h 10m"; the time only when all are known
  b[0] = 0;
  if (shownTotal > 0) {
    snprintf(b, sizeof(b), shownTotal == 1 ? "%d print waiting" : "%d prints waiting", shownTotal);
    int sum = 0;
    for (int i = 0; i < n; i++) sum = sum < 0 || shown[i].minutes < 0 ? -1 : sum + shown[i].minutes;
    if (sum >= 0 && n == shownTotal) {
      char t[24];
      ui_fmt_duration(sum, t, sizeof(t));
      addPart(b, sizeof(b), t);
    }
  }
  lv_label_set_text(sumLbl, b);
  lv_obj_update_layout(list);
  lv_obj_scroll_to_y(list, y, LV_ANIM_OFF);
}

void queue_update(uint8_t s) {
  if (!page || s != qSlot) return;
  QueueItem* q = (QueueItem*)malloc(QUEUE_MAX * sizeof(QueueItem));
  if (!q) return;
  int total;
  int n = bambuddy_queue(s, q, total);
  bool job = jobActive(ui_job(s));
  if (!shown || total != shownTotal || job != shownJob || memcmp(q, shown, n * sizeof(QueueItem))) {
    free(shown);
    shown = q;
    shownTotal = total;
    shownJob = job;
    build(n);
  } else free(q);

  if (!nowName) return;
  const PrinterState& st = g_snap[s];
  char b[96], t[40];
  ui_set_text(nowName, st.model[0] ? st.model : "Unnamed");
  snprintf(b, sizeof(b), "%d%%", st.percent);
  if (st.remainingMin >= 0) {
    ui_fmt_duration(st.remainingMin, t, sizeof(t));
    strlcat(t, " left", sizeof(t));
    addPart(b, sizeof(b), t);
    time_t fin = time(nullptr) + (time_t)st.remainingMin * 60;
    if (fin > 1700000000) {
      struct tm f;
      localtime_r(&fin, &f);
      strftime(t, sizeof(t), "Done at %H:%M", &f);
      addPart(b, sizeof(b), t);
    }
  }
  ui_set_text(nowSub, b);
  ui_set_text(nowChip, ui_state_text(s));
  lv_obj_set_style_text_color(nowChip, ui_state_color(s), 0);
  lv_obj_set_style_bg_color(lv_obj_get_parent(nowChip), ui_state_color(s), 0);
}

void queue_open(uint8_t s) {
  queue_close();
  qSlot = s;
  page = ui_box(lv_screen_active(), CONTENT_X, CONTENT_Y, CONTENT_W, CONTENT_H);
  lv_obj_add_flag(page, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(page, C_BG, 0);
  lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
  lv_obj_t* back = ui_icon_button(page, ICO_ARROW_BACK, I28, C_TEXT);
  lv_obj_set_pos(back, 12, 4);
  lv_obj_set_size(back, 48, 48);
  lv_obj_set_style_bg_color(back, C_PANEL2, 0);
  lv_obj_set_style_bg_opa(back, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(back, 24, 0);
  lv_obj_add_event_cb(back, [](lv_event_t*) { queue_close(); }, LV_EVENT_CLICKED, nullptr);
  char b[48];
  snprintf(b, sizeof(b), "Queue of %s", g_snapCfg[s].name);
  lv_obj_t* t = ui_label(page, B20, C_TEXT, b);
  lv_obj_align(t, LV_ALIGN_TOP_LEFT, 74, 16);
  sumLbl = ui_label(page, F14, C_DIM, "");
  lv_obj_align(sumLbl, LV_ALIGN_TOP_RIGHT, -16, 20);
  list = lv_obj_create(page);
  lv_obj_remove_style_all(list);
  lv_obj_set_pos(list, 12, 60);
  lv_obj_set_size(list, ROW_W, CONTENT_H - 60);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(list, 8, 0);
  lv_obj_set_style_pad_bottom(list, 12, 0);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
  bambuddy_queue_ask(s);
  queue_update(s);
}
