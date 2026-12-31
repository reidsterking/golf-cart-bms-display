// Driving history on the microSD card. Every session (power-up) writes its own file in /bms,
// one fixed size record every few seconds, flushed as it goes, so a power cut loses at most
// the last couple of seconds. The newest records are also how the Power page gets its
// "last 5 minutes" back after the display was off.
#pragma once
#include <stdint.h>
#include "model.h"

enum HistState : uint8_t {
  HS_OFF = 0,      // history is not part of this build
  HS_LOGGING = 1,  // card is working, records are being saved
  HS_PROBLEM = 2   // no card, or writing failed; retries every 10 s
};

void history_begin();  // mounts the card, reads the previous drive, starts a new session file and the writer task
// Fills `out` with the last `slots` power values of the previous session, 2 s apart, in
// tenths of kW (-32768 = gap). Returns how many are real values, 0 when there is no history.
int history_preload(int16_t *out, int slots);
// Call about every 2 s with fresh data. Decides by itself whether a record is due.
void history_log(const Snapshot &s, bool charging, uint32_t nowMs);
// The drive in progress (once it has lasted a minute) or the last finished one, from the log.
void history_drive(DriveSummary &out);
uint8_t history_state();
bool history_card_low();  // under 200 MB free, checked at power up
