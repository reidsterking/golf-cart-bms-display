# Golf Cart BMS Display

Dashboard for two 48 V Epoch GC2 batteries on an ESP32 "Cheap Yellow Display" (ESP32-2432S028R, 320x240 touch).
One Bluetooth module (advertises as `GC2RB<number>`) serves both batteries.

## Status

| Part | State |
| --- | --- |
| Dashboard UI (overview, power graph, alerts) | Built, verified in the desktop renderer and compiles for the board. Live data reaches it over Bluetooth (checked on the serial log); the screen itself still needs a visual check on the cart. |
| Alert engine (debounced, hysteresis) | Built, placeholder thresholds |
| Bluetooth link to the module | Working. Uses the Arduino core's Bluetooth stack (Bluedroid); the module ignores NimBLE. Sends only read requests. |
| Decoding battery readings | Working for both batteries (serial, volts, amps, SOC, temperature, capacity). See `docs/PROTOCOL.md`. Alert thresholds are still placeholders. |

## Environments

```bash
pio run -e cyd -t upload       # dashboard, REAL battery data only
pio run -e cyd-demo -t upload  # same UI with fake data, labeled DEMO DATA on screen
pio run -e proxy -t upload   # BLE protocol logger, see tools/proxy
pio run -e native            # desktop build that renders the UI to images
```

Render screenshots:

```bash
pio run -e native && mkdir -p sim/out && .pio/build/native/program sim/out && python3 sim/ppm2png.py sim/out 3
```

## Layout

- `src/model.h` data model; the only thing the UI depends on
- `src/ui/` LVGL dashboard. Screens: Glance (driving and idle), Charging (replaces Glance automatically while charging), Power graph, Alerts. Swipe, or tap the left or right half of the dot strip, to change page. Screenshots in `docs/screens/`.
- `src/alerts.cpp` alert rules
- `src/sim_source.cpp` simulated data, to be replaced by the Bluetooth source
- `src/ble_source.cpp` live source: one link to the module, decoder still a stub
- `tools/proxy/` BLE man-in-the-middle logger used to learn the module protocol
- `docs/screens/` screenshots

## Board notes

If colors look inverted, build with `-DCYD_INVERT=1`. If touches land in the wrong place, adjust the `TOUCH_*` constants at the top of `src/main.cpp`.
