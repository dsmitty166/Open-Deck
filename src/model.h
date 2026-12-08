#pragma once
// Shared data between the network tasks and the user interface.
// Everything in g_slots / g_state / g_disc is protected by g_mtx (LOCK / UNLOCK).
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <math.h>
#include "config.h"

enum JobState : uint8_t { ST_UNKNOWN, ST_IDLE, ST_PREPARE, ST_RUNNING, ST_PAUSE, ST_FINISH, ST_FAILED };
enum ConnState : uint8_t { CONN_NONE, CONN_OFFLINE, CONN_CONNECTING, CONN_ONLINE, CONN_AUTH };
// Bambuddy waits until somebody confirms that the plate is empty (bambuddy.cpp)
enum PlateState : uint8_t { PLATE_OK, PLATE_WAITING, PLATE_SENDING };

struct PrinterConfig {
  char name[32];
  char ip[16];
  char serial[24];
  char code[12];     // LAN access code
  char model[16];    // model code from the network search, e.g. "C12" (may be empty)
};

#define MAX_TRAYS 24
#define MAX_AMS   8
struct Tray {
  uint8_t  ams;        // 0-3 AMS, 128+ AMS HT, 254/255 external spool
  uint8_t  slot;
  bool     present;
  uint32_t color;      // 0x00RRGGBB
  char     type[12];   // "PLA", "PETG" ...
  int8_t   remain;     // %, -1 = unknown
};
struct AmsUnit {
  uint8_t id;
  int8_t  humidity;    // %, or level 1-5 when only the level is known (humidityIsLevel)
  bool    humidityIsLevel;
  int16_t temp;        // deg C, -1000 = unknown
};

struct PrinterState {
  ConnState conn = CONN_NONE;
  bool     hasData = false;
  JobState state = ST_UNKNOWN;
  int16_t  percent = 0, remainingMin = -1, layer = -1, totalLayers = -1;
  char     model[64] = "";        // cleaned job name for display
  char     subtask[96] = "";      // raw subtask_name
  char     gcodeFile[128] = "";
  float    nozzle = NAN, nozzleTarget = NAN, bed = NAN, bedTarget = NAN, chamber = NAN;
  int8_t   fanPart = -1, fanAux = -1, fanChamber = -1;   // %
  int8_t   speedLevel = -1;       // 1 silent, 2 standard, 3 sport, 4 ludicrous
  int8_t   light = -1;            // chamber light: -1 unknown, 0 off, 1 on
  int16_t  wifiDbm = 0;
  uint8_t  hmsCount = 0;
  uint32_t hms[4][2];
  uint32_t printError = 0;
  int16_t  trayNow = 255;
  bool     hasExtruderInfo = false;   // H2 series: two extruders
  uint8_t  activeExtruder = 0;
  int16_t  extTemp[2] = { -1, -1 }, extTarget[2] = { -1, -1 };
  int32_t  extSnow[2] = { -1, -1 };
  Tray     trays[MAX_TRAYS];
  uint8_t  trayCount = 0;
  AmsUnit  ams[MAX_AMS];
  uint8_t  amsCount = 0;
  bool     resin = false;         // resin printer (Elegoo Saturn / Mars): UV LED + vat instead of nozzle + bed
  float    uvLed = NAN, vat = NAN;   // resin: UV LED and vat (resin tank) temperature
  uint32_t startTime = 0;         // epoch of the job start (from the printer)
  time_t   finishedAt = 0;
  // set by the Bambuddy task, not by the printer's driver
  PlateState plate = PLATE_OK;
  int16_t  queued = -1;           // prints waiting for this printer in Bambuddy's queue, -1: not known
  char     next[80] = "";         // ... the name of the next one
  uint32_t version = 0;           // increases on every change
};

