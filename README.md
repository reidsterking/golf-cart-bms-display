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

## Driving history (microSD)

Put a FAT32 microSD card in the board. Every power-up writes its own file in `/bms` on the card,
one 40 byte record every 2 s while driving, every 10 s while charging and every 30 s when idle,
flushed as it goes, so a power cut loses a couple of seconds at most. At boot the Power page is
pre-filled with the end of the previous drive, with a gap where the display was off. A missing or
failing card raises an info alert. Demo builds never touch the card.

The Drive page uses the same drive rules as `tools/bms_log.py` (a drive starts at 1 A of discharge
and ends after 10 minutes without it, or when charging starts), so the numbers match on both.

Read it on the Mac:

```
python3 tools/bms_log.py "/Volumes/<card name>/bms" --csv drive.csv
```

The record layout is in `src/history_core.h`. It already has fields for GPS position, speed and a
real clock, which stay empty until a GPS module is added (time is seconds since boot until then).
The card uses the hardware SPI bus, so the touch controller is read in software (`src/touch.cpp`).
Memory is tight with Bluetooth running: the SD driver costs about 22 KB of the ESP32's heap and the
board prints its free heap every 30 s on serial.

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
- `src/ui/` LVGL dashboard. Screens: Glance (driving and idle), Charging (replaces Glance automatically while charging), Power graph, Drive (energy used, peak power, share of energy above 3 kW, voltage sag and hottest battery for the drive in progress or the last one, from the SD card history), Alerts. Swipe, or tap the left or right half of the dot strip, to change page. Screenshots in `docs/screens/`.
- `src/alerts.cpp` alert rules
- `src/sim_source.cpp` simulated data, to be replaced by the Bluetooth source
- `src/ble_source.cpp` live source: one link to the module, decoder still a stub
- `tools/proxy/` BLE man-in-the-middle logger used to learn the module protocol
- `docs/screens/` screenshots

## Board notes

If colors look inverted, build with `-DCYD_INVERT=1`. If touches land in the wrong place, adjust the `TOUCH_*` constants at the top of `src/main.cpp`.
