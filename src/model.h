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
  uint32_t startTime = 0;         // epoch of the job start (from the printer)
  time_t   finishedAt = 0;
  uint32_t version = 0;           // increases on every change
};

struct PrinterSlot {
  bool          used = false;
  uint8_t       gen = 0;          // increases when the settings change -> reconnect
  PrinterConfig cfg{};
};

struct Discovered {
  char     serial[24];
  char     ip[16];
  char     name[32];
  char     model[16];
  uint32_t seen;                  // millis()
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

// ---- storage.cpp ----
void storage_load();
void storage_save_wifi();
void storage_save_settings();
void storage_save_printer(uint8_t slot);
void storage_delete_printer(uint8_t slot);
void storage_save_order();
bool storage_check_order();   // every used slot exactly once; repairs and returns true if not
void storage_save_ack(uint8_t slot);
int  printers_add(const PrinterConfig& c);   // slot or -1 when full
void printers_update(uint8_t slot, const PrinterConfig& c);
void printers_remove(uint8_t slot);

// ---- helpers (storage.cpp) ----
const char* stateLabel(JobState s);
bool        jobActive(JobState s);           // preparing / printing / paused
const char* modelName(const char* code);     // "C12" -> "P1S"
void        cleanModelName(const char* in, char* out, size_t n);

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
void storage_set_demo(bool on);     // takes effect after a restart

// ---- camera.cpp ----
bool camera_request(uint8_t slot, int maxW, int maxH);   // starts loading one snapshot
int  camera_take(uint16_t*& px, int& w, int& h, const char*& msg);   // 0 busy, 1 ready (RGB565), -1 failed

// ---- history.cpp ----
void history_init();
void history_queue(const HistoryEvent& e);
bool history_pop(HistoryEvent& e);
