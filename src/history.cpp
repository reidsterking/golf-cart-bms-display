#include "history.h"
#include <Arduino.h>
#include <SD.h>
#include <SPI.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include "history_core.h"

// The CYD's microSD slot is wired to the VSPI pins. The touch controller is read in software
// (see touch.cpp) so it does not need that bus.
static const int SD_CS = 5, SD_SCK = 18, SD_MISO = 19, SD_MOSI = 23;
static const char *DIR_NAME = "/bms";
static const int PRELOAD_FILES = 8;       // how many earlier files to look back through
static const int PRELOAD_RECORDS = 400;   // enough for 5 minutes even at 2 s spacing
static const int MIN_PRELOAD_POINTS = 5;  // a drive shorter than this is not worth showing
static const uint32_t SLOT_MS = 2000, HOLD_MS = 40000;
static const uint32_t RETRY_MS = 10000;

static SPIClass sdSpi(VSPI);
static QueueHandle_t queue = nullptr;
static volatile uint8_t state = HS_OFF;
static bool mounted = false;
static uint32_t session = 0;
static File logFile;
static uint32_t lastLog = 0;
static bool haveLast = false;
static uint32_t written = 0;
static bool cardLow = false;
static const uint64_t LOW_SPACE_BYTES = 200ULL * 1024 * 1024;

static void fileName(uint32_t n, char *out, size_t sz) { snprintf(out, sz, "%s/S%07lu.BIN", DIR_NAME, (unsigned long)n); }

static bool mountCard() {
  sdSpi.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  if (!SD.begin(SD_CS, sdSpi, 20000000, "/sd", 2)) return false;
  if (!SD.exists(DIR_NAME) && !SD.mkdir(DIR_NAME)) return false;
  return true;
}

// Highest session number already on the card (0 if none).
static uint32_t highestSession() {
  uint32_t best = 0;
  File dir = SD.open(DIR_NAME);
  if (!dir) return 0;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    const char *nm = f.name();
    const char *base = strrchr(nm, '/');
    base = base ? base + 1 : nm;
    if ((base[0] == 'S' || base[0] == 's') && strlen(base) >= 8) {
      uint32_t n = strtoul(base + 1, nullptr, 10);
      if (n > best) best = n;
    }
    f.close();
  }
  dir.close();
  return best;
}

static bool openNewFile() {
  char path[40];
  fileName(session, path, sizeof path);
  logFile = SD.open(path, FILE_WRITE);
  if (!logFile) return false;
  uint8_t hdr[HIST_HDR_SIZE];
  hist_pack_header(session, hdr);
  if (logFile.write(hdr, sizeof hdr) != sizeof hdr) return false;
  logFile.flush();
  return true;
}

// Reads the end of one session file and resamples it into `out`. Returns real points found.
static int loadTail(uint32_t n, int16_t *out, int slots) {
  char path[40];
  fileName(n, path, sizeof path);
  File f = SD.open(path, FILE_READ);
  if (!f) return 0;
  size_t size = f.size();
  if (size < HIST_HDR_SIZE + HIST_REC_SIZE) {
    f.close();
    return 0;
  }
  int total = (int)((size - HIST_HDR_SIZE) / HIST_REC_SIZE);
  int want = total < PRELOAD_RECORDS ? total : PRELOAD_RECORDS;
  f.seek(HIST_HDR_SIZE + (size_t)(total - want) * HIST_REC_SIZE);
  // On the heap, only for the moment it is needed, because static memory is tight with Bluetooth.
  HistRec *recs = (HistRec *)malloc(sizeof(HistRec) * PRELOAD_RECORDS);
  if (!recs) {
    f.close();
    return 0;
  }
  int have = 0;
  uint8_t buf[HIST_REC_SIZE];
  for (int i = 0; i < want; i++) {
    if (f.read(buf, sizeof buf) != sizeof buf) break;
    HistRec r;
    if (hist_unpack(buf, r) && (r.flags & (HF_VALID0 | HF_VALID1))) recs[have++] = r;
  }
  f.close();
  int pts = hist_resample(recs, have, out, slots, SLOT_MS, HOLD_MS);
  free(recs);
  return pts;
}

// Replays one session file through a drive tracker. Streams the file in chunks, so even a long
// session needs almost no memory. Returns true if it contained a drive worth showing.
static bool loadDrives(uint32_t n, DriveTracker &t) {
  char path[40];
  fileName(n, path, sizeof path);
  File f = SD.open(path, FILE_READ);
  if (!f) return false;
  const size_t CHUNK = 32;
  const int MAX_RECORDS = 20000;  // about 11 hours of driving; older parts are skipped
  size_t size = f.size();
  int total = size > HIST_HDR_SIZE ? (int)((size - HIST_HDR_SIZE) / HIST_REC_SIZE) : 0;
  uint8_t *buf = (uint8_t *)malloc(CHUNK * HIST_REC_SIZE);
  if (!buf || total == 0) {
    free(buf);
    f.close();
    return false;
  }
  int skip = total > MAX_RECORDS ? total - MAX_RECORDS : 0;
  f.seek(HIST_HDR_SIZE + (size_t)skip * HIST_REC_SIZE);
  for (int left = total - skip; left > 0;) {
    size_t want = left < (int)CHUNK ? left : CHUNK;
    size_t got = f.read(buf, want * HIST_REC_SIZE) / HIST_REC_SIZE;
    if (got == 0) break;
    for (size_t i = 0; i < got; i++) {
      HistRec r;
      if (hist_unpack(buf + i * HIST_REC_SIZE, r)) t.feed(r);
    }
    left -= (int)got;
  }
  free(buf);
  f.close();
  t.finish();
  return t.haveLast;
}

