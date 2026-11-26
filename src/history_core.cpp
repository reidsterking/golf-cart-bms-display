#include "history_core.h"
#include <math.h>
#include <string.h>

namespace {
uint16_t crc16(const uint8_t *d, int n) {
  uint16_t crc = 0xFFFF;
  for (int i = 0; i < n; i++) {
    crc ^= d[i];
    for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}
void put16(uint8_t *p, uint16_t v) { p[0] = v & 0xFF; p[1] = v >> 8; }
void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (v >> (8 * i)) & 0xFF; }
uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
}  // namespace

void hist_pack_header(uint32_t session, uint8_t out[HIST_HDR_SIZE]) {
  memset(out, 0, HIST_HDR_SIZE);
  memcpy(out, "GCB1", 4);
  put16(out + 4, HIST_REC_SIZE);
  put16(out + 6, 1);
  put32(out + 8, session);
}

bool hist_check_header(const uint8_t in[HIST_HDR_SIZE]) {
  return memcmp(in, "GCB1", 4) == 0 && get16(in + 4) == HIST_REC_SIZE;
}

void hist_pack(const HistRec &r, uint8_t out[HIST_REC_SIZE]) {
  memset(out, 0, HIST_REC_SIZE);
  put32(out + 0, r.tMs);
  put32(out + 4, r.epoch);
  for (int i = 0; i < 2; i++) {
    put16(out + 8 + 2 * i, r.volts[i]);
    put16(out + 12 + 2 * i, (uint16_t)r.amps[i]);
    put16(out + 16 + 2 * i, r.soc[i]);
    out[20 + i] = (uint8_t)r.tempC[i];
  }
  out[22] = r.flags;
  out[23] = r.sats;
  put32(out + 24, (uint32_t)r.lat);
  put32(out + 28, (uint32_t)r.lon);
  put16(out + 32, r.speed);
  put16(out + 34, r.heading);
  put16(out + 36, r.spare);
  put16(out + 38, crc16(out, 38));
}

bool hist_unpack(const uint8_t in[HIST_REC_SIZE], HistRec &r) {
  if (crc16(in, 38) != get16(in + 38)) return false;
  r.tMs = get32(in + 0);
  r.epoch = get32(in + 4);
  for (int i = 0; i < 2; i++) {
    r.volts[i] = get16(in + 8 + 2 * i);
    r.amps[i] = (int16_t)get16(in + 12 + 2 * i);
    r.soc[i] = get16(in + 16 + 2 * i);
    r.tempC[i] = (int8_t)in[20 + i];
  }
  r.flags = in[22];
  r.sats = in[23];
  r.lat = (int32_t)get32(in + 24);
  r.lon = (int32_t)get32(in + 28);
  r.speed = get16(in + 32);
  r.heading = get16(in + 34);
  r.spare = get16(in + 36);
  return true;
}

namespace {
int16_t clampS16(float v) { return v > 32767 ? 32767 : (v < -32767 ? -32767 : (int16_t)lroundf(v)); }
uint16_t clampU16(float v) { return v < 0 ? 0 : (v > 65535 ? 65535 : (uint16_t)lroundf(v)); }
}  // namespace

void hist_make(HistRec &r, const Snapshot &s, bool charging, uint32_t nowMs) {
  r = HistRec();
  r.tMs = nowMs;
  for (int i = 0; i < 2; i++) {
    const Battery &b = s.b[i];
    if (!b.valid) continue;
    r.flags |= i ? HF_VALID1 : HF_VALID0;
    r.volts[i] = clampU16(b.volts * 100.0f);
    r.amps[i] = clampS16(b.amps * 10.0f);
    r.soc[i] = clampU16(b.soc * 10.0f);
    float t = b.tempC < -127 ? -127 : (b.tempC > 127 ? 127 : b.tempC);
    r.tempC[i] = (int8_t)lroundf(t);
  }
  if (s.linked) r.flags |= HF_LINKED;
  if (charging) r.flags |= HF_CHARGING;
}

uint32_t hist_interval_ms(const Snapshot &s, bool charging) {
  float draw = 0;
  bool any = false;
  for (int i = 0; i < 2; i++) {
    if (!s.b[i].valid) continue;
    any = true;
    draw += fabsf(s.b[i].amps);
  }
  if (!any) return 0;
  if (charging) return HIST_CHARGE_MS;
  return draw >= 0.5f ? HIST_DRIVE_MS : HIST_IDLE_MS;
}

float hist_watts(const HistRec &r) {
  float w = 0;
  for (int i = 0; i < 2; i++)
    if (r.flags & (i ? HF_VALID1 : HF_VALID0)) w += (r.volts[i] / 100.0f) * (r.amps[i] / 10.0f);
  return w;
}

int hist_resample(const HistRec *recs, int n, int16_t *out, int slots, uint32_t slotMs, uint32_t maxHoldMs) {
  for (int k = 0; k < slots; k++) out[k] = HIST_NONE;
  // Only records with at least one valid battery carry a power reading.
  int real = 0;
  if (n <= 0) return 0;
  uint32_t tEnd = recs[n - 1].tMs;
  int j = 0;  // newest record not after the slot time
  for (int k = 0; k < slots; k++) {
    uint32_t back = (uint32_t)(slots - 1 - k) * slotMs;
    if (back > tEnd) continue;  // before the session started
    uint32_t t = tEnd - back;
    while (j + 1 < n && recs[j + 1].tMs <= t) j++;
    if (recs[j].tMs > t) continue;
    if (t - recs[j].tMs > maxHoldMs) continue;
    if (!(recs[j].flags & (HF_VALID0 | HF_VALID1))) continue;
    out[k] = (int16_t)lroundf(hist_watts(recs[j]) / 100.0f);
    real++;
  }
  return real;
}
