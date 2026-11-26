// Dashboard UI for a 320x240 landscape display. Hardware independent: it only
// reads the data model, so the same code runs on the device and in the desktop
// screenshot renderer.
//
// Pages (swipe, or tap the left/right half of the dot strip at the bottom):
//  - OVERVIEW: the Glance screen while driving or idle, replaced automatically by
//    the Charging screen while the cart is charging
//  - POWER: kW graph for the last 5 minutes
//  - DRIVE: summary of the drive in progress, or the last one, from the SD card history
//  - ALERTS: active alerts
//
// Behavior:
//  - a new alert (or one that gets more severe) jumps to the ALERTS page
//  - starting or stopping charging jumps back to OVERVIEW (unless a new alert wins)
//  - unacknowledged alerts flash; tapping an alert row mutes it
//  - after that the UI stays on whatever page you pick until the next event
#pragma once
#include "../model.h"

enum UiPage { PAGE_OVERVIEW = 0, PAGE_POWER = 1, PAGE_DRIVE = 2, PAGE_ALERTS = 3 };

void ui_init();
// Call at about 0.5 Hz (every 2 s) with fresh data. Each call adds one point to the
// power graph; the charging detection and time estimates assume that rate.
void ui_update(const Snapshot &s, const Alerts &alerts);
// Puts the end of the previous drive on the power graph (tenths of kW, -32768 = gap), ending
// just before now, with a short break between it and the live values. Call once after ui_init.
void ui_preload(const int16_t *tenthsKw, int n);
void ui_goto(int page);
int ui_page();
bool ui_charging();        // true while the Charging screen replaces the Glance screen
void ui_ack_row(int row);  // same as tapping that alert row
