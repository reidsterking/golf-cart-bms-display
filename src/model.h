// Data model shared by the UI, the alert engine and the data sources
// (live Bluetooth or the demo simulator). Pure data, no hardware calls.
// All temperatures are Celsius here; the UI converts to Fahrenheit for display.
#pragma once
#include <stdint.h>

struct Battery {
  bool valid = false;   // fresh, decoded readings are available
  char serial[16] = {0};  // the battery's own number, read from the module (unknown until decoded)
  float volts = 0;
  float amps = 0;  // positive = discharging (cart is drawing), negative = charging
  float soc = 0;   // state of charge, percent
  float tempC = 0;
  float remainingAh = 0;
  float capacityAh = 30;  // placeholder until read from the module
  // tempC above is the hottest cell sensor; this is the coldest (127 = not reported separately).
  float tempMinC = 127;
  bool tempsValid = true;    // false: no believable temperature, so none is shown or judged
  bool cellsValid = false;  // the four cell fields below are real readings
  float cellMinV = 0, cellMaxV = 0;
  uint8_t cellMinNo = 0, cellMaxNo = 0;  // 1 to 16
  bool badData = false;     // the last reply for this battery made no sense and was dropped
};

// Summary of one drive, for the Drive page. Filled from the history log, never simulated.
struct DriveSummary {
  bool valid = false;    // there is a drive to show
  bool live = false;     // this drive is still going; otherwise it is the last finished one
  float wh = 0;          // energy used
  float minutes = 0;     // from the first to the last moment of driving
  float socStart = 0, socEnd = 0;  // percent
  float peakKw = 0;
  float hardShare = 0;   // 0..1, share of the energy used while drawing 3 kW or more
  float sagV = 0, sagA = 0;        // voltage drop from rest at the highest current seen
  float maxTempC = 0;
};

// One Bluetooth module serves both batteries.
struct Snapshot {
  Battery b[2];
  bool linked = false;     // Bluetooth connection to the module is up
  char module[16] = {0};   // module name, e.g. "GC2RB48300087"
  bool demo = false;       // true only for the simulator build
  DriveSummary drive;      // from the history log; stays empty until a drive has been recorded
  uint8_t sdState = 0;     // history card: 0 not used, 1 saving, 2 problem (no card or write failed)
  bool sdLow = false;      // history card is nearly full
  bool lowMemory = false;  // the display is nearly out of free memory
  uint8_t bootFault = 0;   // why the display last restarted: 0 normal, 1 crash, 2 froze, 3 power dip
};

enum Severity : uint8_t { SEV_INFO = 0, SEV_WARN = 1, SEV_CRIT = 2 };

struct Alert {
  uint8_t id;  // stable per condition and battery, so the UI can track it
  Severity sev;
  bool wake;    // worth switching the screen on for
  char code[4];   // short error code shown beside the message, listed in docs/ERRORS.md
  char text[40];  // one screen row
};

const int ALERT_IDS = 64;         // ids are 0..63, so they fit a 64 bit mask
const int ALERT_MAX_ITEMS = 24;

struct Alerts {
  Alert items[ALERT_MAX_ITEMS];
  int count = 0;
};

inline float cToF(float c) { return c * 9.0f / 5.0f + 32.0f; }

// Evaluates the snapshot and fills `out` with the alerts worth showing.
// Warnings must persist before they appear and stay a while before clearing,
// so the dashboard does not flicker or nag.
void alerts_eval(const Snapshot &s, Alerts &out, uint32_t nowMs);
void alerts_reset();  // forgets all alert history (for tests and screenshots)
