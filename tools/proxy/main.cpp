// BLE man-in-the-middle logger for the GC2RB battery Bluetooth module.
//
// The board connects to the real module as a BLE client, then advertises a clone
// (same name, same 0xFFE0 service) so the official phone app connects to the board
// instead. Every write the app makes and every notification the module sends is
// forwarded and logged over serial. That log is the protocol.
//
// Nothing is written to the module except what the official app itself writes.
// The TI firmware-update service (f000ffc0) is deliberately not mirrored.
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <algorithm>

static const char *MATCHES[] = {"asgc2rb", "gc2rb"};  // lower case substring match
static const uint16_t SVC_UUID = 0xFFE0;
static const int NCHAR = 6;  // 0xFFE1 .. 0xFFE6

struct Msg {
  uint8_t dir;  // 0 = app to module (write), 1 = module to app (notify), 2 = app read
  uint8_t idx;  // 1..6 for FFE1..FFE6
  uint16_t len;
  uint8_t data[244];
};

static QueueHandle_t q;
static NimBLEServer *server;
static NimBLEClient *real = nullptr;
static NimBLERemoteCharacteristic *rc[NCHAR + 1];
static NimBLECharacteristic *cc[NCHAR + 1];
static volatile bool realUp = false;
static volatile bool needAdvert = false;
static volatile bool phoneUp = false;
static std::string realName;
static std::string realMfg;
static std::string realAdv;  // raw advertising payload of the real module
static std::string clean(std::string s) { s.erase(std::remove(s.begin(), s.end(), '\r'), s.end()); return s; }

static void printHex(const uint8_t *d, size_t n, size_t maxn = 64) {
  for (size_t i = 0; i < n && i < maxn; i++) Serial.printf("%02X ", d[i]);
  if (n > maxn) Serial.print("...");
}

static void enqueue(uint8_t dir, uint8_t idx, const uint8_t *d, size_t n) {
  Msg m;
  m.dir = dir;
  m.idx = idx;
  m.len = n > sizeof(m.data) ? sizeof(m.data) : n;
  if (m.len) memcpy(m.data, d, m.len);
  xQueueSend(q, &m, 0);
}

static int idxOf(NimBLECharacteristic *c) {
  for (int i = 1; i <= NCHAR; i++) if (cc[i] == c) return i;
  return 0;
}
static int idxOf(NimBLERemoteCharacteristic *c) {
  for (int i = 1; i <= NCHAR; i++) if (rc[i] == c) return i;
  return 0;
}

class CharCb : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic *c) override {
    std::string v = c->getValue();
    enqueue(0, idxOf(c), (const uint8_t *)v.data(), v.size());
  }
  void onRead(NimBLECharacteristic *c) override { enqueue(2, idxOf(c), nullptr, 0); }
  void onSubscribe(NimBLECharacteristic *c, ble_gap_conn_desc *, uint16_t subValue) override {
    uint8_t v = (uint8_t)subValue;
    enqueue(3, idxOf(c), &v, 1);
  }
};
static CharCb charCb;

class SrvCb : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *) override { phoneUp = true; }
  void onDisconnect(NimBLEServer *) override {
    phoneUp = false;
    needAdvert = true;
  }
};
static SrvCb srvCb;

class CliCb : public NimBLEClientCallbacks {
  void onDisconnect(NimBLEClient *) override { realUp = false; }
#ifdef PAIR
  void onAuthenticationComplete(ble_gap_conn_desc *d) override {
    Serial.printf("PAIRING complete: encrypted=%d authenticated=%d bonded=%d keysize=%d\n", (int)d->sec_state.encrypted,
                  (int)d->sec_state.authenticated, (int)d->sec_state.bonded, (int)d->sec_state.key_size);
  }
#endif
};
static CliCb cliCb;

static void onNotify(NimBLERemoteCharacteristic *c, uint8_t *d, size_t n, bool) {
  enqueue(1, idxOf(c), d, n);
}

static bool matches(std::string name) {
  std::transform(name.begin(), name.end(), name.begin(), ::tolower);
  for (auto *m : MATCHES) if (name.find(m) != std::string::npos) return true;
  return false;
}