// Printer maker = which protocol is used. Stored next to the config (NVS key "k<slot>"),
// so the PrinterConfig layout of existing installations stays unchanged.
enum Brand : uint8_t {
  BRAND_BAMBU,      // MQTT over TLS (8883), FTPS preview, SSDP search
  BRAND_CREALITY,   // Creality OS (K1, K2, Hi, Ender-3 V3 KE, SparkX): WebSocket 9999, Moonraker preview
  BRAND_PRUSA,      // PrusaLink (MK4/MK4S, MK3.9/3.5, XL, MINI+, Core One): HTTP + Digest login (beta)
  BRAND_SNAPMAKER,  // Klipper printers incl. Snapmaker U1: Moonraker HTTP API, port 7125 or 80 (beta).
                    // Old name kept (the number is stored); shown as "Klipper".
  BRAND_ELEGOO,     // Elegoo (beta): SDCP over WebSocket 3030 (Centauri Carbon, Saturn / Mars resin printers),
                    // Neptune 4 family over Moonraker (model code "EN...")
  BRAND_ANYCUBIC,   // Anycubic (beta): Kobra 3 / S1 in LAN mode (MQTT over TLS 9883, login from HTTP 18910),
                    // Photon Mono X / SE (TCP 6000, model code "AP...")
  BRAND_COUNT
};
const char* brandName(uint8_t b);   // "Bambu Lab", "Creality", "Prusa", "Klipper", "Elegoo", "Anycubic"
void brandModelText(uint8_t brand, const char* modelCode, char* out, size_t n);   // "Prusa MK4", "Snapmaker U1"

struct PrinterSlot {
  bool          used = false;
  uint8_t       gen = 0;          // increases when the settings change -> reconnect
  uint8_t       brand = BRAND_BAMBU;
  char          secret[48] = "";  // Prusa: PrusaLink password / API key; Snapmaker: optional Moonraker API key (NVS "w<slot>")
  PrinterConfig cfg{};            // Creality: name + ip; Prusa: name, ip, serial = PrusaLink user name
};

struct Discovered {
  char     serial[24];
  char     ip[16];
  char     name[32];
  char     model[16];
  uint32_t seen;                  // millis()
  uint8_t  brand;                 // Brand
};
#define MAX_DISCOVERED 12

struct HistoryEvent {
  uint8_t  slot;
  uint8_t  result;                // 0 finished, 1 failed
  char     name[64];
  char     printer[32];
  uint32_t start, end;
};

struct Settings {
  char    ssid[33];
  char    pass[65];
  char    tz[64];
  uint8_t saverMin;               // 0 = screensaver off
  uint16_t finishKeepMin;         // show "Finished"/"Failed" this long, then "Idle" (0 = until next print)
  char    appName[48];            // shown in the top bar and on the screensaver
  uint8_t theme;                  // ThemeId (ui.h)
  uint8_t bright;                 // screen brightness in % (40-100; drawn darker, the backlight is on/off only)
  uint8_t nightMode;              // 0 off, 1 darker, 2 screen off (tap to wake)
  uint8_t nightFrom, nightTo;     // hours
  char    saverBg[40];            // screensaver background: "" standard, "*" random, else file in /sd/backgrounds
  uint8_t saverOff;               // 1 = instead of the clock screensaver the screen turns off (tap to wake)
  char    bbAddr[72];             // Bambuddy server "host:port", "" = not used (bambuddy.cpp, camera.cpp)
  char    bbKey[65];              // Bambuddy API key ("" when Bambuddy runs without a login)
  uint8_t bbAsk;                  // 1 = ask before a plate is confirmed
};

extern SemaphoreHandle_t g_mtx;
#define LOCK()   xSemaphoreTake(g_mtx, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(g_mtx)

extern PrinterSlot  g_slots[MAX_PRINTERS];
extern PrinterState g_state[MAX_PRINTERS];
extern uint8_t      g_order[MAX_PRINTERS];   // display order (slot numbers)
extern uint8_t      g_orderCount;
extern Discovered   g_disc[MAX_DISCOVERED];
extern uint8_t      g_discCount;
extern volatile bool g_discoverFast;         // add-printer screen open: search more often
extern volatile bool g_ipChanged;            // a printer got a new IP -> save
extern Settings     g_set;
extern uint32_t     g_ack[MAX_PRINTERS];     // job key of the dismissed "Finished"/"Failed" message
extern uint8_t      g_art[MAX_PRINTERS];     // chosen printer picture (PrinterPic, 0 = from the model)
void storage_save_art(uint8_t slot);

