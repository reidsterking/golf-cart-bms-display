// Host test for the screen power logic. Run: pio run -e native-test && .pio/build/native-test/program
#include <stdio.h>
#include "../src/screen_power.h"

static uint32_t now = 0;
static int failures = 0;

static Snapshot snapAmps(float a0, float a1) {
  Snapshot s;
  s.linked = true;
  for (int i = 0; i < 2; i++) {
    s.b[i].valid = true;
    s.b[i].volts = 53;
    s.b[i].soc = 60;
    s.b[i].amps = i ? a1 : a0;
  }
  return s;
}

// Run for `secs` seconds in 100 ms steps; the finger is down for the first `touchMs`.
static bool run(float secs, const Snapshot &s, const Alerts &al, bool charging, uint32_t touchMs = 0) {
  bool on = false;
  uint32_t start = now;
  for (uint32_t t = 0; t < (uint32_t)(secs * 1000); t += 100) {
    now += 100;
    on = screen_power_step(now, s, al, charging, (now - start) <= touchMs && touchMs > 0);
  }
  return on;
}

static void expect(const char *what, bool got, bool want) {
  printf("%s %-62s -> %s\n", got == want ? "PASS" : "FAIL", what, got ? "on" : "off");
  if (got != want) failures++;
}

int main() {
  Alerts none;
  Snapshot idle = snapAmps(0.1f, 0.2f);
  screen_power_init(0);

  // Power-up counts like a touch: 30 s
  expect("boot, idle 25 s: still on", run(25, idle, none, false), true);
  expect("idle 35 s total: off", run(10, idle, none, false), false);
  expect("moderate draw 3 A while off: stays off", run(30, snapAmps(1.5f, 1.5f), none, false), false);
  expect("cart pulls 20 A for 0.5 s only: stays off", run(0.5f, snapAmps(10, 10), none, false), false);
  expect("then idle 10 s: off", run(10, idle, none, false), false);
  expect("cart pulls 20 A for 3 s: wakes", run(3, snapAmps(10, 10), none, false), true);
  expect("keeps drawing 3 A for 3 min: stays on", run(180, snapAmps(1.5f, 1.5f), none, false), true);
  expect("draw stops, 3 s later: still on", run(3, idle, none, false), true);
  expect("draw stopped 6 s: off (about 5 s)", run(3, idle, none, false), false);

  // Touch: 30 s after the last touch
  expect("tap while off: wakes", run(1, idle, none, false, 300), true);
  expect("25 s later: still on", run(25, idle, none, false), true);
  expect("another tap extends it", run(1, idle, none, false, 300), true);
  expect("25 s after the second tap: still on", run(25, idle, none, false), true);
  expect("35 s after the second tap: off", run(10, idle, none, false), false);

  // Touch while the cart is pulling power: stays on while driving, then 5 s
  expect("tap, then driving 60 s: on", run(60, snapAmps(10, 10), none, false, 300), true);
  expect("draw stops, 3 s: on", run(3, idle, none, false), true);
  expect("6 s after the draw stopped: off", run(3, idle, none, false), false);

  // Charging
  expect("charger plugged in: wakes", run(1, snapAmps(-7, -7), none, true), true);
  expect("charging 2 min: still on", run(119, snapAmps(-7, -7), none, true), true);
  expect("charging 3.5 min: off", run(90, snapAmps(-7, -7), none, true), false);
  expect("tap while charging: wakes", run(1, snapAmps(-7, -7), none, true, 300), true);
  expect("25 s later: still on", run(25, snapAmps(-7, -7), none, true), true);
  expect("35 s after the tap: off", run(10, snapAmps(-7, -7), none, true), false);

  // Alerts: a new warning holds the screen on for 30 s
  Alerts warn;
  warn.count = 1;
  warn.items[0].id = 0;  // battery 1 low charge
  warn.items[0].sev = SEV_WARN;
  warn.items[0].wake = true;
  expect("new battery warning while off: wakes", run(2, idle, warn, false), true);
  expect("25 s later: still on", run(25, idle, warn, false), true);
  expect("same warning, 35 s: off, it does not re-wake", run(10, idle, warn, false), false);
  Alerts info;
  info.count = 1;
  info.items[0].id = 8;  // "full, unplug"
  info.items[0].sev = SEV_INFO;
  info.items[0].wake = false;
  expect("info alert (full): does not wake", run(5, idle, info, false), false);
  Alerts link;
  link.count = 1;
  link.items[0].id = 12;  // module not found
  link.items[0].sev = SEV_WARN;
  link.items[0].wake = false;
  expect("module not found: does not wake", run(5, idle, link, false), false);
  Alerts crit;
  crit.count = 1;
  crit.items[0].id = 2;  // battery 1 hot, critical
  crit.items[0].sev = SEV_CRIT;
  crit.items[0].wake = true;
  expect("critical overheating at night: wakes", run(2, idle, crit, false), true);

  // No readings must never count as activity
  Snapshot none2;
  expect("no readings: off after the hold", run(40, none2, none, false), false);

  printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
  return failures ? 1 : 0;
}