static void startAdvertising() {
  // Layout copied from the real module: service UUID and manufacturer data in the
  // primary packet, the name (with its trailing CR) in the scan response.
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  NimBLEAdvertisementData ad;
  if (!realAdv.empty()) {
    // Byte-for-byte copy of the real module's advertising packet.
    ad.addData(realAdv);
    adv->setAdvertisementData(ad);
    adv->setScanResponse(false);
  } else {
    ad.setFlags(0x06);
    ad.setCompleteServices(NimBLEUUID(SVC_UUID));
    if (!realMfg.empty()) ad.setManufacturerData(realMfg);
    adv->setAdvertisementData(ad);
    NimBLEAdvertisementData sr;
    sr.setName(realName);
    adv->setScanResponseData(sr);
    adv->setScanResponse(true);
  }
  adv->start();
  Serial.printf("ADVERTISING clone '%s'. Open the official app now.\n", clean(realName).c_str());
}

static bool connectReal() {
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setActiveScan(true);
  Serial.println("Scanning for module...");
  NimBLEScanResults res = scan->start(6, false);
  for (int i = 0; i < res.getCount(); i++) {
    NimBLEAdvertisedDevice d = res.getDevice(i);
    // The name can be missing from the packet we caught (it lives in the scan response),
    // so also match the module's manufacturer data: FF FF + its address 10:55:44:36:40:49.
    static const uint8_t MFG[] = {0xFF, 0xFF, 0x10, 0x55, 0x44, 0x36, 0x40, 0x49};
    bool mfgHit = d.haveManufacturerData() && d.getManufacturerData() == std::string((const char *)MFG, sizeof(MFG));
    if (!matches(d.getName()) && !mfgHit) continue;

    real = NimBLEDevice::createClient();
    real->setClientCallbacks(&cliCb, false);
#ifdef LINK_PARAMS
    // The module's preferred values (GAP 0x2A04): 20 to 40 ms interval, latency 0, 6 s timeout.
    real->setConnectionParams(16, 32, 0, 600);  // interval in 1.25 ms units, timeout in 10 ms units
#endif
    if (!real->connect(&d)) {
      Serial.println("connect failed");
      NimBLEDevice::deleteClient(real);
      real = nullptr;
      continue;
    }
#ifdef PAIR
    // Ask the module for an encrypted, bonded link (Just Works, no passkey).
    Serial.println("Requesting pairing with the module...");
    bool sec = real->secureConnection();
    Serial.printf("secureConnection() returned %d\n", (int)sec);
    delay(1500);
#endif
    NimBLERemoteService *svc = real->getService(NimBLEUUID(SVC_UUID));
    if (!svc) {
      Serial.println("module has no 0xFFE0 service");
      real->disconnect();
      continue;
    }
    // Raw advertisement of the real module, so the clone can be made to match byte for byte.
    Serial.printf("REAL ADV addr=%s addrType=%d advType=%d rssi=%d payload(%u): ",
                  d.getAddress().toString().c_str(), (int)d.getAddress().getType(),
                  (int)d.getAdvType(), (int)d.getRSSI(), (unsigned)d.getPayloadLength());
    printHex(d.getPayload(), d.getPayloadLength(), 62);
    Serial.println();
    realAdv = std::string((const char *)d.getPayload(), d.getPayloadLength());
    // Sometimes only the 17 byte primary packet is caught (no name, no service data).
    // Use the full 27 byte packet recorded earlier in that case.
    static const uint8_t FULL_ADV[] = {0x02, 0x01, 0x05, 0x03, 0x02, 0xE0, 0xFF, 0x09, 0xFF, 0xFF, 0xFF, 0x10, 0x55, 0x44,
                                       0x36, 0x40, 0x49, 0x02, 0x09, 0x0D, 0x06, 0x16, 0x33, 0x33, 0x34, 0x35, 0x36};
    if (realAdv.size() < sizeof(FULL_ADV)) {
      Serial.printf("caught only %u advert bytes, using the recorded 27 byte packet\n", (unsigned)realAdv.size());
      realAdv = std::string((const char *)FULL_ADV, sizeof(FULL_ADV));
    }
    realName = d.getName();
    if (!matches(realName)) {
      // Name not in the caught packet: use the GAP device name, else the recorded one.
      NimBLERemoteService *gap = real->getService(NimBLEUUID((uint16_t)0x1800));
      NimBLERemoteCharacteristic *nm = gap ? gap->getCharacteristic(NimBLEUUID((uint16_t)0x2A00)) : nullptr;
      std::string gn;
      if (nm && nm->canRead()) gn = std::string(nm->readValue());
      Serial.printf("name in packet was '%s', GAP name '%s'\n", clean(realName).c_str(), clean(gn).c_str());
      realName = matches(gn) ? gn : std::string("GC2RB48300087\r");
    }
    realMfg = d.haveManufacturerData() ? d.getManufacturerData() : std::string();
    Serial.printf("CONNECTED to module '%s' %s\n", clean(realName).c_str(), d.getAddress().toString().c_str());

    Serial.printf("  link to module: MTU=%u\n", (unsigned)real->getMTU());
    {
      ble_gap_conn_desc cd;
      if (ble_gap_conn_find(real->getConnId(), &cd) == 0)
        Serial.printf("  link params: interval=%.2f ms latency=%u timeout=%u ms\n", cd.conn_itvl * 1.25,
                      (unsigned)cd.conn_latency, (unsigned)cd.supervision_timeout * 10);
    }
    for (int i2 = 1; i2 <= NCHAR; i2++) {
      rc[i2] = svc->getCharacteristic(NimBLEUUID((uint16_t)(SVC_UUID + i2)));
      if (!rc[i2]) continue;
      Serial.printf("  ffe%d handle=0x%04x props: read=%d write=%d writeNR=%d notify=%d indicate=%d\n", i2,
                    (unsigned)rc[i2]->getHandle(), (int)rc[i2]->canRead(), (int)rc[i2]->canWrite(),
                    (int)rc[i2]->canWriteNoResponse(), (int)rc[i2]->canNotify(), (int)rc[i2]->canIndicate());
      // List descriptors (CCCD, user description ...). Reading them is harmless.
      for (auto *ds : *rc[i2]->getDescriptors(true)) {
        Serial.printf("    ffe%d descriptor %s", i2, ds->getUUID().toString().c_str());
        if (ds->getUUID() == NimBLEUUID((uint16_t)0x2901)) Serial.printf(" = '%s'", std::string(ds->readValue()).c_str());
        Serial.println();
      }
#ifdef LATE_SUB
      // Subscribe on the real module only when the app subscribes on the clone.
      if (rc[i2]->canNotify()) Serial.printf("  ffe%d: waiting for the app to subscribe\n", i2);
      else
#endif
      if (rc[i2]->canNotify()) {
        bool ok = rc[i2]->subscribe(true, onNotify);
        Serial.printf("  ffe%d subscribe(notify) ok=%d\n", i2, (int)ok);
      } else if (rc[i2]->canIndicate()) {
        bool ok = rc[i2]->subscribe(false, onNotify);
        Serial.printf("  ffe%d subscribe(indicate) ok=%d\n", i2, (int)ok);
      }
      if (rc[i2]->canRead()) {
        std::string v = rc[i2]->readValue();
        cc[i2]->setValue(v);
      }
    }
    realUp = true;
    needAdvert = true;
    scan->clearResults();
    return true;
  }
  scan->clearResults();
  Serial.println("module not found, retrying");
  return false;
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== Golf cart BMS proxy logger v3 ===");
  q = xQueueCreate(24, sizeof(Msg));
  NimBLEDevice::init("GC2RB-proxy");
  NimBLEDevice::setMTU(247);
#ifdef PAIR
  NimBLEDevice::setSecurityAuth(true, false, true);  // bonding, no MITM, secure connections
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
#endif

  server = NimBLEDevice::createServer();
  server->setCallbacks(&srvCb);
  NimBLEService *svc = server->createService(NimBLEUUID(SVC_UUID));
  uint32_t props[NCHAR + 1] = {
      0,
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE_NR,
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE_NR,
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE_NR,
      NIMBLE_PROPERTY::NOTIFY,
      NIMBLE_PROPERTY::READ,
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR,
  };
  for (int i = 1; i <= NCHAR; i++) {
    cc[i] = svc->createCharacteristic(NimBLEUUID((uint16_t)(SVC_UUID + i)), props[i]);
    cc[i]->setCallbacks(&charCb);
    if (props[i] & NIMBLE_PROPERTY::READ) {
      uint8_t zeros[128] = {0};
      cc[i]->setValue(zeros, sizeof(zeros));
    }
  }
  svc->start();
  server->start();  // must happen before any connection exists
}

