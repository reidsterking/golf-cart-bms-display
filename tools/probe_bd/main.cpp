// Test: talk to the GC2RB module with the Arduino core's built-in Bluetooth stack (Bluedroid)
// instead of NimBLE. Sends the same ping and block reads the official app sends.
#include <Arduino.h>
#include <BLEDevice.h>

static BLEAdvertisedDevice *target = nullptr;
static BLERemoteCharacteristic *wr = nullptr;

static uint16_t crc16(const uint8_t *p, size_t n) {
  uint16_t c = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    c ^= p[i];
    for (int k = 0; k < 8; k++) c = (c & 1) ? (c >> 1) ^ 0xA001 : c >> 1;
  }
  return c;
}

class Cb : public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice d) override {
    if (!d.haveManufacturerData()) return;
    std::string m = d.getManufacturerData();
    if (m.size() >= 2 && (uint8_t)m[0] == 0xFF && (uint8_t)m[1] == 0xFF && d.isAdvertisingService(BLEUUID((uint16_t)0xFFE0))) {
      target = new BLEAdvertisedDevice(d);
      BLEDevice::getScan()->stop();
    }
  }
};

static void onNotify(BLERemoteCharacteristic *, uint8_t *d, size_t n, bool) {
  Serial.printf("[%8lu] notify %u bytes:", millis(), (unsigned)n);
  for (size_t i = 0; i < n && i < 24; i++) Serial.printf(" %02X", d[i]);
  Serial.println();
}

static void blockRead(uint16_t reg, uint8_t idx, uint8_t cnt) {
  uint8_t f[10] = {0xFA, 0xF3, 0x16, (uint8_t)(reg >> 8), (uint8_t)reg, idx, 0, cnt, 0, 0};
  uint16_t c = crc16(f, 8);
  f[8] = c & 255;
  f[9] = c >> 8;
  wr->writeValue(f, sizeof f, false);
  Serial.printf("[%8lu] sent block %04X idx %u\n", millis(), reg, idx);
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== Bluedroid probe ===");
  BLEDevice::init("");
  BLEScan *scan = BLEDevice::getScan();
  scan->setAdvertisedDeviceCallbacks(new Cb());
  scan->setActiveScan(true);
  scan->start(15, false);
  if (!target) { Serial.println("module not found"); return; }
  BLEClient *cl = BLEDevice::createClient();
  if (!cl->connect(target)) { Serial.println("connect failed"); return; }
  Serial.println("connected");
  BLERemoteService *svc = cl->getService(BLEUUID((uint16_t)0xFFE0));
  if (!svc) { Serial.println("no FFE0"); return; }
  wr = svc->getCharacteristic(BLEUUID((uint16_t)0xFFE1));
  BLERemoteCharacteristic *nt = svc->getCharacteristic(BLEUUID((uint16_t)0xFFE4));
  if (!wr || !nt) { Serial.println("characteristics missing"); return; }
  nt->registerForNotify(onNotify);  // writes the CCCD
  Serial.println("subscribed, waiting 5 s");
  delay(5000);
  const uint8_t ping[6] = {0xFA, 0x00, 0xF1, 0x00, 0x75, 0x6C};
  wr->writeValue((uint8_t *)ping, 6, false);
  Serial.println("sent ping");
  for (int i = 0; i < 3 && cl->isConnected(); i++) {
    delay(400); blockRead(0x7654, 1, 0x37);
    delay(400); blockRead(0x75F8, 1, 0x52);
    delay(400); blockRead(0x75F8, 2, 0x52);
    delay(4000);
  }
  Serial.println("done");
}

void loop() { delay(1000); }
