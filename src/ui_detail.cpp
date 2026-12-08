// Detail page of one printer, laid out like the printer's own home screen:
// image + progress/controls on the left, light + values column in the middle,
// model, speed and fans on the right. Plus the card's "more" menu and the commands.
#include "ui.h"
#include "printer_art.h"

static lv_obj_t* det = nullptr;
static int8_t    detSlot = -1;
static uint32_t  detSquaresSig = 1;
static const void* detImgSrc = nullptr;

// ---------------------------------------------------------------------
//  Live camera over the image tile (camera.cpp). A tap on the picture or the corner button
//  switches to full screen and back, X closes it.
// ---------------------------------------------------------------------
#define TILE_W 300
#define TILE_H 262
static lv_obj_t *camBtn = nullptr, *camTile = nullptr;   // on the detail page
static lv_obj_t *camBox = nullptr, *camImg = nullptr, *camMsgLbl = nullptr, *camSpin = nullptr, *camTag = nullptr,
                *camFullBtn = nullptr;
static lv_timer_t* camTimer = nullptr;
static lv_image_dsc_t camDsc;
static CamState camShown;
static uint32_t camAt;       // millis() of the newest picture
static bool camFull = false;
#define CAM_STALE_MS 5000    // no new picture for so long: not "LIVE" any more

static void camClose() {
  if (!camBox) return;
  camera_stop();
  lv_timer_delete(camTimer);
  camTimer = nullptr;
  lv_obj_delete(camBox);
  camBox = camImg = camMsgLbl = camSpin = camTag = camFullBtn = nullptr;
  free((void*)camDsc.data);
  memset(&camDsc, 0, sizeof(camDsc));
}

// Pictures come in the size of the view. Right after switching the view (or when memory is
// short) the picture still has another size: stretch it until the next one arrives.
static void camFit() {
  if (!camImg) return;
  int kw = (camFull ? SCREEN_W : TILE_W) * LV_SCALE_NONE / camDsc.header.w;
  int kh = (camFull ? SCREEN_H : TILE_H) * LV_SCALE_NONE / camDsc.header.h;
  lv_image_set_scale(camImg, min(kw, kh));
}

static void camSetFull(bool full) {
  camFull = full;
  lv_obj_set_parent(camBox, full ? lv_layer_top() : camTile);
  const int w = full ? SCREEN_W : TILE_W, h = full ? SCREEN_H : TILE_H;
  lv_obj_set_size(camBox, w, h);
  lv_obj_set_style_radius(camBox, full ? 0 : 12, 0);
  lv_label_set_text(lv_obj_get_child(camFullBtn, 0), full ? ICO_FULL_EXIT : ICO_FULLSCREEN);
  camera_resize(w, h);
  camFit();
}
static void camToggleCb(lv_event_t*) { camSetFull(!camFull); }

