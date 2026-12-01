// Settings and printer list, stored in the ESP32's NVS flash (Preferences).
#include "model.h"
#include <Preferences.h>
#include "board.h"

SemaphoreHandle_t g_mtx;
PrinterSlot  g_slots[MAX_PRINTERS];
PrinterState g_state[MAX_PRINTERS];
uint8_t      g_order[MAX_PRINTERS];
uint8_t      g_orderCount = 0;
Discovered   g_disc[MAX_DISCOVERED];
uint8_t      g_discCount = 0;
volatile bool g_discoverFast = false;
volatile bool g_ipChanged = false;
Settings     g_set;
uint32_t     g_ack[MAX_PRINTERS];
bool         g_demo = false;

static Preferences prefs;

static void keyFor(uint8_t slot, char* k) { snprintf(k, 4, "p%u", slot); }

void storage_load() {
  if (!g_mtx) g_mtx = xSemaphoreCreateMutex();
  prefs.begin("dash", false);
  memset(&g_set, 0, sizeof(g_set));
  // isKey() first: reading a missing key logs an error in the ESP32 core
  if (prefs.isKey("ssid")) prefs.getString("ssid", g_set.ssid, sizeof(g_set.ssid));
  if (prefs.isKey("pass")) prefs.getString("pass", g_set.pass, sizeof(g_set.pass));
  if (!prefs.isKey("tz") || !prefs.getString("tz", g_set.tz, sizeof(g_set.tz))) strlcpy(g_set.tz, DEFAULT_TZ, sizeof(g_set.tz));
  g_demo = DEMO_MODE || (prefs.isKey("demo") && prefs.getBool("demo", false));
  g_set.saverMin = prefs.getUChar("saver", 5);
  g_set.finishKeepMin = prefs.getUShort("keep", 60);
  if (!prefs.isKey("app") || !prefs.getString("app", g_set.appName, sizeof(g_set.appName))) strlcpy(g_set.appName, DEFAULT_APP_NAME, sizeof(g_set.appName));

  for (uint8_t i = 0; i < MAX_PRINTERS; i++) {
    char k[4];
    keyFor(i, k);
    g_slots[i].used = prefs.isKey(k) && prefs.getBytesLength(k) == sizeof(PrinterConfig) &&
                      prefs.getBytes(k, &g_slots[i].cfg, sizeof(PrinterConfig)) == sizeof(PrinterConfig);
    char ak[6];
    snprintf(ak, sizeof(ak), "a%u", i);
    g_ack[i] = prefs.isKey(ak) ? prefs.getULong(ak, 0) : 0;
    // printers added with the network name ("3DP-32X-338"): use the model name instead
    PrinterConfig& c = g_slots[i].cfg;
    const char* mn = modelName(c.model);
    if (g_slots[i].used && !strncmp(c.name, "3DP-", 4) && mn[0] && strcmp(mn, c.model)) {
      strlcpy(c.name, mn, sizeof(c.name));
      prefs.putBytes(k, &c, sizeof(c));
    }
  }
  // display order: saved order first, then any slot that is missing in it
  uint8_t saved[MAX_PRINTERS];
  size_t n = prefs.isKey("order") ? prefs.getBytes("order", saved, sizeof(saved)) : 0;
  g_orderCount = 0;
  bool inList[MAX_PRINTERS] = {};
  for (size_t i = 0; i < n; i++) {
    uint8_t s = saved[i];
    if (s < MAX_PRINTERS && g_slots[s].used && !inList[s]) { g_order[g_orderCount++] = s; inList[s] = true; }
  }
  for (uint8_t s = 0; s < MAX_PRINTERS; s++)
    if (g_slots[s].used && !inList[s]) g_order[g_orderCount++] = s;

  for (uint8_t s = 0; s < MAX_PRINTERS; s++) {
    char k[4];
    keyFor(s, k);
    if (g_slots[s].used) Serial.printf("[storage] slot %u: %s (%s, %s)\n", s, g_slots[s].cfg.name, g_slots[s].cfg.model, g_slots[s].cfg.ip);
    else if (prefs.isKey(k)) Serial.printf("[storage] slot %u: stored entry has the wrong size (%u bytes)\n", s, (unsigned)prefs.getBytesLength(k));
  }
  Serial.printf("[storage] %u printers, saved order had %u entries\n", g_orderCount, (unsigned)n);
}

// The display order must contain every used slot exactly once. Repairs it if not
// (returns true when something was wrong).
bool storage_check_order() {
  bool inList[MAX_PRINTERS] = {};
  uint8_t fixed[MAX_PRINTERS], n = 0;
  bool bad = g_orderCount > MAX_PRINTERS;
  uint8_t cnt = min<uint8_t>(g_orderCount, MAX_PRINTERS);
  for (uint8_t i = 0; i < cnt; i++) {
    uint8_t s = g_order[i];
    if (s < MAX_PRINTERS && g_slots[s].used && !inList[s]) { fixed[n++] = s; inList[s] = true; }
    else bad = true;
  }
  for (uint8_t s = 0; s < MAX_PRINTERS; s++)
    if (g_slots[s].used && !inList[s]) { fixed[n++] = s; bad = true; }
  if (bad) {
    memcpy(g_order, fixed, n);
    g_orderCount = n;
    Serial.printf("[storage] display order was inconsistent, repaired (%u printers)\n", n);
  }
  return bad;
}

