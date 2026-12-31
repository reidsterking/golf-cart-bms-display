// Live data source: one Bluetooth link to the GC2RB module, which serves both batteries.
//
// Protocol (see docs/PROTOCOL.md): frames are 0xFA | addr | func | payload | CRC16/MODBUS
// (low byte first, computed over the whole frame). Requests are written to FFE1, replies
// arrive as 20 byte notifications on FFE4 and are joined until the CRC checks out.
// The module answers the Arduino core's own Bluetooth stack (Bluedroid) but ignored every
// request sent through NimBLE, so this file deliberately uses BLEDevice.
// Only read requests are sent, and nothing is ever written to the firmware-update service.
#include "ble_source.h"
#include <Arduino.h>
#include <BLEDevice.h>
#include <ctype.h>
#include <string.h>

namespace {

const uint16_t SVC_UUID = 0xFFE0;
const uint16_t WRITE_UUID = 0xFFE1;
const uint16_t NOTIFY_UUID = 0xFFE4;
const uint32_t STALE_MS = 15000;  // readings older than this are treated as lost
const uint32_t POLL_MS = 5000;    // the official app asks every 5 s

SemaphoreHandle_t mtx;
Snapshot snap;
uint32_t lastData[2] = {0, 0};
BLEClient *client = nullptr;
BLERemoteCharacteristic *writeChr = nullptr;
volatile bool linkedFlag = false;

// Reply reassembly (touched from the notification callback and the BLE task)
uint8_t rx[300];
size_t rxLen = 0;

uint16_t crc16(const uint8_t *p, size_t n) {
  uint16_t c = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    c ^= p[i];
    for (int k = 0; k < 8; k++) c = (c & 1) ? (c >> 1) ^ 0xA001 : c >> 1;
  }
  return c;
}

bool frameOk(const uint8_t *f, size_t n) {
  if (n < 5 || f[0] != 0xFA) return false;
  uint16_t want = f[n - 2] | (f[n - 1] << 8);
  return crc16(f, n - 2) == want;
}

uint16_t be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
int16_t s16(const uint8_t *p) { return (int16_t)be16(p); }

void lock() { xSemaphoreTake(mtx, portMAX_DELAY); }
void unlock() { xSemaphoreGive(mtx); }

void sendFrame(uint8_t *f, size_t n) {
  if (!writeChr) return;
  lock();
  rxLen = 0;
  unlock();
  writeChr->writeValue(f, n, false);  // write without response, as the official app does
}

// Block read request: FA F3 16 <reg hi> <reg lo> <index> 00 <register count> CRC
void sendBlockRead(uint16_t reg, uint8_t index, uint8_t count) {
  uint8_t f[10] = {0xFA, 0xF3, 0x16, (uint8_t)(reg >> 8), (uint8_t)reg, index, 0x00, count, 0, 0};
  uint16_t c = crc16(f, 8);
  f[8] = c & 0xFF;
  f[9] = c >> 8;
  sendFrame(f, sizeof f);
}

void sendPing() {
  uint8_t f[6] = {0xFA, 0x00, 0xF1, 0x00, 0x75, 0x6C};  // the app's first frame; the module echoes it
  sendFrame(f, sizeof f);
}

bool plausible(float volts, float soc) { return volts > 20.0f && volts < 70.0f && soc >= 0.0f && soc <= 100.0f; }

// Words 36..51 are the 16 cell voltages in mV. They are used only if their average looks like
// a lithium iron phosphate cell, so a changed layout can not raise false cell alarms.
void decodeCells(const uint8_t *d, Battery &b) {
  float sum = 0, lo = 100, hi = -1;
  for (int c = 0; c < 16; c++) {
    float v = be16(d + (36 + c) * 2) / 1000.0f;
    sum += v;
    if (v < lo) { lo = v; b.cellMinNo = c + 1; }
    if (v > hi) { hi = v; b.cellMaxNo = c + 1; }
  }
  float avg = sum / 16.0f;
  b.cellsValid = avg > 2.0f && avg < 4.0f && hi < 5.0f;
  b.cellMinV = lo;
  b.cellMaxV = hi;
}

// Words 52..58 are temperatures in C. 52..55 are taken to be the cell sensors (UNVERIFIED;
// one of 56..58 reads warmer and may be the electronics). Read as signed for below zero, which
// is also UNVERIFIED. Returns false if none of the four is believable.
bool decodeTemps(const uint8_t *d, Battery &b) {
  float lo = 1000, hi = -1000;
  for (int w = 52; w <= 55; w++) {
    float t = s16(d + w * 2);
    if (t < -40 || t > 110) continue;
    if (t < lo) lo = t;
    if (t > hi) hi = t;
  }
  if (hi < -40) return false;
  b.tempC = hi;
  b.tempMinC = lo;
  return true;
}

