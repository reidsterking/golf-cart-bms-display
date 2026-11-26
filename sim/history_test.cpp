// Host test for the history record format and the power resampling.
// Run: pio run -e native-history-test && .pio/build/native-history-test/program
#include <stdio.h>
#include <string.h>
#include "../src/history_core.h"

static int failures = 0;
static void expect(const char *what, bool ok) {
  printf("%s %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok) failures++;
}

static Snapshot snap(float a0, float a1, bool v1 = true) {
  Snapshot s;
  s.linked = true;
  for (int i = 0; i < 2; i++) {
    s.b[i].valid = i == 0 || v1;
    s.b[i].volts = 52.5f;
    s.b[i].soc = 61.5f;
    s.b[i].tempC = 23.4f;
    s.b[i].amps = i ? a1 : a0;
  }
  return s;
}

int main() {
  // Header round trip
  uint8_t hdr[HIST_HDR_SIZE];
  hist_pack_header(42, hdr);
  expect("header is recognized", hist_check_header(hdr));
  hdr[0] = 'X';
  expect("a wrong header is rejected", !hist_check_header(hdr));

  // Record round trip, including a discharge, a charge and a negative temperature
  HistRec r;
  hist_make(r, snap(-8.2f, 12.5f), true, 123456);
  r.tempC[0] = -5;
  r.lat = -33123456;
  r.lon = 151654321;
  r.epoch = 1767225600;
  uint8_t buf[HIST_REC_SIZE];
  hist_pack(r, buf);
  HistRec q;
  expect("a good record unpacks", hist_unpack(buf, q));
  expect("time and clock survive", q.tMs == 123456 && q.epoch == 1767225600);
  expect("volts and soc survive", q.volts[0] == 5250 && q.soc[1] == 615);
  expect("signed current survives", q.amps[0] == -82 && q.amps[1] == 125);
  expect("negative temperature survives", q.tempC[0] == -5 && q.tempC[1] == 23);
  expect("position survives", q.lat == -33123456 && q.lon == 151654321);
  expect("flags survive", (q.flags & HF_CHARGING) && (q.flags & HF_LINKED) && (q.flags & HF_VALID0) && (q.flags & HF_VALID1));

  // A torn record (power cut mid write) must be rejected
  buf[10] ^= 0x40;
  expect("a damaged record is rejected", !hist_unpack(buf, q));
  uint8_t zeros[HIST_REC_SIZE] = {0};
  expect("an erased record is rejected", !hist_unpack(zeros, q));

  // A battery with no readings is marked invalid and carries no power
  HistRec one;
  hist_make(one, snap(10, 0, false), false, 1000);
  expect("missing battery is flagged", (one.flags & HF_VALID0) && !(one.flags & HF_VALID1));
  expect("power counts only the valid battery", (int)(hist_watts(one) + 0.5f) == 525);

  // Logging rate
  expect("driving logs every 2 s", hist_interval_ms(snap(15, 15), false) == HIST_DRIVE_MS);
  expect("charging logs every 10 s", hist_interval_ms(snap(-8, -8), true) == HIST_CHARGE_MS);
  expect("idle logs every 30 s", hist_interval_ms(snap(0.1f, 0.2f), false) == HIST_IDLE_MS);
  Snapshot none;
  expect("no readings logs nothing", hist_interval_ms(none, false) == 0);

  // Resample: 400 records 2 s apart, constant 1 kW, then a gap of 60 s, then 10 more at 2 kW
  static HistRec recs[500];
  int n = 0;
  for (int k = 0; k < 100; k++) {
    hist_make(recs[n], snap(9.5f, 9.5f), false, k * 2000);  // about 1.0 kW
    n++;
  }
  uint32_t t = 200000 + 60000;
  for (int k = 0; k < 10; k++) {
    hist_make(recs[n], snap(19.0f, 19.0f), false, t + k * 2000);  // about 2.0 kW
    n++;
  }
  int16_t out[150];
  int real = hist_resample(recs, n, out, 150, 2000, 40000);
  expect("last slot holds the final record power", out[149] == 20);
  expect("a slot more than 40 s into the gap is empty", out[149 - 15] == HIST_NONE);
  expect("a slot just after the gap starts is bridged", out[149 - 40] == 10);
  expect("a slot before the gap holds the earlier power", out[149 - 10 - 60] == 10);
  expect("real count excludes gaps", real > 60 && real < 150);

  // Short session: slots before it started are empty
  int16_t out2[150];
  int real2 = hist_resample(recs, 5, out2, 150, 2000, 40000);
  expect("a 5 record session fills about 5 slots", real2 >= 4 && real2 <= 6);
  expect("slots before the session are empty", out2[0] == HIST_NONE);

  // Sparse idle records (30 s apart) still fill the graph within the hold time
  static HistRec idle[20];
  for (int k = 0; k < 20; k++) hist_make(idle[k], snap(0.1f, 0.1f), false, k * 30000);
  int16_t out3[150];
  int real3 = hist_resample(idle, 20, out3, 150, 2000, 40000);
  expect("sparse records fill the graph", real3 == 150 || real3 > 140);

  // ---- Drive tracker on a real drive recorded from the cart (sim/fixtures/drive_real.bin).
  // Reference numbers come from tools/bms_log.py (a separate Python implementation of the same
  // rules) run over the same file: 171 Wh in 5.3 min, peak 10.98 kW, SOC 76.5 to 70.5,
  // 81% of the energy above 3 kW, voltage sag 3.66 V at 226 A.
  {
    FILE *f = fopen("sim/fixtures/drive_real.bin", "rb");
    expect("real drive file opens (run from the project folder)", f != nullptr);
    if (f) {
      uint8_t h[HIST_HDR_SIZE];
      expect("real file header", fread(h, 1, sizeof h, f) == sizeof h && hist_check_header(h));
      DriveTracker tr;
      uint8_t b[HIST_REC_SIZE];
      int n = 0;
      while (fread(b, 1, sizeof b, f) == sizeof b) {
        HistRec r;
        if (hist_unpack(b, r)) {
          tr.feed(r);
          n++;
        }
      }
      fclose(f);
      tr.finish();
      expect("all 125 records are readable", n == 125);
      DriveSummary d;
      drive_summary(tr, d);
      printf("     real drive: %.1f Wh, %.1f min, peak %.2f kW, soc %.1f>%.1f, hard %.0f%%, sag %.2f V at %.0f A, %.0f C\n", d.wh,
             d.minutes, d.peakKw, d.socStart, d.socEnd, d.hardShare * 100, d.sagV, d.sagA, d.maxTempC);
      expect("a finished drive is found", d.valid && !d.live);
      expect("energy matches the reference (within 3 Wh)", d.wh > 168 && d.wh < 174);
      expect("peak power matches", d.peakKw > 10.9 && d.peakKw < 11.1);
      expect("soc start and end match", d.socStart > 76 && d.socStart < 77 && d.socEnd > 70 && d.socEnd < 71);
      expect("hard accel share matches (within 2 points)", d.hardShare > 0.79 && d.hardShare < 0.83);
      expect("sag matches", d.sagV > 3.5 && d.sagV < 3.8 && d.sagA > 215 && d.sagA < 235);
    }
  }

  // Drive segmentation with synthetic records: two drives 20 min apart, then charging.
  {
    DriveTracker tr;
    HistRec r;
    uint32_t t = 0;
    auto feed = [&](float a, bool chg) {
      hist_make(r, snap(a, a), chg, t);
      tr.feed(r);
      t += 2000;
    };
    for (int k = 0; k < 10; k++) feed(0.1f, false);     // parked
    for (int k = 0; k < 60; k++) feed(30.0f, false);    // drive 1: 2 min, 3.2 kW
    DriveSummary d;
    drive_summary(tr, d);
    expect("a drive in progress shows as live after a minute", d.valid && d.live);
    for (int k = 0; k < 400; k++) feed(0.1f, false);    // 13 min idle, drive 1 ends
    for (int k = 0; k < 20; k++) feed(25.0f, false);    // 40 s of driving: too short to count
    drive_summary(tr, d);
    expect("a short blip does not replace the last drive", d.valid && !d.live && d.wh > 100);
    float firstWh = d.wh;
    for (int k = 0; k < 400; k++) feed(0.1f, false);
    for (int k = 0; k < 90; k++) feed(50.0f, false);    // drive 2: 3 min, harder
    for (int k = 0; k < 10; k++) feed(-8.0f, true);     // charger plugged in ends it
    drive_summary(tr, d);
    expect("a second drive becomes the last drive", d.valid && !d.live && d.wh > firstWh && d.peakKw > 5);
    expect("charging does not create a drive", !tr.inDrive);
  }

  printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
  return failures ? 1 : 0;
}
