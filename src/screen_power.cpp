#include "screen_power.h"

namespace {
// Unsigned subtraction keeps these correct across the 49 day millis() wrap.
uint32_t lastDraw = 0;        // last time the cart was pulling power
uint32_t lastAttention = 0;   // last touch, warning, or power-up
uint32_t lastChargeStart = 0; // when the charger was last plugged in
uint32_t aboveSince = 0;
bool above = false;
bool prevCharging = false;
uint64_t prevWarn = 0;  // bit per alert id that is a wake-worthy warning right now
bool isOn = true;
const char *lastEvent = "boot";
const char *reason = "boot";
}  // namespace

void screen_power_init(uint32_t now) {
  lastAttention = now;                    // power-up counts like a touch
  lastDraw = now - SP_IDLE_OFF_MS;        // expired
  lastChargeStart = now - SP_CHARGE_OFF_MS;
  aboveSince = 0;
  above = false;
  prevCharging = false;
  prevWarn = 0;
  isOn = true;
  lastEvent = reason = "boot";
}

bool screen_power_on() { return isOn; }
const char *screen_power_reason() { return reason; }

bool screen_power_step(uint32_t now, const Snapshot &s, const Alerts &al, bool charging, bool touched) {
  // Total discharge current. With no readings it counts as no draw, never as activity.
  float draw = 0;
  for (int i = 0; i < 2; i++)
    if (s.b[i].valid && s.b[i].amps > 0) draw += s.b[i].amps;

  if (touched) {
    lastAttention = now;
    lastEvent = "touch";
  }

  // Power draw: a sustained high draw wakes; a moderate draw keeps it on once it is on
  if (draw >= SP_WAKE_A) {
    if (!above) {
      above = true;
      aboveSince = now;
    }
    if (now - aboveSince >= SP_WAKE_HOLD_MS) {
      lastDraw = now;
      lastEvent = "cart drawing power";
    }
  } else {
    above = false;
    if (draw >= SP_KEEP_A && isOn) lastDraw = now;
  }

  // Plugging in the charger shows the charging screen for a while
  if (charging && !prevCharging) {
    lastChargeStart = now;
    lastEvent = "charging started";
  }
  prevCharging = charging;

  // A new warning or critical battery alert wakes the screen
  uint64_t warnNow = 0;
  for (int i = 0; i < al.count; i++)
    if (al.items[i].sev >= SEV_WARN && al.items[i].wake && al.items[i].id < ALERT_IDS) warnNow |= (uint64_t)1 << al.items[i].id;
  if (warnNow & ~prevWarn) {
    lastAttention = now;
    lastEvent = "new alert";
  }
  prevWarn = warnNow;

  bool on = (now - lastDraw) < SP_IDLE_OFF_MS || (now - lastAttention) < SP_TOUCH_HOLD_MS ||
            (charging && (now - lastChargeStart) < SP_CHARGE_OFF_MS);
  if (on && !isOn) reason = lastEvent;
  isOn = on;
  return isOn;
}
