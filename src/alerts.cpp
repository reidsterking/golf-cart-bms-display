#include "model.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

// Where the limits come from. "Listed" = the ratings retailers publish for the Epoch 48V 30Ah
// GC2 (not checked against an Epoch datasheet): 40 to 57.6 V, charge 30 A, charge 0 to 55 C,
// discharge 60 A continuous and 100 A for 10 s, discharge -20 to 60 C. "Ours" = a choice made
// here from typical lithium iron phosphate behaviour. Edit them in one place, below.
namespace {
const float SOC_WARN = 20, SOC_CRIT = 10;                  // ours
const float CHG_HOT_WARN = 45, CHG_HOT_CRIT = 55;          // C, crit is listed
const float HOT_WARN = 50, HOT_CRIT = 60;                  // C, crit is listed
const float COLD_WARN = -10, COLD_CRIT = -20;              // C, crit is listed
const float FREEZING = 0;                                  // C, no charging below (listed)
const float AMPS_WARN = 60, AMPS_CRIT = 100;               // per battery, discharge (listed)
const float CHG_AMPS_WARN = 32;                            // per battery, listed 30 plus margin
const float CELL_HIGH_WARN = 3.65f, CELL_HIGH_CRIT = 3.75f;  // ours
const float CELL_LOW_WARN = 2.80f, CELL_LOW_CRIT = 2.50f;    // ours
const float SPREAD_WARN = 0.10f, SPREAD_CRIT = 0.30f;        // ours, only meaningful near rest
const float PACK_HIGH_WARN = 58.4f, PACK_HIGH_CRIT = 60.0f;  // ours, above the listed 57.6
const float PACK_LOW_WARN = 44.8f, PACK_LOW_CRIT = 42.0f;    // ours, above the listed 40
const float SOC_GAP_WARN = 10;                               // percent between the batteries, ours
const float REST_A = 2.0f;                                   // "near rest"

const uint32_t SHOW_AFTER_MS = 5000;    // condition must hold this long to appear
const uint32_t CLEAR_AFTER_MS = 10000;  // and be gone this long to disappear
// Longer holds where a normal drive would otherwise set things off.
const uint32_t AMPS_HOLD_MS = 30000, PEAK_HOLD_MS = 10000, SAG_HOLD_MS = 10000, SPREAD_HOLD_MS = 30000;
const uint32_t BADDATA_HOLD_MS = 12000;  // more than one 5 s poll, so a single bad reply is ignored

// Add new metrics at the end: an alert's id is metric * 2 + battery.
enum Metric {
  M_SOC, M_HOT, M_COLD_CHARGE, M_CURRENT, M_FULL, M_NODATA, M_LINK, M_SD,
  M_CHG_CURRENT, M_CELL_HIGH, M_CELL_LOW, M_CELL_SPREAD, M_PACK_HIGH, M_PACK_LOW, M_COLD, M_COLD_IDLE,
  M_BADDATA, M_SOC_GAP, M_SD_LOW, M_BOOT, M_MEMORY, M_COUNT
};
static_assert(M_COUNT * 2 <= ALERT_IDS, "alert ids no longer fit");

const int KEEP = -1;  // "can not tell right now": leave the alert as it is

// Levels: 0 none, 1 info, 2 warn, 3 critical
struct Slot {
  uint8_t shown = 0;
  uint8_t above = 0;           // bit l set: the candidate is at level l or higher
  bool clearing = false;
  uint32_t since[3] = {0, 0, 0};  // and has been since then (levels 1 to 3)
  uint32_t clearSince = 0;
  // The last readings that were true, kept so the wording holds while the alert is clearing.
  float x = 0, y = 0;
  uint8_t n = 0;
};
Slot slots[M_COUNT][2];
bool everLinked = false;

bool charging(const Battery &b) { return b.amps < -1.0f; }
float coldest(const Battery &b) { return b.tempMinC < b.tempC ? b.tempMinC : b.tempC; }
int above(float v, float warn, float crit) { return v > crit ? 3 : (v > warn ? 2 : 0); }
int below(float v, float warn, float crit) { return v < crit ? 3 : (v < warn ? 2 : 0); }

int candidate(int m, const Snapshot &s, int i) {
  const Battery &b = s.b[i];
  bool anyValid = s.b[0].valid || s.b[1].valid;
  // Things that are not about one battery only use slot 0.
  switch (m) {
    case M_LINK: return (i == 0 && (!s.linked || !anyValid)) ? 2 : 0;
    case M_SD: return (i == 0 && s.sdState == 2) ? 1 : 0;
    case M_SD_LOW: return (i == 0 && s.sdState == 1 && s.sdLow) ? 1 : 0;
    case M_BOOT: return (i == 0 && s.bootFault) ? 1 : 0;
    case M_MEMORY: return (i == 0 && s.lowMemory) ? 2 : 0;
    case M_SOC_GAP: {
      if (i != 0 || !s.b[0].valid || !s.b[1].valid) return 0;
      if (fabsf(s.b[0].amps) > REST_A || fabsf(s.b[1].amps) > REST_A) return KEEP;
      return fabsf(s.b[0].soc - s.b[1].soc) > SOC_GAP_WARN ? 2 : 0;
    }
    case M_BADDATA: return b.badData ? 2 : 0;
    case M_NODATA: return (s.linked && anyValid && !b.valid) ? 2 : 0;
  }
  if (!b.valid) return 0;
  if (!b.tempsValid && (m == M_HOT || m == M_COLD_CHARGE || m == M_COLD_IDLE || m == M_COLD)) return 0;
  switch (m) {
    case M_SOC: return below(b.soc, SOC_WARN, SOC_CRIT);
    case M_HOT: return charging(b) ? above(b.tempC, CHG_HOT_WARN, CHG_HOT_CRIT) : above(b.tempC, HOT_WARN, HOT_CRIT);
    case M_COLD_CHARGE: return (coldest(b) < FREEZING && charging(b)) ? 3 : 0;
    case M_COLD_IDLE: return (coldest(b) < FREEZING && coldest(b) >= COLD_WARN && !charging(b)) ? 1 : 0;
    case M_COLD: return charging(b) ? 0 : below(coldest(b), COLD_WARN, COLD_CRIT);
    case M_CURRENT: return above(b.amps, AMPS_WARN, AMPS_CRIT);
    case M_CHG_CURRENT: return -b.amps > CHG_AMPS_WARN ? 2 : 0;
    case M_FULL: return (b.soc >= 99 && b.amps < -0.5f) ? 1 : 0;
    case M_CELL_HIGH: return b.cellsValid ? above(b.cellMaxV, CELL_HIGH_WARN, CELL_HIGH_CRIT) : 0;
    case M_CELL_LOW: return b.cellsValid ? below(b.cellMinV, CELL_LOW_WARN, CELL_LOW_CRIT) : 0;
    case M_CELL_SPREAD:
      if (!b.cellsValid) return 0;
      // Under load and near full the cells spread apart normally, so only judge at rest.
      if (fabsf(b.amps) > REST_A || b.soc >= 95) return KEEP;
      return above(b.cellMaxV - b.cellMinV, SPREAD_WARN, SPREAD_CRIT);
    case M_PACK_HIGH: return above(b.volts, PACK_HIGH_WARN, PACK_HIGH_CRIT);
    case M_PACK_LOW: return below(b.volts, PACK_LOW_WARN, PACK_LOW_CRIT);
  }
  return 0;
}

uint32_t holdMs(int m, int level) {
  if (m == M_CURRENT) return level == 3 ? PEAK_HOLD_MS : AMPS_HOLD_MS;
  if (m == M_CHG_CURRENT || m == M_CELL_LOW || m == M_PACK_LOW) return SAG_HOLD_MS;
  if (m == M_CELL_SPREAD || m == M_SOC_GAP) return SPREAD_HOLD_MS;
  if (m == M_BADDATA) return BADDATA_HOLD_MS;
  return SHOW_AFTER_MS;
}

// Battery conditions switch the screen on. The display's own problems do not.
bool wakes(int m) {
  switch (m) {
    case M_NODATA: case M_LINK: case M_SD: case M_SD_LOW: case M_BOOT: case M_MEMORY: case M_BADDATA: case M_SOC_GAP:
      return false;
    default: return true;
  }
}

// The numbers behind a message: x and y are readings, n is a cell number or a variant.
void remember(int m, int i, const Snapshot &s, Slot &sl) {
  const Battery &b = s.b[i];
  switch (m) {
    case M_SOC: sl.x = b.soc; break;
    case M_HOT: sl.x = b.tempC; sl.n = charging(b); break;
    case M_COLD_CHARGE: case M_COLD_IDLE: case M_COLD: sl.x = coldest(b); break;
    case M_CURRENT: case M_CHG_CURRENT: sl.x = fabsf(b.amps); break;
    case M_CELL_HIGH: sl.x = b.cellMaxV; sl.n = b.cellMaxNo; break;
    case M_CELL_LOW: sl.x = b.cellMinV; sl.n = b.cellMinNo; break;
    case M_CELL_SPREAD: sl.x = b.cellMaxV - b.cellMinV; break;
    case M_PACK_HIGH: case M_PACK_LOW: sl.x = b.volts; break;
    case M_SOC_GAP: sl.x = s.b[0].soc; sl.y = s.b[1].soc; break;
    case M_LINK: sl.n = s.linked ? 0 : (everLinked ? 1 : 2); break;
    case M_BOOT: sl.n = s.bootFault; break;
  }
}

// Keep every message under 37 characters so it fits one row.
void describe(int m, int i, const Slot &sl, char *out, size_t n) {
  int id = i + 1;
  bool crit = sl.shown == 3;
  float x = sl.x;
  const char *F = "\xC2\xB0" "F";
  switch (m) {
    case M_SOC: snprintf(out, n, crit ? "BAT %d: Critically low, %.0f%%" : "BAT %d: Low charge, %.0f%%", id, x); break;
    case M_HOT:
      if (sl.n) snprintf(out, n, crit ? "BAT %d: Too hot to charge, %.0f%s" : "BAT %d: Hot while charging, %.0f%s", id, cToF(x), F);
      else snprintf(out, n, crit ? "BAT %d: Overheating, %.0f%s" : "BAT %d: Running hot, %.0f%s", id, cToF(x), F);
      break;
    case M_COLD_CHARGE: snprintf(out, n, "BAT %d: Charging when frozen, %.0f%s", id, cToF(x), F); break;
    case M_COLD_IDLE: snprintf(out, n, "BAT %d: Too cold to charge, %.0f%s", id, cToF(x), F); break;
    case M_COLD: snprintf(out, n, crit ? "BAT %d: Too cold to drive, %.0f%s" : "BAT %d: Very cold, %.0f%s", id, cToF(x), F); break;
    case M_CURRENT: snprintf(out, n, crit ? "BAT %d: Current over limit, %.0f A" : "BAT %d: High current, %.0f A", id, x); break;
    case M_CHG_CURRENT: snprintf(out, n, "BAT %d: Charging too fast, %.0f A", id, x); break;
    case M_FULL: snprintf(out, n, "BAT %d: Full, unplug the charger", id); break;
    case M_CELL_HIGH: snprintf(out, n, "BAT %d: Cell %u overvoltage, %.2f V", id, sl.n, x); break;
    case M_CELL_LOW: snprintf(out, n, "BAT %d: Cell %u low, %.2f V", id, sl.n, x); break;
    case M_CELL_SPREAD: snprintf(out, n, "BAT %d: Cells uneven, %.2f V apart", id, x); break;
    case M_PACK_HIGH: snprintf(out, n, "BAT %d: Overvoltage, %.1f V", id, x); break;
    case M_PACK_LOW: snprintf(out, n, "BAT %d: Undervoltage, %.1f V", id, x); break;
    case M_BADDATA: snprintf(out, n, "BAT %d: Unreadable data", id); break;
    case M_NODATA: snprintf(out, n, "BAT %d: No readings", id); break;
    case M_SOC_GAP: snprintf(out, n, "Batteries uneven: %.0f%% and %.0f%%", x, sl.y); break;
    case M_LINK:
      snprintf(out, n, "%s", sl.n == 0 ? "Module linked, no readings yet" : (sl.n == 1 ? "Bluetooth connection lost" : "Bluetooth module not found"));
      break;
    case M_SD: snprintf(out, n, "SD card problem, history not saving"); break;
    case M_SD_LOW: snprintf(out, n, "SD card almost full"); break;
    case M_BOOT:
      snprintf(out, n, "%s", sl.n == 3 ? "Display restarted: power dipped" : (sl.n == 2 ? "Display restarted: it froze" : "Display restarted after a crash"));
      break;
    case M_MEMORY: snprintf(out, n, "Display is low on memory"); break;
  }
}
// The code shown beside each message. Keep docs/ERRORS.md in step with this.
void codeFor(int m, const Slot &sl, char *out, size_t n) {
  int crit = sl.shown == 3 ? 1 : 0;
  const char *group = "?";
  int no = 0;
  switch (m) {
    case M_SOC: group = "C"; no = 1 + crit; break;
    case M_FULL: group = "C"; no = 3; break;
    case M_SOC_GAP: group = "C"; no = 4; break;
    case M_HOT: group = "T"; no = (sl.n ? 3 : 1) + crit; break;  // n: charging
    case M_COLD: group = "T"; no = 5 + crit; break;
    case M_COLD_IDLE: group = "T"; no = 7; break;
    case M_COLD_CHARGE: group = "T"; no = 8; break;
    case M_CURRENT: group = "A"; no = 1 + crit; break;
    case M_CHG_CURRENT: group = "A"; no = 3; break;
    case M_CELL_HIGH: group = "V"; no = 1 + crit; break;
    case M_CELL_LOW: group = "V"; no = 3 + crit; break;
    case M_CELL_SPREAD: group = "V"; no = 5 + crit; break;
    case M_PACK_HIGH: group = "V"; no = 7 + crit; break;
    case M_PACK_LOW: group = "V"; no = 9 + crit; break;
    case M_LINK: group = "L"; no = sl.n == 2 ? 1 : (sl.n == 1 ? 2 : 3); break;  // never found, lost, silent
    case M_NODATA: group = "L"; no = 4; break;
    case M_BADDATA: group = "L"; no = 5; break;
    case M_SD: group = "D"; no = 1; break;
    case M_SD_LOW: group = "D"; no = 2; break;
    case M_BOOT: group = "D"; no = sl.n == 3 ? 5 : (sl.n == 2 ? 4 : 3); break;  // power dip, froze, crash
    case M_MEMORY: group = "D"; no = 6; break;
  }
  snprintf(out, n, "%s%d", group, no);
}
}  // namespace

