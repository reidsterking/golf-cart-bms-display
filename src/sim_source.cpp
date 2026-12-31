#include "sim_source.h"
#include <math.h>
#include <string.h>

static void fill(Battery &b, const char *serial, float soc, float amps, float tempC) {
  b.valid = true;
  strncpy(b.serial, serial, sizeof(b.serial) - 1);
  b.soc = soc;
  b.amps = amps;
  b.tempC = tempC;
  b.volts = 49.6f + soc * 0.033f - amps * 0.02f + (amps < 0 ? 3.0f : 0.0f);
  b.remainingAh = b.capacityAh * soc / 100.0f;
}

// Fake serials so a demo can never be mistaken for real modules.
static const char *SN1 = "DEMO00000001";
static const char *SN2 = "DEMO00000002";
static const char *MOD = "DEMO0000";

// Example drive summaries for design screenshots only. The real build fills these from the
// SD card history, and the demo build labels everything DEMO DATA.
static void demoDrive(Snapshot &s, bool live) {
  DriveSummary &d = s.drive;
  d.valid = true;
  d.live = live;
  d.wh = 171;
  d.minutes = 5.3f;
  d.socStart = 76.5f;
  d.socEnd = 70.5f;
  d.peakKw = 10.98f;
  d.hardShare = 0.81f;
  d.sagV = 3.7f;
  d.sagA = 226;
  d.maxTempC = 42;
}

void sim_scenario(Snapshot &s, int id) {
  s.demo = true;
  s.linked = true;
  strncpy(s.module, MOD, sizeof(s.module) - 1);
  switch (id) {
    case 0:
      fill(s.b[0], SN1, 78, 14.2f, 27);
      fill(s.b[1], SN2, 74, 13.1f, 29);
      demoDrive(s, true);
      break;
    case 1:
      fill(s.b[0], SN1, 99, -8.0f, 26);
      fill(s.b[1], SN2, 99, -7.5f, 27);
      break;
    case 2:
      fill(s.b[0], SN1, 17, 45.0f, 47);
      fill(s.b[1], SN2, 9, 52.0f, 57);
      demoDrive(s, false);
      break;
    case 3:
      fill(s.b[0], SN1, 61, 6.0f, 25);
      s.b[1] = Battery();
      break;
    case 4:  // the real build today: module linked, no decoder yet
      s.demo = false;
      strncpy(s.module, "GC2RB48300087", sizeof(s.module) - 1);
      break;
    case 5:  // the real build with the module not found
      s.demo = false;
      s.linked = false;
      s.module[0] = 0;
      s.sdState = 2;  // also shows the "no SD card" case on the Drive page
      break;
    case 6:  // charging, one third full
      fill(s.b[0], SN1, 34, -7.5f, 22);
      fill(s.b[1], SN2, 35, -7.4f, 22);
      break;
    case 7:  // parked and idle
      fill(s.b[0], SN1, 62, 0.1f, 23);
      fill(s.b[1], SN2, 63, 0.2f, 23);
      demoDrive(s, false);
      break;
    case 8:  // many alerts at once, to check the list and the "more" row
      fill(s.b[0], SN1, 8, 110.0f, 62);
      fill(s.b[1], SN2, 17, 95.0f, 52);
      for (int i = 0; i < 2; i++) {
        Battery &b = s.b[i];
        b.cellsValid = true;
        b.cellMinV = i ? 2.75f : 2.41f;
        b.cellMaxV = 3.31f;
        b.cellMinNo = i ? 12 : 16;
        b.cellMaxNo = 2;
      }
      s.sdState = 2;
      break;
  }
}

void sim_step(Snapshot &s, uint32_t nowMs) {
  static float soc = 92;
  static uint32_t last = 0;
  float t = nowMs / 1000.0f;
  float dt = (nowMs - last) / 1000.0f;
  last = nowMs;

  float total = 22 + 18 * sinf(t / 7) + 12 * sinf(t / 2.1f);
  if (total < -10) total = -10;
  float split[2] = {0.52f, 0.48f};

  soc -= (total * split[0]) * dt / 3600.0f / 30.0f * 100.0f * 40.0f;  // 40x time lapse
  if (soc < 6) soc = 95;

  s.demo = true;
  s.linked = true;
  strncpy(s.module, MOD, sizeof(s.module) - 1);
  for (int i = 0; i < 2; i++) {
    float amps = total * split[i];
    fill(s.b[i], i ? SN2 : SN1, soc - (i ? 1.5f : 0), amps, 24 + 0.10f * fabsf(amps) + 2 * i + 3 * sinf(t / 60));
  }
}