// ---- storage.cpp ----
void storage_load();
void storage_save_wifi();
void storage_save_settings();
void storage_save_printer(uint8_t slot);
void storage_delete_printer(uint8_t slot);
void storage_save_order();
bool storage_check_order();   // every used slot exactly once; repairs and returns true if not
void storage_save_ack(uint8_t slot);
int  printers_add(const PrinterConfig& c, uint8_t brand, const char* secret = "");   // slot or -1 when full
void printers_update(uint8_t slot, const PrinterConfig& c, uint8_t brand, const char* secret = "");
inline uint8_t printer_brand(uint8_t slot) { return g_slots[slot].brand; }
void printers_remove(uint8_t slot, const char* why);   // why: shown in the log

// ---- helpers (storage.cpp) ----
const char* stateLabel(JobState s);
bool        jobActive(JobState s);           // preparing / printing / paused
const char* modelName(const char* code);     // "C12" -> "P1S"
void        cleanModelName(const char* in, char* out, size_t n);

// ---- creality.cpp (called from the network task) ----
void cr_tick(uint8_t slot, const PrinterConfig& pc);   // connect when due, otherwise read
void cr_close(uint8_t slot, ConnState st);
void cr_reset(uint8_t slot);                           // settings changed: forget everything
bool cr_command(uint8_t slot, const char* json);

void backup_mark();   // backup.cpp: printers / settings changed -> SD backup in a few seconds

// ---- sdcard.cpp (optional microSD, mounted at /sd) ----
bool     sd_mount();
bool     sd_ok();
uint8_t* sd_read(const char* path, size_t& len, size_t maxLen);   // PSRAM buffer, caller frees
bool     sd_write(const char* path, const uint8_t* data, size_t len);
int      sd_list_backgrounds(char names[][40], int max);
void     sd_trim_cache(int maxFiles);
void     sd_info(char* out, size_t n);   // size, free space, cached previews
int      sd_clear_cache();               // returns the number of deleted files

// ---- prusa.cpp (own task: HTTP requests block) ----
void prusa_start();
void prusa_command(uint8_t slot, const char* cmd);     // "pause", "resume", "stop"

// ---- moonraker.cpp: Snapmaker U1 / Klipper (own task) ----
void     moonraker_start();
void     moonraker_command(uint8_t slot, const char* cmd);   // "pause", "resume", "stop", "speed 100"
uint16_t moonraker_port(uint8_t slot);                       // port that answered (0: none yet)
void     moonraker_url_encode(const char* in, char* out, size_t n);

// ---- elegoo.cpp: Elegoo printers with SDCP (own task) ----
void elegoo_start();
void elegoo_command(uint8_t slot, const char* cmd);       // "pause", "resume", "stop", "speed 100", "light 0|1", "video 1"
bool elegoo_is_klipper(const char* modelCode);           // Neptune 4 family: Moonraker instead of SDCP
bool elegoo_is_resin(const char* modelCode);             // Saturn / Mars / Jupiter
void elegoo_model_code(const char* machineName, char* out, size_t n);   // "Centauri Carbon" -> "ECC"
// ---- anycubic.cpp: Anycubic Kobra (LAN mode) and Photon (own task) ----
void anycubic_start();
void anycubic_command(uint8_t slot, const char* cmd);     // "pause", "resume", "stop", "speed 1-3", "light 0|1"
bool anycubic_is_resin(const char* modelCode);           // Photon ("AP...")
void anycubic_photon_code(const char* name, char* out, size_t n);   // "Photon Mono X 6K" -> "APMX6K"
// Klipper (Moonraker) is used by: brand Klipper, and Elegoo Neptune 4
inline bool uses_moonraker(uint8_t brand, const char* modelCode) {
  return brand == BRAND_SNAPMAKER || (brand == BRAND_ELEGOO && elegoo_is_klipper(modelCode));
}

