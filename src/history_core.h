// Driving history record format and helpers. Hardware independent, so the same code runs in
// the firmware and in the host test, and tools/bms_log.py reads the same layout.
//
// A log file is a 16 byte header followed by fixed 40 byte records, all little endian:
//   header: "GCB1", u16 record size, u16 version, u32 session number, u32 reserved
//   record: see HistRec. The last two bytes are a CRC-16/MODBUS of the first 38, so a record
//           torn by a power cut is detected and skipped instead of read as garbage.
#pragma once
#include <stdint.h>
#include "model.h"

const int HIST_REC_SIZE = 40;
const int HIST_HDR_SIZE = 16;
const int16_t HIST_NONE = -32768;  // a gap in a resampled power series

// flags
const uint8_t HF_VALID0 = 1, HF_VALID1 = 2, HF_LINKED = 4, HF_CHARGING = 8, HF_GPS = 16;

struct HistRec {
  uint32_t tMs = 0;        // milliseconds since boot
  uint32_t epoch = 0;      // UTC seconds since 1970, 0 = unknown (no clock yet)
  uint16_t volts[2] = {0, 0};  // x100
  int16_t amps[2] = {0, 0};    // x10, positive = discharging
  uint16_t soc[2] = {0, 0};    // x10
  int8_t tempC[2] = {0, 0};
  uint8_t flags = 0;
  uint8_t sats = 0;        // GPS satellites, reserved
  int32_t lat = 0, lon = 0;    // 1e-6 degrees, reserved for GPS
  uint16_t speed = 0;      // 0.1 km/h, reserved for GPS
  uint16_t heading = 0;    // 0.1 degrees, reserved for GPS
  uint16_t spare = 0;
};

void hist_pack_header(uint32_t session, uint8_t out[HIST_HDR_SIZE]);
bool hist_check_header(const uint8_t in[HIST_HDR_SIZE]);
void hist_pack(const HistRec &r, uint8_t out[HIST_REC_SIZE]);
bool hist_unpack(const uint8_t in[HIST_REC_SIZE], HistRec &r);  // false if the CRC does not match

// Builds a record from the live snapshot. Batteries without readings are marked invalid.
void hist_make(HistRec &r, const Snapshot &s, bool charging, uint32_t nowMs);

// How often to log right now, or 0 for "do not log" (no battery readings at all).
// Driving is logged often, charging less, and an idle cart rarely.
const uint32_t HIST_DRIVE_MS = 2000, HIST_CHARGE_MS = 10000, HIST_IDLE_MS = 30000;
uint32_t hist_interval_ms(const Snapshot &s, bool charging);

// Total power in watts of the batteries marked valid (positive = discharging).
float hist_watts(const HistRec &r);

// Turns the tail of a session into a power series: `slots` values, `slotMs` apart, the last
// one at the time of the final record, in tenths of a kW. A slot with no record within
// `maxHoldMs` before it is HIST_NONE. Returns how many slots hold real values.
int hist_resample(const HistRec *recs, int n, int16_t *out, int slots, uint32_t slotMs, uint32_t maxHoldMs);
