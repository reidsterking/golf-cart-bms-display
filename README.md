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

## Alerts

The full list with a code for each is in [docs/ERRORS.md](docs/ERRORS.md). The rules and every limit are at the top of `src/alerts.cpp`. "Listed" limits are the ratings
retailers publish for the Epoch 48V 30Ah GC2 (not checked against an Epoch datasheet). The rest
are our own choices. Temperatures below are shown as on the screen.

| Alert | Warning | Critical | Limit from |
|---|---|---|---|
| Charge level | under 20% | under 10% | ours |
| Hot, driving or parked | over 122°F | over 140°F | critical listed |
| Hot while charging | over 113°F | over 131°F | critical listed |
| Cold, not charging | under 14°F | under -4°F | critical listed |
| Too cold to charge (info, not charging) | under 32°F | | listed |
| Charging when frozen | | under 32°F | listed |
| Discharge current per battery | over 60 A for 30 s | over 100 A for 10 s | listed |
| Charge current per battery | over 32 A | | listed 30 A |
| Cell overvoltage | over 3.65 V | over 3.75 V | ours |
| Cell low | under 2.80 V | under 2.50 V | ours |
| Cells apart, at rest | over 0.10 V | over 0.30 V | ours |
| Battery overvoltage | over 58.4 V | over 60 V | ours |
| Battery undervoltage | under 44.8 V | under 42 V | ours |
| Batteries' charge apart, at rest | over 10% | | ours |

Also: battery full (info), no readings, unreadable data, module not found or connection lost,
SD card problem or almost full, display restarted after a crash, freeze or power dip, and display
low on memory. The module's own protection flags are not decoded, so a BMS cut-off or short
circuit is not reported as such.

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