void alerts_reset() {
  for (int m = 0; m < M_COUNT; m++)
    for (int i = 0; i < 2; i++) slots[m][i] = Slot();
  everLinked = false;
}

void alerts_eval(const Snapshot &s, Alerts &out, uint32_t nowMs) {
  out.count = 0;
  if (s.linked) everLinked = true;
  for (int m = 0; m < M_COUNT; m++) {
    for (int i = 0; i < 2; i++) {
      Slot &sl = slots[m][i];
      int cand = candidate(m, s, i);
      if (cand == KEEP) {  // hold the alert, and do not count this time towards a new one
        sl.above = 0;
        sl.clearing = false;
        continue;
      }
      int held = 0;  // highest level that has lasted long enough
      for (int l = 1; l <= 3; l++) {
        uint8_t bit = 1 << l;
        if (cand < l) {
          sl.above &= ~bit;
          continue;
        }
        if (!(sl.above & bit)) {
          sl.above |= bit;
          sl.since[l - 1] = nowMs;
        }
        if (nowMs - sl.since[l - 1] >= holdMs(m, l)) held = l;
      }
      if (held > sl.shown) sl.shown = held;
      if (cand >= sl.shown) {
        sl.clearing = false;
      } else if (!sl.clearing) {
        sl.clearing = true;
        sl.clearSince = nowMs;
      } else if (nowMs - sl.clearSince >= CLEAR_AFTER_MS) {
        sl.shown = cand;
        sl.clearing = false;
      }
      // Take new readings only while they still meet the level being shown.
      if (sl.shown && cand >= sl.shown) remember(m, i, s, sl);
    }
  }
  // Most severe first
  for (int level = 3; level >= 1; level--) {
    for (int m = 0; m < M_COUNT; m++) {
      for (int i = 0; i < 2; i++) {
        if (slots[m][i].shown != level || out.count >= ALERT_MAX_ITEMS) continue;
        Alert &a = out.items[out.count++];
        a.id = (uint8_t)(m * 2 + i);
        a.sev = (Severity)(level - 1);
        a.wake = wakes(m);
        codeFor(m, slots[m][i], a.code, sizeof(a.code));
        describe(m, i, slots[m][i], a.text, sizeof(a.text));
      }
    }
  }
}