// ---- bambuddy.cpp: plate-clear button and print queue of a Bambuddy server (own task) ----
#define QUEUE_MAX 10              // waiting prints kept per printer (more are only counted)
struct QueueItem {
  char     name[80];
  char     type[24];              // filament, "PLA" or "PLA, PETG"
  char     any[40];               // "Any P1S": another printer may take it. "" = only this one
  char     why[80];               // why it does not start, in Bambuddy's words
  uint32_t colors[4];             // filament colors, 0x00RRGGBB
  uint32_t at;                    // not before this time, 0 = as soon as possible
  int32_t  minutes;               // print time, -1 = unknown
  uint16_t grams;                 // filament, 0 = unknown
  uint8_t  colorCount;
  uint8_t  plate;                 // plate of a file with several, 0 = not given
  bool     manual;                // only starts by hand in Bambuddy
};
int  bambuddy_queue(uint8_t slot, QueueItem* out, int& total);   // in order, returns how many (<= QUEUE_MAX); total: g_state.queued
void bambuddy_queue_ask(uint8_t slot);                    // read it again now
int  queue_next(const QueueItem* q, int n);               // the one that starts by itself next, -1 = none
void bambuddy_start();
void bambuddy_apply();                                    // g_set.bbAddr / bbKey changed
bool bambuddy_parse(const char* in, char* host, size_t n, uint16_t& port);   // false: no usable address
bool bambuddy_server(char* host, size_t n, uint16_t& port, char* key, size_t kn);   // for the camera, false: not set up
void bambuddy_info(char* out, size_t n);                  // connection, for the settings page
void bambuddy_plate_clear(uint8_t slot);                  // the button
bool bambuddy_result(uint8_t slot, bool& ok, const char*& msg);   // true once after the button was pressed

// ---- discover.cpp: network search for Creality / Prusa (while the add-printer sheet is open) ----
void discover_start();
void discover_check(const char* ip);   // test one address (serial command)

// ---- http_util.cpp ----
// returns the HTTP status (or < 0 when the printer is not reachable); body into out (max bytes)
int http_request(const char* ip, uint16_t port, const char* method, const char* path, const char* user,
                 const char* pass, uint8_t* out, size_t max, size_t* outLen, char* ctype, size_t ctypeLen,
                 uint32_t timeoutMs = 5000);

// ---- net.cpp ----
void net_start();
void net_command(uint8_t slot, const char* json);
bool net_wifi_connected();

// ---- thumb.cpp ----
// The 7" panel's pixels are not square: 154.2 x 85.9 mm for 800 x 480 pixels, so a pixel is
// 0.193 mm wide but only 0.179 mm high. Round things and images are drawn this much narrower.
#define PIX_ASPECT 0.9286f
#define TW(h) ((int)((h) * PIX_ASPECT + 0.5f))   // width in pixels that looks as wide as h is high

#define THUMB_S 92     // inside the progress ring
#define THUMB_F 150    // finished card
#define THUMB_L 210
void thumb_start();
// UI side: returns true when a new image set is ready for this slot.
// small/large are ARGB8888 buffers (PSRAM) owned by the caller afterwards; either may be null (= no image).
bool thumb_take(uint8_t slot, uint8_t*& small, uint8_t*& fin, uint8_t*& large);
void thumb_forget(uint8_t slot);

// ---- demo.cpp: test mode (Settings > Test mode, or build with -DDEMO_MODE=1) ----
#ifndef DEMO_MODE
#define DEMO_MODE 0
#endif
extern bool g_demo;                 // test mode active: sample printers, no WiFi, nothing saved
void demo_setup();
void demo_tick();
int  demo_queue(uint8_t slot, QueueItem* out, int& total);   // see bambuddy_queue
void demo_hold(int step);           // stop cycling and show this step (-1: cycle again)
bool demo_held();
void storage_set_demo(bool on);     // takes effect after a restart

// ---- camera.cpp: live view of one printer's camera ----
enum CamState : uint8_t { CAM_LOADING, CAM_LIVE, CAM_LOST, CAM_FAILED };   // lost: connecting again
void     camera_start(uint8_t slot, int maxW, int maxH);   // pictures fit into maxW x maxH
void     camera_resize(int maxW, int maxH);                // from the next picture on
void     camera_stop();
// px: new picture (RGB565, owned by the caller now) or null; msg: the reason when failed
CamState camera_poll(uint16_t*& px, int& w, int& h, char* msg, size_t n);

// ---- history.cpp ----
void history_init();
void history_queue(const HistoryEvent& e);
bool history_pop(HistoryEvent& e);
