// Decides when the screen backlight should be on. Hardware independent.
//
// The screen is on while any of these hold:
//  - the cart is pulling power (it goes off SP_IDLE_OFF_MS after the draw stops)
//  - you touched it, or it just powered up, or a new battery warning appeared
//    (it goes off SP_TOUCH_HOLD_MS after the last of those)
//  - the charger was just plugged in (it goes off SP_CHARGE_OFF_MS later)
#pragma once
#include <stdint.h>
#include "model.h"

// Power draw is the total discharge current of both batteries.
const float SP_WAKE_A = 4.0f;           // at least this much, held for SP_WAKE_HOLD_MS, wakes the screen
const uint32_t SP_WAKE_HOLD_MS = 1000;  // so a very short blip does not light it up
const float SP_KEEP_A = 2.5f;           // while on, this much keeps it on
const uint32_t SP_IDLE_OFF_MS = 5UL * 1000;      // minimal power for this long turns it off
const uint32_t SP_TOUCH_HOLD_MS = 30UL * 1000;   // after a touch, a new warning, or power-up
const uint32_t SP_CHARGE_OFF_MS = 180UL * 1000;  // after plugging in the charger

// Warnings that wake the screen: battery warnings and criticals. Info alerts (like "full")
// and the link alerts (module not found, no readings) never wake it.
const int SP_MAX_WAKE_ALERT_ID = 9;

void screen_power_init(uint32_t nowMs);
// Call every loop. `charging` is the UI's charging state, `touched` is true while a finger is
// down. Returns true when the screen should be on.
bool screen_power_step(uint32_t nowMs, const Snapshot &s, const Alerts &al, bool charging, bool touched);
bool screen_power_on();
const char *screen_power_reason();  // what last woke it, for the serial log