void rejectBattery(uint8_t index, float volts, float soc) {
  Serial.printf("battery %u reply rejected (volts=%.2f soc=%.1f)\n", index, volts, soc);
  lock();
  snap.b[index - 1].badData = true;
  unlock();
}

// Battery block: 164 data bytes = 82 big-endian words. Field positions (word index):
//   7 design capacity in mAh, 23 volts x0.01, 24 amps x0.1 (signed), 33 SOC x0.1,
//   36 sixteen cell voltages, 52 temperatures in C; the last 9 bytes are the ASCII serial number.
// Sign of the current: the module reports a small negative value at idle and the app shows
// charging as positive, so raw positive is treated as charging (UNVERIFIED while discharging).
void decodeBattery(uint8_t index, const uint8_t *d, size_t n) {
  if (index < 1 || index > 2 || n != 164) return;
  float volts = be16(d + 23 * 2) / 100.0f;
  float soc = be16(d + 33 * 2) / 10.0f;
  if (!plausible(volts, soc)) {
    rejectBattery(index, volts, soc);
    return;
  }
  Battery b;
  b.tempsValid = decodeTemps(d, b);  // bad temperatures do not throw away volts, amps and charge
  decodeCells(d, b);
  b.volts = volts;
  b.soc = soc;
  b.amps = -(s16(d + 24 * 2) / 10.0f);  // model: positive = discharging, negative = charging
  b.capacityAh = be16(d + 7 * 2) / 1000.0f;
  b.remainingAh = b.capacityAh * soc / 100.0f;
  for (size_t i = 0; i < 9 && i < sizeof(b.serial) - 1; i++) {
    uint8_t ch = d[n - 9 + i];
    b.serial[i] = isalnum(ch) ? (char)ch : '?';
  }
  b.valid = true;
  Serial.printf("battery %u: serial=%s soc=%.1f%% volts=%.2f amps=%.1f temp=%.0fC cap=%.1fAh left=%.1fAh\n", index,
                b.serial, b.soc, b.volts, b.amps, b.tempC, b.capacityAh, b.remainingAh);
  if (b.cellsValid)
    Serial.printf("  cells %u: low #%u %.3f V, high #%u %.3f V | temps %d %d %d %d %d %d %d\n", index, b.cellMinNo, b.cellMinV,
                  b.cellMaxNo, b.cellMaxV, s16(d + 104), s16(d + 106), s16(d + 108), s16(d + 110), s16(d + 112), s16(d + 114),
                  s16(d + 116));
  lock();
  snap.b[index - 1] = b;
  lastData[index - 1] = millis();
  unlock();
}

// System block: 110 data bytes. Word 4 is SOC, 7 volts x0.01, 8 amps x0.1 (signed), 9 temperature x0.1.
// It is only logged, as a cross-check against the two battery blocks.
void decodeSystem(const uint8_t *d, size_t n) {
  if (n != 110) return;
  Serial.printf("system: soc=%u volts=%.2f amps=%.1f temp=%.1f\n", be16(d + 8), be16(d + 14) / 100.0f,
                s16(d + 16) / 10.0f, be16(d + 18) / 10.0f);
}

void handleFrame(const uint8_t *f, size_t n) {
  if (n >= 8 && f[1] == 0xF3 && f[2] == 0x16) {
    uint8_t index = f[3], bytes = f[4];
    if ((size_t)bytes + 7 != n) return;
    if (bytes == 164) decodeBattery(index, f + 5, bytes);
    else if (bytes == 110) decodeSystem(f + 5, bytes);
  }
}

void onNotify(BLERemoteCharacteristic *, uint8_t *d, size_t n, bool) {
  lock();
  if (rxLen + n > sizeof rx) rxLen = 0;  // lost sync, start over
  memcpy(rx + rxLen, d, n);
  rxLen += n;
  bool done = frameOk(rx, rxLen);
  uint8_t copy[sizeof rx];
  size_t len = rxLen;
  if (done) {
    memcpy(copy, rx, len);
    rxLen = 0;
  }
  unlock();
  if (done) handleFrame(copy, len);
}

class LinkCb : public BLEClientCallbacks {
  void onConnect(BLEClient *) override {}
  void onDisconnect(BLEClient *) override { linkedFlag = false; }
};
LinkCb linkCb;

