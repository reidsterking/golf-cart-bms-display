// Golf cart battery dashboard for the ESP32 Cheap Yellow Display (ESP32-2432S028R).
// Default build reads the real batteries over Bluetooth. Build env "cyd-demo" uses fake data.
#include <Arduino.h>
#include <TFT_eSPI.h>
#include <lvgl.h>
#include <esp_system.h>
#include "model.h"
#include "ble_source.h"
#include "sim_source.h"
#include "screen_power.h"
#include "touch.h"
#include "history.h"
#include "ui/ui.h"

// Panel quirks. If colors look inverted, set CYD_INVERT to 1.
#ifndef CYD_INVERT
#define CYD_INVERT 0
#endif
// Touch calibration (raw ADC range of the XPT2046 mapped to the screen).
static const int TOUCH_X_MIN = 200, TOUCH_X_MAX = 3700;
static const int TOUCH_Y_MIN = 240, TOUCH_Y_MAX = 3800;

static const int W = 320, H = 240;
static TFT_eSPI tft;
static lv_disp_draw_buf_t drawBuf;
static lv_color_t buf[W * 20];

static void flush(lv_disp_drv_t *d, const lv_area_t *a, lv_color_t *c) {
  uint32_t w = a->x2 - a->x1 + 1, h = a->y2 - a->y1 + 1;
  tft.startWrite();
  tft.setAddrWindow(a->x1, a->y1, w, h);
  tft.pushColors((uint16_t *)&c->full, w * h, true);
  tft.endWrite();
  lv_disp_flush_ready(d);
}

static volatile bool fingerDown = false;  // for the screen power logic
static bool swallowTouch = false;         // the tap that wakes the screen must not press anything

static void readTouch(lv_indev_drv_t *, lv_indev_data_t *data) {
  int rx = 0, ry = 0;
  bool pressed = touch_read(rx, ry);
  fingerDown = pressed;
  if (!pressed) swallowTouch = false;
  else if (!screen_power_on()) swallowTouch = true;
  static bool wasDown = false;
  if (pressed && !wasDown) Serial.printf("touch raw %d,%d%s\n", rx, ry, swallowTouch ? " (wakes the screen)" : "");
  wasDown = pressed;
  if (pressed && !swallowTouch) {
    int x = map(rx, TOUCH_X_MIN, TOUCH_X_MAX, 0, W);
    int y = map(ry, TOUCH_Y_MIN, TOUCH_Y_MAX, 0, H);
    data->point.x = constrain(x, 0, W - 1);
    data->point.y = constrain(y, 0, H - 1);
    data->state = LV_INDEV_STATE_PR;
  } else {
    data->state = LV_INDEV_STATE_REL;
  }
}

// Why the chip restarted. A normal power up or a flash from the Mac is not a fault.
static uint8_t bootFault() {
  switch (esp_reset_reason()) {
    case ESP_RST_PANIC: return 1;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return 2;
    case ESP_RST_BROWNOUT: return 3;
    default: return 0;
  }
}

void setup() {
  Serial.begin(115200);
  tft.init();
  tft.setRotation(1);  // landscape, USB connector on the left
  tft.invertDisplay(CYD_INVERT);
  tft.fillScreen(TFT_BLACK);
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);  // backlight on; screen_power switches it off when the cart is idle
  screen_power_init(millis());

  touch_begin();  // software SPI, so the SD card can have the hardware bus

  lv_init();
  lv_disp_draw_buf_init(&drawBuf, buf, NULL, W * 20);
  static lv_disp_drv_t dispDrv;
  lv_disp_drv_init(&dispDrv);
  dispDrv.hor_res = W;
  dispDrv.ver_res = H;
  dispDrv.flush_cb = flush;
  dispDrv.draw_buf = &drawBuf;
  lv_disp_drv_register(&dispDrv);

  static lv_indev_drv_t indevDrv;
  lv_indev_drv_init(&indevDrv);
  indevDrv.type = LV_INDEV_TYPE_POINTER;
  indevDrv.read_cb = readTouch;
  lv_indev_drv_register(&indevDrv);

  ui_init();
#ifndef DEMO_DATA
  // Driving history on the SD card. The end of the previous drive goes back on the power
  // graph. Demo builds never touch the card, so fake numbers can not end up in the history.
  Serial.printf("heap before history: free %u, largest block %u\n", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
  history_begin();
  Serial.printf("heap after history: free %u, largest block %u\n", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
  static int16_t pre[147];
  int preN = history_preload(pre, 147);
  if (preN > 0) ui_preload(pre, 147);
  ble_start();
#endif
}

void loop() {
  static uint32_t lastData = 0;
  static Snapshot snap;
  static Alerts alerts;
  uint32_t now = millis();
  if (now - lastData >= 2000) {
    lastData = now;
#ifdef DEMO_DATA
    sim_step(snap, now);  // fake numbers, labeled DEMO DATA on screen
#else
    ble_snapshot(snap);   // real batteries only
    snap.sdState = history_state();
    history_log(snap, ui_charging(), now);
    history_drive(snap.drive);
    snap.sdLow = history_card_low();
    // Reported for the first minute only, so it clears and the screen can read ALL CLEAR again.
    static bool bootNoticeDone = false;
    if (now > 60000) bootNoticeDone = true;
    snap.bootFault = bootNoticeDone ? 0 : bootFault();
    snap.lowMemory = ESP.getFreeHeap() < 10000;
#endif
    alerts_eval(snap, alerts, now);
    ui_update(snap, alerts);
  }

  // Backlight: off when the cart has pulled almost no power for a while, on when it pulls
  // power again, on a tap, or on a new warning. The screen keeps updating while dark.
  static bool backlight = true;
  bool wantOn = screen_power_step(now, snap, alerts, ui_charging(), fingerDown);
  if (wantOn != backlight) {
    backlight = wantOn;
    digitalWrite(TFT_BL, wantOn ? HIGH : LOW);
    Serial.printf("screen %s%s%s\n", wantOn ? "on (" : "off", wantOn ? screen_power_reason() : "", wantOn ? ")" : "");
  }

  static uint32_t lastHeap = 0;
  if (now - lastHeap >= 30000) {
    lastHeap = now;
    lv_mem_monitor_t mon;
    lv_mem_monitor(&mon);
    Serial.printf("heap free %u, largest block %u | lvgl pool %u, free %u, most ever used %u%%\n", (unsigned)ESP.getFreeHeap(),
                  (unsigned)ESP.getMaxAllocHeap(), (unsigned)mon.total_size, (unsigned)mon.free_size, (unsigned)mon.used_pct);
  }

  lv_timer_handler();
  delay(5);
}
