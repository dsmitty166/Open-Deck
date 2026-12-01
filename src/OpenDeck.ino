// =====================================================================
//  Open Deck - overview of all Bambu Lab printers on a 7" touchscreen
//  Board: Waveshare ESP32-S3-Touch-LCD-7 (800x480)
//
//  Arduino IDE settings (board "ESP32S3 Dev Module", esp32 core 3.0.7):
//    Flash Size: 16MB, PSRAM: OPI PSRAM, Partition Scheme: 16M Flash (3MB APP/9.9MB FATFS)
//    (this sketch brings its own partitions.csv, which is used automatically)
//  Libraries: lvgl 9.2.2 (+ lv_conf.h next to the lvgl folder), ArduinoJson 7
//
//  WiFi and printers are set up on the touchscreen - nothing to edit here.
// =====================================================================
#include <WiFi.h>
#include <ArduinoOTA.h>
#include <FFat.h>
#include <esp_heap_caps.h>
#include "ui.h"

#include <mbedtls/platform.h>

// The Arduino build keeps all TLS memory in internal RAM (CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC),
// ~45 KB per printer connection. Larger blocks go to PSRAM instead, so internal RAM stays
// free for WiFi and the fast drawing buffers - and more printers fit.
static void* tlsCalloc(size_t n, size_t size) {
  void* p = nullptr;
  if (n * size >= 256) p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) p = heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  return p;
}
static void tlsFree(void* p) { heap_caps_free(p); }

static lv_obj_t* otaBox = nullptr;
static lv_obj_t* otaLbl = nullptr;

static void otaSetup() {
  ArduinoOTA.setHostname(OTA_HOSTNAME);
  if (OTA_PASSWORD[0]) ArduinoOTA.setPassword(OTA_PASSWORD);
  ArduinoOTA.onStart([]() {
    otaBox = ui_box(lv_layer_sys(), 0, 0, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(otaBox, C_BG, 0);
    lv_obj_set_style_bg_opa(otaBox, LV_OPA_COVER, 0);
    otaLbl = ui_label(otaBox, B28, C_GREEN, ICO_UPDATE "  Updating firmware... 0%");
    lv_obj_center(otaLbl);
    lv_refr_now(nullptr);
  });
  ArduinoOTA.onProgress([](unsigned int done, unsigned int total) {
    static int last = -1;
    int p = total ? done * 100 / total : 0;
    if (p != last && otaLbl) {
      last = p;
      lv_label_set_text_fmt(otaLbl, ICO_UPDATE "  Updating firmware... %d%%", p);
      lv_refr_now(nullptr);
    }
  });
  ArduinoOTA.onError([](ota_error_t) {
    if (otaBox) lv_obj_delete(otaBox);
    otaBox = nullptr;
    otaLbl = nullptr;
  });
  ArduinoOTA.begin();
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\nOpen Deck " FW_VERSION);
  mbedtls_platform_set_calloc_free(tlsCalloc, tlsFree);

  storage_load();
  if (g_demo) demo_setup();   // test mode: made-up printers in RAM, nothing saved
  history_init();
  if (!FFat.begin(true)) Serial.println("FFat mount failed");

  Serial.printf("Free internal at start %u\n", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  board_init();
  Serial.printf("Free internal after display %u\n", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  fonts_init();
  ui_init();
  lv_timer_handler();
  board_backlight(true);
  {   // drawing speed: full-screen redraws (what scrolling costs at most)
    auto bench = [](const char* what) {
      uint32_t t0 = millis();
      for (int i = 0; i < 10; i++) {
        lv_obj_invalidate(lv_screen_active());
        lv_refr_now(nullptr);
      }
      uint32_t ms = (millis() - t0) / 10;
      uint32_t r, w;
      board_perf(r, w);
      Serial.printf("Redraw %-12s %lu ms, render %lu us, swap+wait %lu us\n", what, (unsigned long)ms, (unsigned long)r,
                    (unsigned long)w);
    };
    bench("full");
    lv_obj_t* scr = lv_screen_active();
    uint32_t n = 0;
    for (uint32_t i = 0; i < n; i++) lv_obj_remove_flag(lv_obj_get_child(scr, i), LV_OBJ_FLAG_HIDDEN);
  }

  if (g_demo) {
    demo_tick();
    Serial.println("TEST MODE: all states cycle every 5 s");
    return;
  }
  setenv("TZ", g_set.tz, 1);
  tzset();
  WiFi.persistent(false);   // we store the credentials ourselves (fewer flash writes)
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(OTA_HOSTNAME);
  WiFi.setAutoReconnect(true);
  if (g_set.ssid[0]) WiFi.begin(g_set.ssid, g_set.pass);
  configTzTime(g_set.tz, NTP_SERVER);

  net_start();
  thumb_start();
  Serial.printf("Free internal %u, PSRAM %u\n", heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

void loop() {
  static uint32_t lastTick = 0;
  static bool otaUp = false;
  lv_timer_handler();
  if (millis() - lastTick >= 200) {
    lastTick = millis();
    ui_tick();
  }
  static uint32_t lastDemo = 0;
  if (g_demo && millis() - lastDemo >= 5000) { lastDemo = millis(); demo_tick(); }
  static uint32_t lastSync = 0;
  if (millis() - lastSync >= 10000) {   // display sync diagnostics
    lastSync = millis();
    int32_t b, mn, mx;
    board_sync_info(b, mn, mx);
    Serial.printf("[display] sync base %ld, range %ld..%ld cycles, corrections %lu\n", (long)b, (long)mn, (long)mx,
                  (unsigned long)board_resync_count());
  }
  if (WiFi.status() == WL_CONNECTED) {
    if (!otaUp) { otaSetup(); otaUp = true; }
    ArduinoOTA.handle();
  }
  delay(4);
}
