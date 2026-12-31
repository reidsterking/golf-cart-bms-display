// Host test for the alert rules. Run from the project folder:
// pio run -e native-alert-test && .pio/build/native-alert-test/program
#include <stdio.h>
#include <string.h>
#include "../src/history_core.h"
#include "../src/model.h"

static int failures = 0;
static void expect(const char *what, bool ok) {
  printf("%s %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok) failures++;
}

static Snapshot healthy() {
  Snapshot s;
  s.linked = true;
  s.sdState = 1;
  for (int i = 0; i < 2; i++) {
    Battery &b = s.b[i];
    b.valid = true;
    b.volts = 53.0f;
    b.soc = 60;
    b.amps = 0;
    b.tempC = 25;
    b.tempMinC = 24;
    b.cellsValid = true;
    b.cellMinV = 3.30f;
    b.cellMaxV = 3.33f;
    b.cellMinNo = 4;
    b.cellMaxNo = 7;
  }
  return s;
}

static uint32_t now = 0;
static Alerts al;
static void run(const Snapshot &s, float secs) {
  for (float t = 0; t < secs; t += 1) {
    now += 1000;
    alerts_eval(s, al, now);
  }
}
static const Alert *find(const char *part) {
  for (int i = 0; i < al.count; i++)
    if (strstr(al.items[i].text, part)) return &al.items[i];
  return nullptr;
}

// Change one thing on battery 1, hold it, and report the alert containing `text`.
template <class F>
static const Alert *after(F change, float secs, const char *text) {
  alerts_reset();
  Snapshot s = healthy();
  change(s);
  run(s, secs);
  return find(text);
}

int main() {
  alerts_reset();
  run(healthy(), 120);
  expect("a healthy pack raises nothing", al.count == 0);

#define CASE(name, want, secs, text, severity, ...)                                  \
  {                                                                            \
    const Alert *a = after([](Snapshot &s) { Battery &b = s.b[0]; (void)b; __VA_ARGS__; }, secs, text); \
    expect(name, a && a->sev == severity && strcmp(a->code, want) == 0);                                     \
  }
#define QUIET(name, secs, ...)                                                 \
  {                                                                            \
    after([](Snapshot &s) { Battery &b = s.b[0]; (void)b; __VA_ARGS__; }, secs, "?"); \
    expect(name, al.count == 0);                                               \
  }

  CASE("low charge", "C1", 10, "Low charge", SEV_WARN, b.soc = 19; s.b[1].soc = 19);
  CASE("critically low", "C2", 10, "Critically low", SEV_CRIT, b.soc = 9; s.b[1].soc = 9);
  CASE("running hot", "T1", 10, "Running hot", SEV_WARN, b.tempC = 51);
  CASE("overheating", "T2", 10, "Overheating", SEV_CRIT, b.tempC = 61);
  QUIET("48 C while driving is fine", 30, b.tempC = 48; b.amps = 20);
  CASE("hot while charging", "T3", 10, "Hot while charging", SEV_WARN, b.tempC = 46; b.amps = -10);
  CASE("too hot to charge", "T4", 10, "Too hot to charge", SEV_CRIT, b.tempC = 56; b.amps = -10);
  CASE("charging below freezing", "T8", 10, "Charging when frozen", SEV_CRIT, b.tempMinC = -1; b.amps = -10);
  CASE("too cold to charge", "T7", 10, "Too cold to charge", SEV_INFO, b.tempMinC = -1);
  CASE("very cold", "T5", 10, "Very cold", SEV_WARN, b.tempMinC = -11);
  CASE("too cold to drive", "T6", 10, "Too cold to drive", SEV_CRIT, b.tempMinC = -21);
  QUIET("60 A is within the rating", 60, b.amps = 60);
  QUIET("90 A for 20 s does not alert", 20, b.amps = 90);
  CASE("90 A for 35 s is high current", "A1", 35, "High current", SEV_WARN, b.amps = 90);
  CASE("110 A for 12 s is over the limit", "A2", 12, "over limit", SEV_CRIT, b.amps = 110);
  QUIET("110 A for 8 s does not alert", 8, b.amps = 110);
  CASE("charging too fast", "A3", 12, "Charging too fast", SEV_WARN, b.amps = -33);
  QUIET("30 A charging is fine", 30, b.amps = -30);
  CASE("cell overvoltage", "V1", 10, "Cell 7 overvoltage", SEV_WARN, b.cellMaxV = 3.67f; b.amps = -5);
  CASE("cell overvoltage, critical", "V2", 10, "Cell 7 overvoltage", SEV_CRIT, b.cellMaxV = 3.76f; b.amps = -5);
  CASE("cell low", "V3", 12, "Cell 4 low", SEV_WARN, b.cellMinV = 2.75f; b.amps = 20);
  CASE("cell low, critical", "V4", 12, "Cell 4 low", SEV_CRIT, b.cellMinV = 2.45f; b.amps = 20);
  CASE("cells uneven at rest", "V5", 35, "Cells uneven", SEV_WARN, b.cellMaxV = 3.42f);
  QUIET("cells apart under load are ignored", 60, b.cellMaxV = 3.42f; b.amps = 30);
  CASE("pack overvoltage", "V7", 10, "Overvoltage, 58.6", SEV_WARN, b.volts = 58.6f; b.amps = -5);
  QUIET("a normal full charge voltage is fine", 30, b.volts = 57.6f; b.amps = -2);
  CASE("pack undervoltage", "V9", 12, "Undervoltage", SEV_WARN, b.volts = 44.0f; b.amps = 20);
  CASE("pack undervoltage, critical", "V10", 12, "Undervoltage", SEV_CRIT, b.volts = 41.0f; b.amps = 20);
  CASE("batteries uneven", "C4", 35, "Batteries uneven", SEV_WARN, b.soc = 75);
  CASE("unreadable data", "L5", 14, "Unreadable", SEV_WARN, b.badData = true);
  CASE("one battery silent", "L4", 10, "BAT 1: No readings", SEV_WARN, b.valid = false);
  CASE("module not found", "L1", 10, "not found", SEV_WARN, s.linked = false; b.valid = false; s.b[1].valid = false);
  CASE("card problem", "D1", 10, "SD card problem", SEV_INFO, s.sdState = 2);
  CASE("card almost full", "D2", 10, "almost full", SEV_INFO, s.sdLow = true);
  CASE("restart after a power dip", "D5", 10, "power dipped", SEV_INFO, s.bootFault = 3);
  CASE("low memory", "D6", 10, "low on memory", SEV_WARN, s.lowMemory = true);
  QUIET("cell alerts stay off without cell readings", 60, b.cellsValid = false; b.cellMinV = 0; b.cellMaxV = 0);

  // Wake, clear and escalation
  CASE("battery warnings wake the screen", "T1", 10, "Running hot", SEV_WARN, b.tempC = 51);
  expect("...with the wake flag", find("Running hot") && find("Running hot")->wake);
  after([](Snapshot &s) { s.lowMemory = true; }, 10, "memory");
  expect("display problems do not wake it", find("memory") && !find("memory")->wake);
  alerts_reset();
  Snapshot s = healthy();
  s.b[0].tempC = 51;
  run(s, 10);
  s.b[0].tempC = 61;
  run(s, 2);
  expect("escalation waits for the hold time", find("Running hot") != nullptr);
  run(s, 5);
  expect("then becomes critical", find("Overheating") && al.count == 1);
  s = healthy();
  run(s, 8);
  expect("still shown just after it goes away", al.count == 1);
  run(s, 5);
  expect("cleared after 10 s", al.count == 0);
  s.linked = false;
  s.b[0].valid = s.b[1].valid = false;
  run(s, 10);
  expect("a dropped link says it was lost", find("connection lost") && !strcmp(find("connection lost")->code, "L2"));

  // One bad reply (about 5 s) is ignored; a run of them is reported
  QUIET("a single unreadable reply is ignored", 6, b.badData = true);
  CASE("repeated unreadable replies are reported", "L5", 14, "Unreadable", SEV_WARN, b.badData = true);
  CASE("charge alerts work without temperatures", "C1", 10, "Low charge", SEV_WARN, b.tempsValid = false; b.soc = 19; s.b[1].soc = 19);
  QUIET("unbelievable temperatures raise nothing", 60, b.tempsValid = false; b.tempC = 90; b.tempMinC = -50; b.amps = -10);

  // The wording stays truthful while an alert is on its way out
  alerts_reset();
  s = healthy();
  s.b[0].amps = 110;
  run(s, 15);
  s.b[0].amps = 0;
  run(s, 5);
  expect("a clearing alert keeps the reading that caused it", find("110 A") != nullptr);

  // The restart notice goes away, leaving nothing
  alerts_reset();
  s = healthy();
  s.bootFault = 1;
  run(s, 60);
  expect("restart notice is shown", find("after a crash") != nullptr);
  s.bootFault = 0;
  run(s, 12);
  expect("and clears to nothing", al.count == 0);

  // Everything at once stays inside the list and every message fits a row
  alerts_reset();
  s = healthy();
  for (int i = 0; i < 2; i++) {
    Battery &b = s.b[i];
    b.soc = 5;
    b.tempC = 70;
    b.tempMinC = -25;
    b.amps = 140;
    b.cellMaxV = 3.9f;
    b.cellMinV = 2.0f;
    b.volts = 40;
    b.badData = true;
  }
  s.sdState = 2;
  s.lowMemory = true;
  s.bootFault = 1;
  run(s, 60);
  bool fit = true, ids = true;
  for (int i = 0; i < al.count; i++) {
    if (strlen(al.items[i].text) > 37) {
      fit = false;
      printf("     too long: %s\n", al.items[i].text);
    }
    if (al.items[i].id >= ALERT_IDS) ids = false;
    if (i && al.items[i].sev > al.items[i - 1].sev) ids = false;
  }
  expect("many alerts fit the list, most severe first", al.count > 6 && al.count <= ALERT_MAX_ITEMS && ids);
  expect("every message fits one row", fit);

  // A real recorded drive must not set anything off (it has no cell readings).
  FILE *f = fopen("sim/fixtures/drive_real.bin", "rb");
  expect("real drive file opens", f != nullptr);
  if (f) {
    uint8_t h[HIST_HDR_SIZE], raw[HIST_REC_SIZE];
    if (fread(h, 1, sizeof h, f) != sizeof h) failures++;
    alerts_reset();
    HistRec r;
    uint32_t t = 0;
    int seen = 0;
    while (fread(raw, 1, sizeof raw, f) == sizeof raw) {
      if (!hist_unpack(raw, r)) continue;
      Snapshot d;
      d.linked = true;
      for (int i = 0; i < 2; i++) {
        d.b[i].valid = r.flags & (i ? HF_VALID1 : HF_VALID0);
        d.b[i].volts = r.volts[i] / 100.0f;
        d.b[i].amps = r.amps[i] / 10.0f;
        d.b[i].soc = r.soc[i] / 10.0f;
        d.b[i].tempC = r.tempC[i];
      }
      for (; t && t < r.tMs; t += 1000) {
        alerts_eval(d, al, t);
        seen += al.count;
      }
      t = r.tMs;
    }
    fclose(f);
    if (seen) printf("     last alert: %s\n", al.count ? al.items[0].text : "(cleared)");
    expect("the real drive raises no alerts", seen == 0);
  }

  printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
  return failures ? 1 : 0;
}