// The module's advertised name is only a carriage return, so recognise it by its service
// (0xFFE0) together with manufacturer data that starts FF FF.
bool isModule(BLEAdvertisedDevice &d) {
  if (!d.isAdvertisingService(BLEUUID(SVC_UUID))) return false;
  if (!d.haveManufacturerData()) return false;
  std::string m = d.getManufacturerData();
  return m.size() >= 2 && (uint8_t)m[0] == 0xFF && (uint8_t)m[1] == 0xFF;
}

// The scan must not keep the devices it sees: in a busy place that used enough memory to
// starve Bluetooth itself. With "want duplicates" on, the stack hands each advertisement to
// this callback and frees it afterwards, so only the module's address is kept.
BLEAddress foundAddr("00:00:00:00:00:00");
esp_ble_addr_type_t foundType = BLE_ADDR_TYPE_PUBLIC;
volatile bool found = false;

class ScanCb : public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice d) override {
    if (found || !isModule(d)) return;
    foundAddr = d.getAddress();
    foundType = d.getAddressType();
    found = true;
    BLEDevice::getScan()->stop();
  }
};
ScanCb scanCb;

bool connectModule(BLEAddress address, esp_ble_addr_type_t type) {
  if (client) {
    delete client;
    client = nullptr;
    writeChr = nullptr;
  }
  BLEClient *c = BLEDevice::createClient();
  c->setClientCallbacks(&linkCb);
  if (!c->connect(address, type)) {
    delete c;
    return false;
  }
  BLERemoteService *svc = c->getService(BLEUUID(SVC_UUID));
  BLERemoteCharacteristic *wr = svc ? svc->getCharacteristic(BLEUUID(WRITE_UUID)) : nullptr;
  BLERemoteCharacteristic *ch = svc ? svc->getCharacteristic(BLEUUID(NOTIFY_UUID)) : nullptr;
  if (!wr || !ch || !ch->canNotify()) {
    c->disconnect();
    delete c;
    return false;
  }
  ch->registerForNotify(onNotify);  // also writes the notification descriptor

  client = c;
  writeChr = wr;
  linkedFlag = true;

  // No usable name is advertised, so label the module with the tail of its address.
  std::string addr = address.toString();
  char label[16];
  snprintf(label, sizeof label, "GC2RB %s", addr.size() >= 8 ? addr.substr(addr.size() - 8).c_str() : "");
  for (char *p = label; *p; p++)
    if (*p == ':') *p = '-';
  lock();
  strncpy(snap.module, label, sizeof(snap.module) - 1);
  unlock();
  Serial.printf("Module linked: %s\n", addr.c_str());
  return true;
}

void bleTask(void *) {
  BLEDevice::init("cart-display");
  BLEScan *scan = BLEDevice::getScan();
  scan->setAdvertisedDeviceCallbacks(&scanCb, true);
  scan->setActiveScan(true);

  uint32_t lastPoll = 0;
  bool pinged = false;
  for (;;) {
    if (client && !client->isConnected()) linkedFlag = false;
    if (!linkedFlag) {
      pinged = false;
      found = false;
      scan->start(4, false);
      scan->clearResults();
      if (found && connectModule(foundAddr, foundType)) lastPoll = millis() - POLL_MS;  // poll right after the first ping
    } else {
      if (!pinged) {
        vTaskDelay(pdMS_TO_TICKS(5000));  // the app waits about 5 s after subscribing
        sendPing();
        pinged = true;
        vTaskDelay(pdMS_TO_TICKS(400));
      }
      if (linkedFlag && millis() - lastPoll >= POLL_MS) {
        lastPoll = millis();
        sendBlockRead(0x7654, 1, 0x37);  // system block (cross-check only)
        vTaskDelay(pdMS_TO_TICKS(400));
        sendBlockRead(0x75F8, 1, 0x52);  // battery 1
        vTaskDelay(pdMS_TO_TICKS(400));
        sendBlockRead(0x75F8, 2, 0x52);  // battery 2
      }
    }
    lock();
    snap.linked = linkedFlag;
    if (!linkedFlag) {
      snap.b[0].valid = snap.b[1].valid = false;
      snap.b[0].badData = snap.b[1].badData = false;  // "connection lost" covers it
    }
    unlock();
    vTaskDelay(pdMS_TO_TICKS(linkedFlag ? 100 : 500));
  }
}

}  // namespace

void ble_start() {
  mtx = xSemaphoreCreateMutex();
  xTaskCreatePinnedToCore(bleTask, "ble", 12288, nullptr, 1, nullptr, 0);
}

void ble_snapshot(Snapshot &out) {
  lock();
  out = snap;
  for (int i = 0; i < 2; i++)
    if (millis() - lastData[i] > STALE_MS) out.b[i].valid = false;
  unlock();
  out.demo = false;
}