static void camPoll(lv_timer_t*) {
  if (saver_active() || !board_backlight_on()) { camClose(); return; }   // nobody is watching
  uint16_t* px;
  int w, h;
  char msg[64];
  CamState st = camera_poll(px, w, h, msg, sizeof(msg));
  if (px) {
    camAt = millis();
    void* old = (void*)camDsc.data;
    camDsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    camDsc.header.cf = LV_COLOR_FORMAT_RGB565;
    camDsc.header.w = w;
    camDsc.header.h = h;
    camDsc.header.stride = w * 2;
    camDsc.data_size = w * h * 2;
    camDsc.data = (const uint8_t*)px;
    if (!camImg) {
      camImg = lv_image_create(camBox);
      lv_obj_center(camImg);
      lv_obj_move_background(camImg);
    }
    lv_image_set_src(camImg, &camDsc);
    camFit();
    free(old);
  }
  if (st == CAM_LIVE && millis() - camAt > CAM_STALE_MS) st = CAM_LOST;   // stalled: the task will connect again
  if (st == camShown) return;
  camShown = st;
  if (st == CAM_LIVE || st == CAM_LOST) {
    lv_label_set_text(camTag, st == CAM_LIVE ? "LIVE" : "Reconnecting...");
    lv_obj_set_style_bg_color(camTag, st == CAM_LIVE ? C_RED : lv_color_hex(0x505050), 0);
    lv_obj_remove_flag(camTag, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(camSpin, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(camMsgLbl, LV_OBJ_FLAG_HIDDEN);
  } else if (st == CAM_FAILED) {
    lv_label_set_text_fmt(camMsgLbl, ICO_CAMERA "  %s", msg);
    lv_obj_remove_flag(camMsgLbl, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(camSpin, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(camTag, LV_OBJ_FLAG_HIDDEN);
    if (camImg) lv_obj_add_flag(camImg, LV_OBJ_FLAG_HIDDEN);
  }
}

static lv_obj_t* camButton(const char* icon, lv_align_t align, int x, int y, lv_event_cb_t cb) {
  lv_obj_t* b = ui_icon_button(camBox, icon, I28, C_TEXT);
  lv_obj_set_size(b, 44, 44);
  lv_obj_align(b, align, x, y);
  lv_obj_set_style_bg_color(b, C_STRIP, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_80, 0);
  lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
  return b;
}

static void camOpen(lv_event_t*) {
  if (detSlot < 0 || camBox) return;
  camFull = false;
  camShown = CAM_LOADING;
  camBox = ui_box(camTile, 0, 0, TILE_W, TILE_H);
  lv_obj_add_flag(camBox, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(camBox, camToggleCb, LV_EVENT_CLICKED, nullptr);
  lv_obj_set_style_bg_color(camBox, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(camBox, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(camBox, 12, 0);
  lv_obj_set_style_clip_corner(camBox, false, 0);
  camSpin = lv_spinner_create(camBox);
  lv_obj_set_size(camSpin, 40, 40);
  lv_obj_align(camSpin, LV_ALIGN_CENTER, 0, -14);
  lv_obj_remove_flag(camSpin, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_arc_width(camSpin, 4, 0);
  lv_obj_set_style_arc_width(camSpin, 4, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(camSpin, C_PANEL2, 0);
  lv_obj_set_style_arc_color(camSpin, C_GREEN, LV_PART_INDICATOR);
  camMsgLbl = ui_label(camBox, F14, C_DIM, "Loading camera...");
  lv_obj_set_width(camMsgLbl, TILE_W - 40);
  lv_label_set_long_mode(camMsgLbl, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(camMsgLbl, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(camMsgLbl, LV_ALIGN_CENTER, 0, 30);
  camTag = ui_label(camBox, S12, lv_color_white(), "");
  lv_obj_set_style_bg_opa(camTag, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(camTag, 6, 0);
  lv_obj_set_style_pad_hor(camTag, 8, 0);
  lv_obj_set_style_pad_ver(camTag, 3, 0);
  lv_obj_align(camTag, LV_ALIGN_TOP_LEFT, 12, 14);
  lv_obj_add_flag(camTag, LV_OBJ_FLAG_HIDDEN);
  camButton(ICO_CLOSE, LV_ALIGN_TOP_RIGHT, -6, 6, [](lv_event_t*) { camClose(); });
  camFullBtn = camButton(ICO_FULLSCREEN, LV_ALIGN_BOTTOM_RIGHT, -6, -6, camToggleCb);
  camera_start(detSlot, TILE_W, TILE_H);
  camTimer = lv_timer_create(camPoll, 40, nullptr);
}

static lv_obj_t *dImg, *dPh, *dJob, *dPct, *dLayer, *dRemain, *dBar, *dFinish;
static lv_obj_t *bPause, *bPauseLbl, *bStop, *bLightIco, *bLight;
static lv_obj_t *vWifi, *vNoz, *vBed, *vCham, *vSquares, *vSqBox;
static lv_obj_t *rBrand, *rModel, *rState, *spBtn[4], *fanV[3], *rMsg;
static lv_obj_t *qBtn, *qNext, *qMore;   // Bambuddy's queue

// ---------------------------------------------------------------------
//  Commands (MQTT "request" topic of the printer)
// ---------------------------------------------------------------------
static void sendPrint(uint8_t s, const char* cmd, const char* param) {
  char j[200];
  snprintf(j, sizeof(j), "{\"print\":{\"sequence_id\":\"0\",\"command\":\"%s\",\"param\":\"%s\"}}", cmd, param);
  net_command(s, j);
}
// Creality: {"method":"set","params":{"<key>":<value>}}
static void sendCreality(uint8_t s, const char* key, int value) {
  char j[96];
  snprintf(j, sizeof(j), "{\"method\":\"set\",\"params\":{\"%s\":%d}}", key, value);
  net_command(s, j);
}

static bool moonraker(uint8_t s) { return uses_moonraker(printer_brand(s), g_snapCfg[s].model); }
static bool sdcp(uint8_t s) { return printer_brand(s) == BRAND_ELEGOO && !moonraker(s); }
static bool anycubic(uint8_t s) { return printer_brand(s) == BRAND_ANYCUBIC; }

void cmd_pause_resume(uint8_t s) {
  bool paused = ui_job(s) == ST_PAUSE;
  if (anycubic(s)) anycubic_command(s, paused ? "resume" : "pause");
  else if (printer_brand(s) == BRAND_PRUSA) prusa_command(s, paused ? "resume" : "pause");
  else if (moonraker(s)) moonraker_command(s, paused ? "resume" : "pause");
  else if (sdcp(s)) elegoo_command(s, paused ? "resume" : "pause");
  else if (printer_brand(s) == BRAND_CREALITY) sendCreality(s, "pause", paused ? 0 : 1);
  else sendPrint(s, paused ? "resume" : "pause", "");
  ui_toast(paused ? "Resume sent" : "Pause sent");
}

static void stopConfirmed(void* u) {
  uint8_t s = (uint8_t)(intptr_t)u;
  if (anycubic(s)) anycubic_command(s, "stop");
  else if (printer_brand(s) == BRAND_PRUSA) prusa_command(s, "stop");
  else if (moonraker(s)) moonraker_command(s, "stop");
  else if (sdcp(s)) elegoo_command(s, "stop");
  else if (printer_brand(s) == BRAND_CREALITY) sendCreality(s, "stop", 1);
  else sendPrint(s, "stop", "");
  ui_toast("Stop sent");
}

void cmd_stop(uint8_t s) {
  char t[96];
  snprintf(t, sizeof(t), "The print on %s will be cancelled. This cannot be undone.", g_snapCfg[s].name);
  ui_confirm("Stop print?", t, "Stop", C_RED, stopConfirmed, (void*)(intptr_t)s);
}

void cmd_light(uint8_t s) {
  bool on = g_snap[s].light != 1;
  if (printer_brand(s) == BRAND_CREALITY) {
    sendCreality(s, "lightSw", on ? 1 : 0);
    ui_toast(on ? "Light on" : "Light off");
    return;
  }
  if (sdcp(s) || anycubic(s)) {
    if (anycubic(s)) anycubic_command(s, on ? "light 1" : "light 0");
    else elegoo_command(s, on ? "light 1" : "light 0");
    ui_toast(on ? "Light on" : "Light off");
    return;
  }
  char j[240];
  snprintf(j, sizeof(j),
           "{\"system\":{\"sequence_id\":\"0\",\"command\":\"ledctrl\",\"led_node\":\"chamber_light\",\"led_mode\":\"%s\","
           "\"led_on_time\":500,\"led_off_time\":500,\"loop_times\":0,\"interval_time\":0}}",
           on ? "on" : "off");
  net_command(s, j);
  ui_toast(on ? "Light on" : "Light off");
}

void cmd_speed(uint8_t s, int level) {
  static const int PCT[4] = { 50, 100, 124, 166 };   // same steps as Bambu
  if (printer_brand(s) == BRAND_CREALITY) {
    sendCreality(s, "setFeedratePct", PCT[constrain(level, 1, 4) - 1]);
    ui_toast("Speed changed");
    return;
  }
  if (anycubic(s)) {   // three modes: 1 silent, 2 standard, 3 sport
    char c[16];
    snprintf(c, sizeof(c), "speed %d", constrain(level, 1, 3));
    anycubic_command(s, c);
    ui_toast("Speed changed");
    return;
  }
  if (moonraker(s) || sdcp(s)) {   // Klipper: M220 S<percent>; Elegoo: PrintSpeedPct
    char c[16];
    static const int EL_PCT[4] = { 50, 100, 130, 160 };   // the Centauri Carbon's own modes
    snprintf(c, sizeof(c), "speed %d", (sdcp(s) ? EL_PCT : PCT)[constrain(level, 1, 4) - 1]);
    if (moonraker(s)) moonraker_command(s, c);
    else elegoo_command(s, c);
    ui_toast("Speed changed");
    return;
  }
  char p[4];
  snprintf(p, sizeof(p), "%d", level);
  sendPrint(s, "print_speed", p);
  ui_toast("Speed changed");
}

// Bambuddy starts the next queued print as soon as the plate is confirmed, so by default the
// display asks: with several cards side by side the wrong one is tapped easily.
static void plateConfirmed(void* u) { bambuddy_plate_clear((uint8_t)(intptr_t)u); }

void cmd_plate_clear(uint8_t s) {
  if (!ui_plate(s) || ui_plate_new(s) || g_snap[s].plate != PLATE_WAITING) return;
  if (!g_set.bbAsk) { bambuddy_plate_clear(s); return; }
  char t[200];
  snprintf(t, sizeof(t), "Is the build plate of %s empty? Bambuddy may start the next print right away%s%s", g_snapCfg[s].name,
           g_snap[s].next[0] ? ": " : ".", g_snap[s].next);
  ui_confirm("Plate cleared?", t, "Confirm", C_GREEN, plateConfirmed, (void*)(intptr_t)s);
}

// ---------------------------------------------------------------------
//  Build
// ---------------------------------------------------------------------
static void pauseCb(lv_event_t*) {   // Pause / Resume, or "Plate cleared" when nothing is printing
  if (detSlot < 0) return;
  if (ui_plate(detSlot)) cmd_plate_clear(detSlot);
  else cmd_pause_resume(detSlot);
}
static void stopCb(lv_event_t*) { if (detSlot >= 0) cmd_stop(detSlot); }
static void queueCb(lv_event_t*) {
  if (detSlot < 0) return;
  camClose();   // covered by the queue
  queue_open(detSlot);
}
static void lightCb(lv_event_t*) { if (detSlot >= 0) cmd_light(detSlot); }
static void speedCb(lv_event_t* e) {
  if (detSlot >= 0) cmd_speed(detSlot, (int)(intptr_t)lv_event_get_user_data(e));
}

static lv_obj_t* flatButton(lv_obj_t* parent, int x, int y, int w, int h) {
  lv_obj_t* b = lv_button_create(parent);
  lv_obj_remove_style_all(b);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_radius(b, 8, 0);
  lv_obj_set_style_bg_color(b, C_PRESSED, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
  return b;
}

static lv_obj_t* valueBlock(lv_obj_t* parent, int y, const char* icon, const lv_image_dsc_t* img = nullptr) {
  lv_obj_t* i;
  if (img) { i = lv_image_create(parent); lv_image_set_src(i, img); }
  else i = ui_label(parent, I28, C_DIM, icon);
  lv_obj_align(i, LV_ALIGN_TOP_MID, 0, y);
  lv_obj_t* v = ui_label(parent, B20, C_TEXT, "");
  lv_obj_align(v, LV_ALIGN_TOP_MID, 0, y + 32);
  return v;
}

void detail_open(uint8_t s) {
  detail_close();
  detSlot = s;
  detSquaresSig = 1;
  detImgSrc = (const void*)1;   // force the first image update
  det = ui_box(lv_screen_active(), CONTENT_X, CONTENT_Y, CONTENT_W, CONTENT_H);
  lv_obj_add_flag(det, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(det, C_BG, 0);
  lv_obj_set_style_bg_opa(det, LV_OPA_COVER, 0);
  ui_set_title(g_snapCfg[s].name, true);

  // ---- left: image tile ----
  lv_obj_t* tile = ui_box(det, 12, 4, TILE_W, TILE_H);
  camTile = tile;
  lv_obj_set_style_bg_color(tile, C_PANEL2, 0);
  lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(tile, 12, 0);
  dPh = ui_label(tile, I48, C_FAINT, ICO_PRINT);
  lv_obj_align(dPh, LV_ALIGN_TOP_MID, 0, 90);
  dImg = lv_image_create(tile);
  lv_image_set_inner_align(dImg, LV_IMAGE_ALIGN_CENTER);
  lv_obj_set_size(dImg, THUMB_L, THUMB_L);
  lv_obj_align(dImg, LV_ALIGN_TOP_MID, 0, 10);
  lv_obj_add_flag(dImg, LV_OBJ_FLAG_HIDDEN);
  lv_obj_t* strip = ui_box(tile, 0, 228, 300, 34);
  lv_obj_set_style_bg_color(strip, C_STRIP, 0);
  lv_obj_set_style_bg_opa(strip, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(strip, 12, 0);
  lv_obj_t* sq = ui_box(tile, 0, 228, 300, 12);
  lv_obj_set_style_bg_color(sq, C_STRIP, 0);
  lv_obj_set_style_bg_opa(sq, LV_OPA_COVER, 0);
  dJob = ui_label(tile, S14, C_TEXT, "");
  lv_obj_set_pos(dJob, 12, 236);
  lv_obj_set_width(dJob, 276);
  lv_label_set_long_mode(dJob, LV_LABEL_LONG_DOT);
  lv_obj_t* back = ui_icon_button(tile, ICO_ARROW_BACK, I28, C_TEXT);
  lv_obj_set_pos(back, 8, 8);
  lv_obj_set_size(back, 48, 48);
  lv_obj_set_style_bg_color(back, C_STRIP, 0);
  lv_obj_set_style_bg_opa(back, LV_OPA_80, 0);
  lv_obj_set_style_radius(back, 24, 0);
  lv_obj_add_event_cb(back, [](lv_event_t*) { detail_close(); }, LV_EVENT_CLICKED, nullptr);
  camBtn = ui_icon_button(tile, ICO_CAMERA, I28, C_TEXT);
  lv_obj_set_pos(camBtn, TILE_W - 56, 8);
  lv_obj_set_size(camBtn, 48, 48);
  lv_obj_set_style_bg_color(camBtn, C_STRIP, 0);
  lv_obj_set_style_bg_opa(camBtn, LV_OPA_80, 0);
  lv_obj_set_style_radius(camBtn, LV_RADIUS_CIRCLE, 0);
  lv_obj_add_event_cb(camBtn, camOpen, LV_EVENT_CLICKED, nullptr);

  // ---- left: progress + controls ----
  lv_obj_t* pp = ui_panel(det, 12, 276, 300, 148);
  dPct = ui_label(pp, B24, C_TEXT, "");
  lv_obj_set_pos(dPct, 16, 12);
  dLayer = ui_label(pp, S14, C_DIM, "");
  lv_obj_align(dLayer, LV_ALIGN_TOP_MID, 0, 18);
  dRemain = ui_label(pp, S14, C_TEXT, "");
  lv_obj_align(dRemain, LV_ALIGN_TOP_RIGHT, -16, 18);
  dBar = lv_bar_create(pp);
  lv_obj_set_pos(dBar, 16, 52);
  lv_obj_set_size(dBar, 268, 10);
  lv_bar_set_range(dBar, 0, 100);
  lv_obj_set_style_radius(dBar, 5, 0);
  lv_obj_set_style_radius(dBar, 5, LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(dBar, LV_OPA_COVER, 0);
  lv_obj_set_style_anim_duration(dBar, 0, 0);
  dFinish = ui_label(pp, F12, C_DIM, "");
  lv_obj_set_pos(dFinish, 16, 70);
  bPause = flatButton(pp, 8, 96, 138, 44);
  bPauseLbl = ui_label(bPause, S16, C_TEXT, ICO_PAUSE " Pause");
  lv_obj_center(bPauseLbl);
  lv_obj_add_event_cb(bPause, pauseCb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* div = ui_box(pp, 150, 106, 1, 24);
  lv_obj_set_style_bg_color(div, C_BORDER, 0);
  lv_obj_set_style_bg_opa(div, LV_OPA_COVER, 0);
  bStop = flatButton(pp, 154, 96, 138, 44);
  lv_obj_t* sIco = ui_label(bStop, I20, C_ORANGE, ICO_STOP);
  lv_obj_align(sIco, LV_ALIGN_CENTER, -26, 0);
  lv_obj_t* sl = ui_label(bStop, S16, C_TEXT, "Stop");
  lv_obj_align(sl, LV_ALIGN_CENTER, 12, 0);
  lv_obj_add_event_cb(bStop, stopCb, LV_EVENT_CLICKED, nullptr);

  // ---- middle: light + values ----
  bLight = lv_button_create(det);
  lv_obj_remove_style_all(bLight);
  lv_obj_set_pos(bLight, 324, 4);
  lv_obj_set_size(bLight, 100, 70);
  lv_obj_set_style_radius(bLight, 12, 0);
  lv_obj_set_style_bg_color(bLight, C_PANEL2, 0);
  lv_obj_set_style_bg_opa(bLight, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(bLight, C_PRESSED, LV_STATE_PRESSED);
  bLightIco = ui_label(bLight, I32, C_TEXT, ICO_LIGHT_OFF);
  lv_obj_center(bLightIco);
  lv_obj_add_event_cb(bLight, lightCb, LV_EVENT_CLICKED, nullptr);

  lv_obj_t* vp = ui_panel(det, 324, 84, 100, 340);
  if (ui_resin(s)) {   // resin printer: UV LED, vat (resin tank), box
    vNoz = valueBlock(vp, 14, nullptr, icon_art(ART_UV, 28, C_DIM));
    vBed = valueBlock(vp, 92, ICO_WATER);
  } else {
    vNoz = valueBlock(vp, 14, nullptr, icon_art(ART_NOZZLE, 28, C_DIM));
    vBed = valueBlock(vp, 92, nullptr, icon_art(ART_BED, 28, C_DIM));
  }
  vCham = valueBlock(vp, 170, ICO_THERMO);
  // filament colors, 3 per row; tap -> Filament page of this printer
  vSqBox = ui_box(vp, 6, 236, 88, 96);
  lv_obj_add_flag(vSqBox, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_radius(vSqBox, 8, 0);
  lv_obj_set_style_pad_all(vSqBox, 6, 0);
  lv_obj_set_style_bg_color(vSqBox, C_PRESSED, 0);
  lv_obj_set_style_bg_opa(vSqBox, LV_OPA_COVER, LV_STATE_PRESSED);
  lv_obj_add_event_cb(vSqBox, [](lv_event_t*) { if (detSlot >= 0) ui_show_filament(detSlot); }, LV_EVENT_CLICKED, nullptr);
  vSquares = nullptr;

  // ---- right: model, speed, fans, messages ----
  lv_obj_t* rp = ui_panel(det, 436, 4, CONTENT_W - 436 - 12, 420);
  vWifi = ui_label(rp, I28, C_TEXT, ICO_WIFI);   // printer WiFi: top right corner
  lv_obj_align(vWifi, LV_ALIGN_TOP_RIGHT, -16, 16);
  int rw = CONTENT_W - 436 - 12;
  rBrand = ui_label(rp, S16, C_GREEN, "");
  lv_obj_set_pos(rBrand, 18, 16);
  rModel = ui_label(rp, B28, C_TEXT, "");
  lv_obj_set_pos(rModel, 18, 38);
  lv_obj_set_width(rModel, rw - 40);
  lv_label_set_long_mode(rModel, LV_LABEL_LONG_DOT);
  rState = ui_label(rp, S14, C_DIM, "");
  lv_obj_set_pos(rState, 18, 76);

  lv_obj_t* l = ui_label(rp, F12, C_DIM, "SPEED");
  lv_obj_set_pos(l, 18, 110);
  static const char* const sp[4] = { "Silent", "Standard", "Sport", "Ludicrous" };
  int bw = (rw - 36 - 8) / 2;
  for (int i = 0; i < 4; i++) {
    lv_obj_t* b = lv_button_create(rp);
    lv_obj_remove_style_all(b);
    lv_obj_set_pos(b, 18 + (i % 2) * (bw + 8), 130 + (i / 2) * 44);
    lv_obj_set_size(b, bw, 38);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_bg_color(b, C_PANEL2, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, C_PRESSED, LV_STATE_PRESSED);
    lv_obj_t* t = ui_label(b, S14, C_TEXT, sp[i]);
    lv_obj_center(t);
    lv_obj_add_event_cb(b, speedCb, LV_EVENT_CLICKED, (void*)(intptr_t)(i + 1));
    spBtn[i] = b;
  }

  l = ui_label(rp, F12, C_DIM, "FANS");
  lv_obj_set_pos(l, 18, 224);
  static const char* const fans[3] = { "Part cooling", "Auxiliary", "Chamber" };
  for (int i = 0; i < 3; i++) {
    lv_obj_t* fi = ui_label(rp, I20, C_DIM, ICO_FAN);
    lv_obj_set_pos(fi, 18, 246 + i * 26);
    lv_obj_t* fl = ui_label(rp, F14, C_TEXT, fans[i]);
    lv_obj_set_pos(fl, 46, 247 + i * 26);
    fanV[i] = ui_label(rp, S14, C_TEXT, "");
    lv_obj_align(fanV[i], LV_ALIGN_TOP_RIGHT, -18, 247 + i * 26);
  }

  // Bambuddy's queue: the next print; tap -> the whole queue
  qBtn = flatButton(rp, 18, 326, rw - 36, 42);
  lv_obj_set_style_bg_color(qBtn, C_PANEL2, 0);
  lv_obj_set_style_bg_opa(qBtn, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(qBtn, C_PRESSED, LV_STATE_PRESSED);
  lv_obj_add_event_cb(qBtn, queueCb, LV_EVENT_CLICKED, nullptr);
  l = ui_label(qBtn, I24, C_DIM, ICO_QUEUE);
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 10, 0);
  qNext = ui_label(qBtn, S14, C_TEXT, "");
  lv_obj_set_size(qNext, rw - 36 - 44 - 70, lv_font_get_line_height(S14));   // one line, "..."
  lv_label_set_long_mode(qNext, LV_LABEL_LONG_DOT);
  lv_obj_align(qNext, LV_ALIGN_LEFT_MID, 44, 0);
  qMore = ui_label(qBtn, S14, C_DIM, "");
  l = ui_label(qBtn, I24, C_DIM, ICO_CHEVRON);
  lv_obj_align(l, LV_ALIGN_RIGHT_MID, -6, 0);

  rMsg = ui_label(rp, F12, C_DIM, "");
  lv_obj_set_x(rMsg, 18);
  lv_obj_set_width(rMsg, rw - 36);
  lv_label_set_long_mode(rMsg, LV_LABEL_LONG_WRAP);

  detail_update(s);
  detail_update_thumb(s);
}

void detail_close() {
  queue_close();
  if (!det) return;
  camClose();
  lv_obj_delete(det);
  det = nullptr;
  detSlot = -1;
  ui_set_title("Printers", false);
}

// Image tile: model preview while a job is shown, a drawing of the printer when idle,
// otherwise a placeholder symbol.

void detail_update_thumb(uint8_t s) {
  if (!det || s != detSlot) return;
  JobState j = ui_job(s);
  const void* src = nullptr;
  if (j == ST_IDLE) src = printer_pic(g_art[s], g_snapCfg[s].model, 200, printer_brand(s));
  else if (g_hasThumb[s] && j != ST_UNKNOWN) src = &g_thL[s];
  if (src != detImgSrc) {
    detImgSrc = src;
    lv_image_set_src(dImg, src);
  }
  if (src) {
    lv_obj_remove_flag(dImg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(dPh, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(dImg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(dPh, LV_OBJ_FLAG_HIDDEN);
  }
}

static void setEnabled(lv_obj_t* b, bool on) {
  if (on) lv_obj_remove_state(b, LV_STATE_DISABLED);
  else lv_obj_add_state(b, LV_STATE_DISABLED);
  lv_obj_set_style_opa(b, on ? LV_OPA_COVER : LV_OPA_40, 0);
}

static void tempText(float cur, float tgt, char* b, size_t n) {
  if (isnan(cur)) { snprintf(b, n, "\xE2\x80\x94"); return; }
  if (!isnan(tgt) && tgt > 0) snprintf(b, n, "%d/%d\xC2\xB0", (int)lroundf(cur), (int)lroundf(tgt));
  else snprintf(b, n, "%d\xC2\xB0" "C", (int)lroundf(cur));
}

void detail_update(uint8_t s) {
  if (!det || s != detSlot) return;
  const PrinterState& st = g_snap[s];
  JobState j = ui_job(s);
  bool on = ui_online(s);
  bool job = jobActive(j);
  char b[160];

  ui_set_title(g_snapCfg[s].name, true);
  detail_update_thumb(s);
  if (on) lv_obj_remove_flag(camBtn, LV_OBJ_FLAG_HIDDEN);   // camera only when connected
  else lv_obj_add_flag(camBtn, LV_OBJ_FLAG_HIDDEN);
  ui_set_text(dJob, on && j != ST_IDLE && st.model[0] ? st.model : (on ? "Ready to print" : "Printer offline"));

  int pct = (j == ST_FINISH) ? 100 : ((job || j == ST_FAILED) ? st.percent : 0);
  snprintf(b, sizeof(b), "%d%%", pct);
  ui_set_text(dPct, on ? b : "\xE2\x80\x94");
  if (st.layer >= 0 && st.totalLayers > 0 && on && j != ST_IDLE) snprintf(b, sizeof(b), "%d/%d", st.layer, st.totalLayers);
  else b[0] = 0;
  ui_set_text(dLayer, b);
  if (job && st.remainingMin >= 0) { b[0] = '-'; ui_fmt_duration(st.remainingMin, b + 1, sizeof(b) - 1); }
  else b[0] = 0;
  ui_set_text(dRemain, b);
  lv_obj_align(dRemain, LV_ALIGN_TOP_RIGHT, -16, 18);
  if (lv_bar_get_value(dBar) != pct) lv_bar_set_value(dBar, pct, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(dBar, on ? C_TRACK : C_PANEL2, 0);
  lv_obj_set_style_bg_color(dBar, j == ST_PAUSE ? C_YELLOW : (j == ST_FAILED ? C_RED : C_RUN), LV_PART_INDICATOR);
  time_t now = time(nullptr);
  b[0] = 0;
  if (job && st.remainingMin >= 0 && now > 1700000000) {
    time_t fin = now + (time_t)st.remainingMin * 60;
    struct tm t;
    localtime_r(&fin, &t);
    strftime(b, sizeof(b), "Done at %H:%M", &t);
  } else if (j == ST_FINISH && st.finishedAt) {
    struct tm t;
    localtime_r(&st.finishedAt, &t);
    strftime(b, sizeof(b), "Finished at %H:%M", &t);
  }
  ui_set_text(dFinish, b);

  bool canPause = on && job;
  bool plate = ui_plate(s);
  if (plate) ui_set_text(bPauseLbl, st.plate == PLATE_SENDING ? "Sending..." : ICO_CHECK " Plate cleared");
  else ui_set_text(bPauseLbl, j == ST_PAUSE ? ICO_PLAY " Resume" : ICO_PAUSE " Pause");
  setEnabled(bPause, canPause || (plate && st.plate == PLATE_WAITING));
  setEnabled(bStop, canPause);
  bool prusa = printer_brand(s) == BRAND_PRUSA;   // PrusaLink has no light or speed command
  bool resin = ui_resin(s);                         // resin printers: no light, no speed steps
  bool noLight = prusa || moonraker(s) || resin;    // Klipper: no standard light command
  setEnabled(bLight, on && !noLight);
  ui_set_text(bLightIco, st.light == 1 ? ICO_LIGHT : ICO_LIGHT_OFF);
  lv_obj_set_style_text_color(bLightIco, st.light == 1 ? C_GREEN : C_TEXT, 0);

  ui_set_text(vWifi, ui_wifi_icon(s));
  lv_obj_set_style_text_color(vWifi, ui_wifi_color(s), 0);
  if (resin) {
    ui_fmt_temp(on ? st.uvLed : NAN, b, sizeof(b));
    ui_set_text(vNoz, b);
    ui_fmt_temp(on ? st.vat : NAN, b, sizeof(b));
    ui_set_text(vBed, b);
  } else {
    tempText(on ? st.nozzle : NAN, st.nozzleTarget, b, sizeof(b));
    ui_set_text(vNoz, b);
    tempText(on ? st.bed : NAN, st.bedTarget, b, sizeof(b));
    ui_set_text(vBed, b);
  }
  ui_fmt_temp(on && st.chamber > 0 ? st.chamber : NAN, b, sizeof(b));
  ui_set_text(vCham, b);

  // filament colors, rebuilt only when they change
  uint32_t sig = 2166136261u ^ (on ? 1 : 0);
  int aA = -1, aS = -1;
  ui_active_tray(st, aA, aS);
  sig = (sig ^ (aA * 31 + aS)) * 16777619u;
  for (uint8_t i = 0; i < st.trayCount; i++) sig = (sig ^ st.trays[i].color ^ (st.trays[i].present << 30)) * 16777619u;
  if (sig != detSquaresSig) {
    detSquaresSig = sig;
    lv_obj_clean(vSqBox);
    if (on && st.trayCount) {
      lv_obj_t* q = ui_color_squares(vSqBox, st, 12, 22, 14);
      lv_obj_set_width(q, 76);   // 3 x 22 + 2 x 5: exactly 3 per row
      lv_obj_set_flex_flow(q, LV_FLEX_FLOW_ROW_WRAP);
      lv_obj_set_style_pad_row(q, 6, 0);
      lv_obj_set_height(q, LV_SIZE_CONTENT);
    }
  }

  ui_set_text(rBrand, g_snapCfg[s].name);
  char modelTxt[48];
  brandModelText(printer_brand(s), g_snapCfg[s].model, modelTxt, sizeof(modelTxt));
  // long names ("Anycubic Photon Mono X 6K", "Elegoo Saturn 4 Ultra 16K"): smaller font
  lv_obj_set_style_text_font(rModel, strlen(modelTxt) > 20 ? B20 : B28, 0);
  lv_obj_set_y(rModel, strlen(modelTxt) > 20 ? 44 : 38);
  ui_set_text(rModel, modelTxt);
  ui_set_text(rState, ui_state_text(s));
  lv_obj_set_style_text_color(rState, ui_state_color(s), 0);
  for (int i = 0; i < 4; i++) {
    bool act = st.speedLevel == i + 1;
    lv_obj_set_style_bg_color(spBtn[i], act ? C_GREEN : C_PANEL2, 0);
    setEnabled(spBtn[i], on && job && !prusa && !resin && !(anycubic(s) && i == 3));   // Anycubic: 3 modes
  }
  int8_t fv[3] = { st.fanPart, st.fanAux, st.fanChamber };
  for (int i = 0; i < 3; i++) {
    if (on && fv[i] >= 0) snprintf(b, sizeof(b), "%d%%", fv[i]);
    else strcpy(b, "\xE2\x80\x94");
    ui_set_text(fanV[i], b);
    lv_obj_align(fanV[i], LV_ALIGN_TOP_RIGHT, -18, 247 + i * 26);
  }

  bool queue = st.queued >= 0;
  if (queue) {
    if (st.queued) snprintf(b, sizeof(b), "Next: %s", st.next);
    else strcpy(b, "Queue is empty");
    ui_set_text(qNext, b);
    lv_obj_set_style_text_color(qNext, st.queued ? C_TEXT : C_DIM, 0);
    b[0] = 0;
    if (st.queued > 1) snprintf(b, sizeof(b), "+%d", st.queued - 1);
    ui_set_text(qMore, b);
    lv_obj_align(qMore, LV_ALIGN_RIGHT_MID, -36, 0);
    lv_obj_remove_flag(qBtn, LV_OBJ_FLAG_HIDDEN);
  } else lv_obj_add_flag(qBtn, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_y(rMsg, queue ? 374 : 350);

  // printer messages (HMS codes) - plain text needs Bambu's online database
  b[0] = 0;
  if (on && st.hmsCount) {
    snprintf(b, sizeof(b), ICO_WARNING " %u message(s) on the printer:", st.hmsCount);
    for (uint8_t i = 0; i < st.hmsCount && i < 2; i++) {
      char h[40];
      uint32_t a = st.hms[i][0], c = st.hms[i][1];
      snprintf(h, sizeof(h), "\nHMS_%04X_%04X_%04X_%04X", (unsigned)(a >> 16), (unsigned)(a & 0xFFFF),
               (unsigned)(c >> 16), (unsigned)(c & 0xFFFF));
      strlcat(b, h, sizeof(b));
    }
  } else if (on && st.printError) {
    if (printer_brand(s) == BRAND_BAMBU) snprintf(b, sizeof(b), ICO_WARNING " Print error %08X", (unsigned)st.printError);
    else if (moonraker(s)) snprintf(b, sizeof(b), ICO_WARNING " Klipper is not ready - see the printer screen");
    else snprintf(b, sizeof(b), ICO_WARNING " Error %lu on the printer - see its screen", (unsigned long)st.printError);
  }
  ui_set_text(rMsg, b);
  lv_obj_set_style_text_color(rMsg, b[0] ? C_YELLOW : C_DIM, 0);
}

// ---------------------------------------------------------------------
//  "more" menu of a card
// ---------------------------------------------------------------------
static lv_obj_t* menuBg = nullptr;
static uint8_t   menuSlot;

static void menuClose() {
  if (menuBg) lv_obj_delete_async(menuBg);
  menuBg = nullptr;
}
static void menuBgCb(lv_event_t*) { menuClose(); }
static void menuItemCb(lv_event_t* e) {
  int a = (int)(intptr_t)lv_event_get_user_data(e);
  uint8_t s = menuSlot;
  menuClose();
  switch (a) {
    case 0: detail_open(s); break;
    case 1: cmd_pause_resume(s); break;
    case 2: cmd_stop(s); break;
    case 3: cmd_light(s); break;
    case 4: setup_printer_form(s, nullptr); break;
    case 5: cmd_plate_clear(s); break;
    case 6: queue_open(s); break;
  }
}

void printer_menu(uint8_t s, lv_obj_t* anchor) {
  menuClose();
  menuSlot = s;
  menuBg = ui_box(lv_layer_top(), 0, 0, SCREEN_W, SCREEN_H);
  lv_obj_add_flag(menuBg, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(menuBg, menuBgCb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* m = ui_panel(menuBg, 0, 0, 210, LV_SIZE_CONTENT);
  lv_obj_set_style_bg_color(m, C_PANEL2, 0);
  lv_obj_set_style_pad_ver(m, 6, 0);
  lv_obj_set_flex_flow(m, LV_FLEX_FLOW_COLUMN);
  JobState j = ui_job(s);
  bool on = ui_online(s);
  bool canPause = on && jobActive(j);
  struct Item { const char* text; int action; bool enabled; lv_color_t col; };
  bool plate = ui_plate(s) && g_snap[s].plate == PLATE_WAITING;   // Bambuddy
  char queue[40];
  snprintf(queue, sizeof(queue), ICO_QUEUE "  Queue (%d)", g_snap[s].queued);
  const Item items[] = {
    { ICO_CHECK "  Plate cleared", 5, plate, C_GREEN },
    { ICO_INFO "  Details", 0, true, C_TEXT },
    { queue, 6, g_snap[s].queued >= 0, C_TEXT },
    { j == ST_PAUSE ? ICO_PLAY "  Resume" : ICO_PAUSE "  Pause", 1, canPause, C_TEXT },
    { ICO_STOP "  Stop print", 2, canPause, C_ORANGE },
    { g_snap[s].light == 1 ? ICO_LIGHT "  Light off" : ICO_LIGHT_OFF "  Light on", 3, on, C_TEXT },
    { ICO_EDIT "  Edit printer", 4, true, C_TEXT },
  };
  for (const Item& it : items) {
    if (it.action >= 5 && !it.enabled) continue;   // Bambuddy
    lv_obj_t* b = lv_button_create(m);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, lv_pct(100), 44);
    lv_obj_set_style_pad_left(b, 16, 0);
    lv_obj_set_style_bg_color(b, C_PRESSED, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_t* l = ui_label(b, S14, it.enabled ? it.col : C_FAINT, it.text);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    if (it.enabled) lv_obj_add_event_cb(b, menuItemCb, LV_EVENT_CLICKED, (void*)(intptr_t)it.action);
  }
  lv_obj_update_layout(m);
  lv_area_t a;
  lv_obj_get_coords(anchor, &a);
  int x = min((int)a.x2 - 210, SCREEN_W - 218);
  int y = a.y2 + 4;
  if (y + lv_obj_get_height(m) > SCREEN_H - 8) y = a.y1 - lv_obj_get_height(m) - 4;
  lv_obj_set_pos(m, max(8, x), max(8, y));
}