void storage_save_wifi() {
  if (g_demo) return;   // demo: never overwrite the real settings
  prefs.putString("ssid", g_set.ssid);
  prefs.putString("pass", g_set.pass);
  board_resync();
}

void storage_save_settings() {
  if (g_demo) return;   // demo: never overwrite the real settings
  prefs.putString("tz", g_set.tz);
  prefs.putUChar("saver", g_set.saverMin);
  prefs.putUShort("keep", g_set.finishKeepMin);
  prefs.putString("app", g_set.appName);
  board_resync();
}

void storage_save_printer(uint8_t slot) {
  if (g_demo) return;   // demo: never overwrite the real settings
  char k[4];
  keyFor(slot, k);
  PrinterConfig c;
  LOCK();
  c = g_slots[slot].cfg;
  UNLOCK();
  prefs.putBytes(k, &c, sizeof(c));
  board_resync();
}

void storage_delete_printer(uint8_t slot) {
  if (g_demo) return;   // demo: never overwrite the real settings
  char k[4];
  keyFor(slot, k);
  prefs.remove(k);
  board_resync();
}

void storage_set_demo(bool on) { prefs.putBool("demo", on); }

void storage_save_ack(uint8_t slot) {
  if (g_demo) return;
  char ak[6];
  snprintf(ak, sizeof(ak), "a%u", slot);
  prefs.putULong(ak, g_ack[slot]);
  board_resync();
}

void storage_save_order() {
  if (g_demo) return;   // demo: never overwrite the real settings
  storage_check_order();   // never store a broken list
  prefs.putBytes("order", g_order, g_orderCount);
  board_resync();
}

int printers_add(const PrinterConfig& c) {
  int slot = -1;
  LOCK();
  for (uint8_t i = 0; i < MAX_PRINTERS; i++) {
    if (!g_slots[i].used) { slot = i; break; }
  }
  if (slot >= 0) {
    g_slots[slot].cfg = c;
    g_slots[slot].gen++;
    g_slots[slot].used = true;
    g_state[slot] = PrinterState();
    g_order[g_orderCount++] = slot;
  }
  UNLOCK();
  if (slot >= 0) { storage_save_printer(slot); storage_save_order(); }
  return slot;
}

void printers_update(uint8_t slot, const PrinterConfig& c) {
  LOCK();
  g_slots[slot].cfg = c;
  g_slots[slot].gen++;
  UNLOCK();
  storage_save_printer(slot);
}

void printers_remove(uint8_t slot) {
  LOCK();
  g_slots[slot].used = false;
  g_slots[slot].gen++;
  g_state[slot] = PrinterState();
  uint8_t n = 0;
  for (uint8_t i = 0; i < g_orderCount; i++)
    if (g_order[i] != slot) g_order[n++] = g_order[i];
  g_orderCount = n;
  UNLOCK();
  storage_delete_printer(slot);
  storage_save_order();
  thumb_forget(slot);
}

// ---------------------------------------------------------------------
const char* stateLabel(JobState s) {
  switch (s) {
    case ST_IDLE:    return "IDLE";
    case ST_PREPARE: return "PREPARING";
    case ST_RUNNING: return "PRINTING";
    case ST_PAUSE:   return "PAUSED";
    case ST_FINISH:  return "FINISHED";
    case ST_FAILED:  return "FAILED";
    default:         return "OFFLINE";
  }
}

bool jobActive(JobState s) { return s == ST_PREPARE || s == ST_RUNNING || s == ST_PAUSE; }

const char* modelName(const char* code) {
  static const char* const MAP[][2] = {
    { "BL-P001", "X1 Carbon" }, { "BL-P002", "X1" }, { "C13", "X1E" },
    { "C11", "P1P" }, { "C12", "P1S" }, { "N1", "A1 mini" }, { "N2S", "A1" },
    { "O1D", "H2D" }, { "O1S", "H2S" }, { "N10", "H3C" },
  };
  if (!code || !code[0]) return "";
  for (auto& m : MAP)
    if (!strcmp(code, m[0])) return m[1];
  return code;
}

// "Benchy.gcode.3mf" -> "Benchy"
void cleanModelName(const char* in, char* out, size_t n) {
  static const char* const EXT[] = { "stl", "3mf", "gcode", "step", "stp", "obj", "amf", "ply" };
  strlcpy(out, in, n);
  bool cut = true;
  while (cut) {
    cut = false;
    char* dot = strrchr(out, '.');
    if (!dot || dot == out) break;
    for (const char* e : EXT) {
      if (strcasecmp(dot + 1, e) == 0) { *dot = 0; cut = true; break; }
    }
  }
}