void loop() {
#ifdef CLONE_ONLY
  // Advertisement test with no module present: nothing is forwarded anywhere.
  // Name and manufacturer data are the values recorded in docs/HANDOFF.md.
  static bool started = false;
  if (!started) {
    started = true;
    realName = std::string("GC2RB48300087\r");
    const uint8_t mfg[] = {0xFF, 0xFF, 0x10, 0x55, 0x44, 0x36, 0x40, 0x49};
    realMfg = std::string((const char *)mfg, sizeof(mfg));
    // Real packet captured with the module in range (see docs/HANDOFF.md).
    const uint8_t raw[] = {0x02, 0x01, 0x05, 0x03, 0x02, 0xE0, 0xFF, 0x09, 0xFF, 0xFF, 0xFF, 0x10, 0x55, 0x44,
                           0x36, 0x40, 0x49, 0x02, 0x09, 0x0D, 0x06, 0x16, 0x33, 0x33, 0x34, 0x35, 0x36};
    realAdv = std::string((const char *)raw, sizeof(raw));
    startAdvertising();
  }
  static uint32_t lastLog = 0;
  Msg mo;
  while (xQueueReceive(q, &mo, pdMS_TO_TICKS(50)) == pdTRUE) {
    Serial.printf("[%10lu] %s ffe%d len=%u: ", millis(), mo.dir == 0 ? "APP>(nothing)" : "APP reads", mo.idx, (unsigned)mo.len);
    printHex(mo.data, mo.len);
    Serial.println();
  }
  if (millis() - lastLog > 5000) {
    lastLog = millis();
    Serial.printf("clone-only: advertising=%d phone=%d\n", (int)NimBLEDevice::getAdvertising()->isAdvertising(), (int)phoneUp);
  }
  if (!phoneUp && !NimBLEDevice::getAdvertising()->isAdvertising()) startAdvertising();
  return;
#endif
  if (!realUp) {
    if (real && real->isConnected()) real->disconnect();
    if (phoneUp) server->disconnect(0);
    connectReal();
    return;
  }

  static uint32_t lastBeat = 0;
  bool advertising = NimBLEDevice::getAdvertising()->isAdvertising();
  if (millis() - lastBeat > 5000) {
    lastBeat = millis();
    Serial.printf("status: module=%d advertising=%d phone=%d\n", (int)realUp, (int)advertising, (int)phoneUp);
  }
  if (!phoneUp && !advertising) needAdvert = true;

  if (needAdvert && !phoneUp) {
    needAdvert = false;
    startAdvertising();
  }

  Msg m;
  while (xQueueReceive(q, &m, pdMS_TO_TICKS(50)) == pdTRUE) {
    if (m.dir == 0) {
      Serial.printf("[%10lu] APP>MOD ffe%d len=%u: ", millis(), m.idx, (unsigned)m.len);
      printHex(m.data, m.len);
      Serial.println();
      if (rc[m.idx]) {
        bool wr = rc[m.idx]->writeValue(m.data, m.len, rc[m.idx]->canWrite());
        Serial.printf("   forwarded to module: %s\n", wr ? "ok" : "FAILED");
      }
    } else if (m.dir == 1) {
      Serial.printf("[%10lu] MOD>APP ffe%d len=%u: ", millis(), m.idx, (unsigned)m.len);
      printHex(m.data, m.len);
      Serial.println();
      if (cc[m.idx]) {
        cc[m.idx]->setValue(m.data, m.len);
        cc[m.idx]->notify();
      }
    } else if (m.dir == 3) {
      Serial.printf("[%10lu] APP subscribes ffe%d value=%u\n", millis(), m.idx, (unsigned)m.data[0]);
#ifdef LATE_SUB
      if (rc[m.idx] && rc[m.idx]->canNotify()) {
        bool ok = rc[m.idx]->subscribe((m.data[0] & 1) != 0, onNotify);
        Serial.printf("   mirrored to module: %s\n", ok ? "ok" : "FAILED");
      }
#endif
    } else {
      Serial.printf("[%10lu] APP reads ffe%d\n", millis(), m.idx);
    }
  }
}
