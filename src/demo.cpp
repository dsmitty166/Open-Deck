// Test mode (Settings > Test mode): 8 made-up printers, one of every model family,
// that step through all states every few seconds. No WiFi, nothing is saved.
// Preview image and AMS colors come from demo_thumbs.h (a grey Benchy; for documentation
// screenshots it can hold plate images of real prints with their filament colors).
#include "model.h"
#include "demo_thumbs.h"

#include <sys/time.h>

void thumb_demo(uint8_t slot, const uint8_t* png, size_t len);

struct DemoPrinter { const char* name; const char* code; };
static const DemoPrinter P[8] = {
  { "X1 Carbon", "BL-P001" }, { "P1S", "C12" }, { "P1P", "C11" }, { "A1",  "N2S" },
  { "A1 mini",   "N1" },      { "H2D", "O1D" }, { "H2S", "O1S" }, { "H3C", "N10" },
};
enum Phase { PH_RUNNING, PH_PREPARE, PH_PAUSE, PH_FINISH, PH_FAILED, PH_IDLE, PH_OFFLINE, PH_AUTH, PH_COUNT };
static uint8_t step = 0;
static const QueueItem QUEUE[] = {   // Bambuddy
  { "Cable clips (x12)", "PLA",       "",        "", { 0x1E88E5 },           0, 78,  34, 1, 0, false },
  { "Desk organizer",    "PLA, PETG", "",        "", { 0xF2F2F2, 0xFF8F00 }, 0, 312, 148, 2, 2, false },
  { "Spool holder",      "PETG",      "Any P1S", "", { 0x212121 },           0, 225, 96, 1, 0, true },
};

void demo_setup() {
  // fixed date/time so finish times are shown
  struct tm t = {};
  t.tm_year = 126; t.tm_mon = 11; t.tm_mday = 1; t.tm_hour = 10; t.tm_min = 42;
  setenv("TZ", "UTC0", 1);
  tzset();
  struct timeval tv = { mktime(&t), 0 };
  settimeofday(&tv, nullptr);

  LOCK();
  for (uint8_t i = 0; i < 8; i++) {
    g_slots[i].used = true;
    g_slots[i].brand = BRAND_BAMBU;
    memset(&g_slots[i].cfg, 0, sizeof(PrinterConfig));
    strlcpy(g_slots[i].cfg.name, P[i].name, sizeof(g_slots[i].cfg.name));
    strlcpy(g_slots[i].cfg.model, P[i].code, sizeof(g_slots[i].cfg.model));
    strlcpy(g_slots[i].cfg.ip, "192.168.1.1", sizeof(g_slots[i].cfg.ip));
    g_order[i] = i;
  }
  g_orderCount = 8;
  UNLOCK();
  strlcpy(g_set.ssid, "demo", sizeof(g_set.ssid));   // no WiFi setup screen
  g_set.saverMin = 0;
  g_set.finishKeepMin = 0;
}

static void fill(PrinterState& s, uint8_t i, Phase ph) {
  s = PrinterState();
  s.conn = ph == PH_OFFLINE ? CONN_OFFLINE : (ph == PH_AUTH ? CONN_AUTH : CONN_ONLINE);
  s.hasData = s.conn == CONN_ONLINE;
  strlcpy(s.model, DEMO_THUMBS[i].job, sizeof(s.model));
  strlcpy(s.subtask, DEMO_THUMBS[i].job, sizeof(s.subtask));
  s.wifiDbm = -50 - i * 5;
  s.nozzle = 220; s.nozzleTarget = 220; s.bed = 60; s.bedTarget = 60; s.chamber = 34;
  s.fanPart = 100; s.fanAux = 40; s.fanChamber = 20;
  s.speedLevel = 2; s.light = 1;
  s.layer = 121; s.totalLayers = 386;
  for (uint8_t k = 0; k < 4; k++) {
    Tray& t = s.trays[s.trayCount++];
    memset(&t, 0, sizeof(t));
    t.ams = 0; t.slot = k; t.present = true; t.color = DEMO_THUMBS[i].colors[k];
    strlcpy(t.type, k == 1 ? "PETG" : "PLA", sizeof(t.type));
    t.remain = 90 - k * 20;
  }
  s.ams[0] = { 0, 18, false, 26 };
  s.amsCount = 1;
  s.trayNow = 0;
  if (i & 1) {   // every second one with Bambuddy
    s.queued = sizeof(QUEUE) / sizeof(QUEUE[0]);
    strlcpy(s.next, QUEUE[0].name, sizeof(s.next));
  }
  time_t now = time(nullptr);
  switch (ph) {
    case PH_RUNNING: s.state = ST_RUNNING; s.percent = 42; s.remainingMin = 138; break;
    case PH_PREPARE: s.state = ST_PREPARE; s.percent = 2; s.remainingMin = 165; s.nozzle = 150; s.bed = 52; s.layer = 0; break;
    case PH_PAUSE:   s.state = ST_PAUSE; s.percent = 67; s.remainingMin = 45; break;
    case PH_FINISH:  s.state = ST_FINISH; s.percent = 100; s.remainingMin = 0; s.finishedAt = now - 27 * 60;
                     s.nozzle = 41; s.bed = 38; s.nozzleTarget = 0; s.bedTarget = 0;
                     if (i & 1) s.plate = PLATE_WAITING;
                     break;
    case PH_FAILED:  s.state = ST_FAILED; s.percent = 35; s.finishedAt = now - 60; s.hmsCount = 1;
                     s.hms[0][0] = 0x03000100; s.hms[0][1] = 0x00010007; break;
    case PH_IDLE:    s.state = ST_IDLE; s.nozzle = 28; s.bed = 25; s.nozzleTarget = 0; s.bedTarget = 0; break;
    default:         s.state = ST_UNKNOWN; break;
  }
}

int demo_queue(uint8_t slot, QueueItem* out, int& total) {
  total = -1;
  if (!(slot & 1)) return 0;
  total = sizeof(QUEUE) / sizeof(QUEUE[0]);
  memcpy(out, QUEUE, sizeof(QUEUE));
  return total;
}

// every few seconds each printer moves on to the next state
void demo_tick() {
  static bool thumbs = false;   // decoded here: the PNG decoder needs LVGL (set up after demo_setup)
  if (!thumbs) {
    thumbs = true;
    for (uint8_t i = 0; i < 8; i++) thumb_demo(i, DEMO_THUMBS[i].png, DEMO_THUMBS[i].len);
  }
  LOCK();
  for (uint8_t i = 0; i < 8; i++) {
    uint32_t v = g_state[i].version;
    fill(g_state[i], i, (Phase)((i + step) % PH_COUNT));
    g_state[i].version = v + 1;
  }
  UNLOCK();
  step = (step + 1) % PH_COUNT;
}

// documentation screenshots: keep a fixed set of states
static bool held = false;
void demo_hold(int s) {
  held = s >= 0;
  if (!held) return;
  step = (uint8_t)(s % PH_COUNT);
  demo_tick();
}
bool demo_held() { return held; }