static DriveTracker tracker;  // fed with every record that is logged
static int preloadPoints = 0;
static int16_t preload[150];
static int preloadSlots = 0;

static void writerTask(void *) {
  uint32_t lastTry = 0;
  for (;;) {
    HistRec r;
    if (xQueueReceive(queue, &r, pdMS_TO_TICKS(1000)) == pdTRUE) {
      if (mounted) {
        uint8_t buf[HIST_REC_SIZE];
        hist_pack(r, buf);
        if (logFile && logFile.write(buf, sizeof buf) == sizeof buf) {
          logFile.flush();
          state = HS_LOGGING;
          if (++written % 30 == 1) Serial.printf("history: %lu records saved this session\n", (unsigned long)written);
        } else {
          Serial.println("history: write failed, card removed or full");
          logFile.close();
          SD.end();
          mounted = false;
          state = HS_PROBLEM;
          lastTry = millis();
        }
      }
    }
    if (!mounted && millis() - lastTry >= RETRY_MS) {
      lastTry = millis();
      if (mountCard()) {
        uint64_t total = SD.totalBytes(), used = SD.usedBytes();
        cardLow = total > used && total - used < LOW_SPACE_BYTES;
        session = highestSession() + 1;
        if (openNewFile()) {
          mounted = true;
          state = HS_LOGGING;
          Serial.printf("history: card back, logging to session %lu\n", (unsigned long)session);
        } else {
          SD.end();
        }
      }
    }
  }
}

static void heapMark(const char *what) { Serial.printf("  heap %-14s free %u\n", what, (unsigned)ESP.getFreeHeap()); }

void history_begin() {
  heapMark("start");
  queue = xQueueCreate(32, sizeof(HistRec));
  state = HS_PROBLEM;
  if (mountCard()) {
    heapMark("mounted");
    uint32_t top = highestSession();
    heapMark("scanned");
    uint64_t total = SD.totalBytes(), used = SD.usedBytes();
    cardLow = total > used && total - used < LOW_SPACE_BYTES;
    Serial.printf("history: card %llu MB, %llu MB used, newest session %lu\n", total / 1048576ULL, used / 1048576ULL,
                  (unsigned long)top);
    // Look back for the most recent drive that has something to show.
    preloadSlots = sizeof(preload) / sizeof(preload[0]);
    for (int k = 0; k < PRELOAD_FILES && (uint32_t)k < top; k++) {
      int pts = loadTail(top - k, preload, preloadSlots);
      if (pts >= MIN_PRELOAD_POINTS) {
        preloadPoints = pts;
        Serial.printf("history: loaded %d points from session %lu\n", pts, (unsigned long)(top - k));
        break;
      }
    }
    heapMark("preload read");
    // The last drive for the Drive page: newest earlier session that had one.
    for (int k = 0; k < PRELOAD_FILES && (uint32_t)k < top; k++) {
      DriveTracker t;
      if (loadDrives(top - k, t)) {
        tracker.last = t.last;
        tracker.haveLast = true;
        Serial.printf("history: last drive is from session %lu, %.0f Wh\n", (unsigned long)(top - k), t.last.wh);
        break;
      }
    }
    session = top + 1;
    if (openNewFile()) {
      heapMark("file open");
      mounted = true;
      state = HS_LOGGING;
      Serial.printf("history: logging to session %lu\n", (unsigned long)session);
    }
  } else {
    Serial.println("history: no SD card found");
  }
  xTaskCreatePinnedToCore(writerTask, "history", 4096, nullptr, 1, nullptr, 0);
}

int history_preload(int16_t *out, int slots) {
  if (preloadPoints == 0) return 0;
  for (int k = 0; k < slots; k++) out[k] = HIST_NONE;
  // Keep the newest values at the end, whatever the caller's slot count is.
  int n = slots < preloadSlots ? slots : preloadSlots;
  for (int k = 0; k < n; k++) out[slots - 1 - k] = preload[preloadSlots - 1 - k];
  int real = 0;
  for (int k = 0; k < slots; k++) if (out[k] != HIST_NONE) real++;
  return real;
}

void history_log(const Snapshot &s, bool charging, uint32_t nowMs) {
  if (!queue) return;
  uint32_t every = hist_interval_ms(s, charging);
  if (every == 0) return;
  if (haveLast && nowMs - lastLog < every) return;
  haveLast = true;
  lastLog = nowMs;
  HistRec r;
  hist_make(r, s, charging, nowMs);
  tracker.feed(r);
  xQueueSend(queue, &r, 0);  // a full queue drops the record rather than stalling the display
}

void history_drive(DriveSummary &out) { drive_summary(tracker, out); }

uint8_t history_state() { return state; }
bool history_card_low() { return cardLow; }
