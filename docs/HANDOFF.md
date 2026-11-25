# Handoff: golf cart battery display

Written for a Claude session that runs directly on the user's Mac with access to the board and Bluetooth.

## Goal
A professional-looking dashboard on an ESP32 "Cheap Yellow Display" (ESP32-2432S028R, 320x240 touch, chip ESP32-D0WD-V3) mounted in a golf cart. It must show, for two 48 V Epoch GC2 lithium batteries: charge of each, current the cart is pulling, remaining energy, temperature (Fahrenheit), electrical activity, and warnings. The user wants warnings that are not noisy (the official app nags) and is concerned about not continuously charging the batteries.

## User preferences
Be direct and honest, challenge weak assumptions, rate ideas out of 10, say when unsure. Never use em dashes in anything written, including code comments and commits. The user wants a real working result, not a demo, and is understandably frustrated by round trips.

## What is done and working
- Dashboard UI (LVGL 8.3): Overview, Power graph, Alerts. Fahrenheit. Alerts auto-jump to the Alerts page on a new or worse alert, flash until muted by tapping the row, then the UI stays wherever the user goes until another new alert. Title "EPOCH 48V". Verified in a desktop renderer and on the real board (demo build looked good).
- Alert engine with debounce (src/alerts.cpp). Thresholds and the 30 Ah capacity are placeholders.
- Live Bluetooth source (src/ble_source.cpp): connects to the one module, read-only, `decode()` is an empty stub. Default `cyd` build shows `--` and "no readings" alerts, never fake data. `cyd-demo` build shows simulated data labeled DEMO DATA.
- Repo: github.com/reidsterking/golf-cart-bms-display (private), branch main.

## (RESOLVED 2026-11-25, see docs/PROTOCOL.md) The blocker was: the module's protocol was unknown
There is ONE Bluetooth module serving BOTH batteries. It advertises as `GC2RB48300087` (the name ends with a carriage return, 0x0D), address 10:55:44:36:40:49, advertising service 0xFFE0 and manufacturer data `FF FF 10 55 44 36 40 49`. The name suggests 48 V, 30 Ah, serial 0087 (an inference).

GATT as read from the module:
- Service 0xFFE0: FFE1, FFE2, FFE3 (read, write-no-response, 128 bytes), FFE4 (notify), FFE5 (read, 128 bytes), FFE6 (read, write, write-no-response, 128 bytes). All reads were zeros.
- Service f000ffc0 (TI over-the-air firmware update): ffc1, ffc2. NEVER WRITE TO THESE. A bad write could brick the module.
- Standard 0x1800 and 0x1801 services.

The module accepts only one connection at a time.

Ruled out so far:
- The module publishing readings by itself: subscribed to FFE4 for 60 s, polled every readable slot for 34 s, nothing changed.
- Active probe (tools/probe_active): six read-type request frames (Pylontech-style ASCII for addresses 1 and 2, protocol version, JBD basic info, Modbus read, bare CR) sent to FFE1, FFE2, FFE3 and FFE6. No reaction at all. Do not repeat or widen this blindly; unknown writes to a battery system carry risk.
- Reading the Epoch Pro app: it is a native Swift iOS app (installed on the Mac at /Applications/Epoch Pro.app, from the Mac App Store iPhone and iPad tab). No readable script bundles, no service UUID strings outside the encrypted binary.
- PacketLogger on the Mac (from Additional Tools for Xcode 26.6 RC): opened, said it was recording, showed no rows even while Epoch Pro was connected to the module. The macOS Bluetooth logging profile was not confirmed installed.
- Android decompile: no Android build of Epoch Pro found; the only Android Epoch app is "Epoch Li-ion" (package yep.epoch), likely a different product.

Still open:
1. Relay (tools/proxy): board connects to the real module, advertises a clone (same name, service, manufacturer data), forwards and logs everything the app writes. The Epoch Pro app on the Mac did not see the clone. It was never confirmed whether the clone is visible to ANY scanner. Next step: scan from the Mac. tools/mac_scan.py needs `bleak==0.22.3` with `pyobjc-*<11` (the Mac's system Python 3.9 cannot build pyobjc 12). Or use the LightBlue app. Compare the clone's advertisement with the real module's (the real one puts the name in the scan response and service plus manufacturer data in the primary packet).
2. Capture with an Android device later (user will borrow one). Needs Epoch Pro to exist on Android, unconfirmed. tools/btsnoop_att.py reads btsnoop_hci.log with no dependencies; tested only on a synthetic file.
3. iPhone capture via PacketLogger "New iOS Trace" with Apple's iPhone Bluetooth logging profile.
4. Plan B if Bluetooth stays a dead end: a current sensor on the main cable plus a voltage input for real total volts, amps and power. No per-battery data, needs high-current wiring.
5. Ask Epoch support for the protocol (low odds).

## Environment facts (the Mac)
- Apple silicon MacBook Air, system Python 3.9.6, no Homebrew, no gh CLI.
- PlatformIO Core 6.2.0 via `pip install --user` (PATH set in ~/.zshrc), platform espressif32 5.4.0, NimBLE-Arduino 1.4.3.
- Board serial port: /dev/cu.usbserial-110. Always pass `--upload-port` and `--port`. A leftover monitor process often holds the port; check with `lsof /dev/cu.usbserial-110`.
- Before any test that needs the module: quit Epoch Pro (Cmd+Q), toggle the Mac's Bluetooth off and on, keep the phone's Bluetooth off, and make sure the module is powered (the cart/batteries on).
- Terminal paste problems have been common: give single commands and keep them short.

## PlatformIO environments
`cyd` (live, default), `cyd-demo`, `proxy` (relay logger), `probe` (read-only poller), `probe-active` (the six frames), `native` (desktop screenshots: `pio run -e native && .pio/build/native/program sim/out && python3 sim/ppm2png.py sim/out 3`).

## Suggested first moves for the new session
1. Run the relay (`pio run -e proxy -t upload ...`) and scan from the Mac to see whether the clone is visible and what it advertises versus the real module. Fix the clone until the Epoch Pro app on the Mac lists and connects to it, then collect the writes it makes (lines starting APP>MOD).
2. If the app can never be made to accept the clone, pursue a capture (iPhone trace or the Android route).
3. Once requests and replies are known, write `decode()` in src/ble_source.cpp (it must fill both batteries, their own serial numbers, volts, amps, SOC, temperature, remaining Ah), replace the placeholder thresholds in src/alerts.cpp with real limits, and confirm on the display.
4. Never present simulated numbers as real.

## Findings from the first Mac session (module was out of range)
- The board port is now /dev/cu.usbserial-10 (was -110).
- A shell started by Claude Code cannot use Bluetooth (macOS kills it with a privacy error). Run scans through Terminal.app instead, e.g. `open -a Terminal <script.command>` with output redirected to a file. `python3 -I` ignores user-site packages, so run mac_scan.py without `-I`.
- `pio run -e proxy-clone -t upload` advertises the clone with no module present (forwards nothing). The Mac scan sees it: name `GC2RB48300087\r`, service FFE0, manufacturer data FFFF:105544364049. So the clone is visible to a scanner.
- Epoch Pro (Motive power module screen) still lists "No related device" with the clone advertising, even when frontmost and after relaunch. The board saw no connection attempt. Cause unknown. Untested ideas: name without the trailing CR, a different address type, advertising type or interval. The old clone layout (name in the primary packet, manufacturer data in the scan response) was the reverse of the real module; it is now matched to the real layout, which did not change the result.
- The relay now prints `REAL ADV ...` with the real module's raw payload, address type and advertising type when it connects. Use that to match the clone byte for byte once the module is in range.

## Findings with the module in range (read-only, no writes)
- Real module advertisement as captured by the board (ADV_IND, public address 10:55:44:36:40:49, 27 bytes):
  `02 01 05 | 03 02 E0 FF | 09 FF FF FF 10 55 44 36 40 49 | 02 09 0D | 06 16 33 33 34 35 36`
  i.e. flags 0x05 (not 0x06), an INCOMPLETE 16-bit service list (type 0x02) holding FFE0, manufacturer data FFFF+address, a complete local name that is only a carriage return (0x0D), and service data for UUID 0x3333 with payload `34 35 36` (ASCII "456").
- The GAP Device Name (0x2A00) is also just `0D`. The name `GC2RB48300087` could not be reproduced in this capture; where it came from is unverified. Matching on the name alone made the board miss the module, so the relay and probe now also match the manufacturer data.
- Preferred connection parameters (0x2A04): min 20 ms, max 40 ms, latency 0, timeout 6000 ms.
- All readable FFE slots (FFE1, FFE2, FFE3, FFE5, FFE6, 128 bytes each) read all zeros, no changes over 55 s, no FFE4 notifications. Voltage and SOC cannot be zero on a live battery, so these slots are not holding live readings; data only appears after a request from the app.
- The clone has been advertising the wrong packet (flags 0x06, complete list, full name). Next step: advertise the exact 27 bytes above as the clone's advertising data.

## Relay result (2026-11-25): the app accepts the clone, but no replies come back
- Advertising the exact 27 byte packet from the real module (flags 0x05, incomplete service list, FFFF+address, name CR, service data 0x3333 "456") makes Epoch Pro list the clone ("Motive power module" screen) and connect to it. So the earlier failure was the advertisement. The relay now copies the real payload (`realAdv`).
- Frames the app writes (all to FFE1, write without response, identical on two runs; all forwarded to the module with success):
  1. `FA 00 F1 02 FF FC FF E0 18 3C 80 80 FF FC FF E0 18 40 80 80 50 0D`
  2. `FA 00 F0 01 00 00 00 01 00 18 41 FF 80 FF FF FF FF FF FF FF FF 13 CA`
  3. `FA 00 F1 00 75 6C`
  4. `FA F3 16 EA 64 00 00 01 C9 EE`
  5. `FA F3 16 75 FC 01 00 02 63 53`
  6. `FA F2 03 9D C7 00 02 0F 8D`
  7. `FA F2 03 9D C6 00 01 1E 4C` (sent twice)
  8. `FA F3 16 EA 64 00 00 01 C9 EE` (repeated)
  Structure guess (unverified): FA start byte, 2 CRC-like bytes at the end. Frames 1 and 2 contain what look like 29 bit CAN ids and masks (183C8080, 18408080, 18 41 FF 80), so the module may be a CAN bridge that configures filters first. Treat as a hypothesis.
- The module never sent a notification (FFE4, subscribed, ok) and the app never read a slot, so through the relay the app shows Idle, 0 A, 0 V, 0%. The app resends after about 4.5 s with no reply.
- Real link to the module: MTU 131, so frame size is not the problem. FFE1/2/3 are read + write-no-response, FFE4 notify only, FFE5 read, FFE6 read/write/write-no-response.
- With the board held in reset and Epoch Pro connected directly, the app shows data (cart charging): Charging, 14.9 A, 60.0 Ah, 54.3 V, 808 W, 13.5 C, configuration 1S2P, and on Details two batteries with serial suffixes 0716 and 0078, each SOC 1%. So the module does reply to the app directly but not through the relay. Open question: why. Candidates: the module wants an encrypted/bonded link (the Mac may be bonded, the board is not), connection parameters, or a subscription to something the clone does not mirror.
- The user confirmed the batteries really were dead, so the app's 1% SOC was correct. (An earlier note here doubted it from the 54.3 V charging voltage; that doubt was wrong. Charging voltage under 14.9 A says little about SOC on a nearly empty pack.)

## Relay experiments that did NOT make the module reply (2026-11-25)
All of these were run with Epoch Pro connected to the clone while the module was charging; in every case the module accepted all forwarded writes and sent no notification, and the app showed Idle, 0 A, 0 V, 0%. Direct connection (no board) works and shows real data.
- `proxy-pair`: the board asks the module for a bonded link (Just Works). `secureConnection()` returned 0 and no pairing callback fired. The module appears not to pair.
- `proxy-late`: the board subscribes to FFE4 on the module only when the app subscribes on the clone (the app subscribes about 5 s before its first write, or 90 ms before it on a first connection). No change.
- `proxy-params`: the board connects with the module's preferred link settings (verified 40 ms interval, latency 0, 6000 ms timeout). No change.
- Descriptor listing: only FFE4 has a descriptor (0x2902). No user descriptions.
- Also ruled out earlier: advertisement (now an exact copy), MTU (131 on the module link), subscription success.
- The app sends frames 1 and 2 only on a first connection and frames 3 to 8 every time; it resends about 4.5 s after connecting when nothing comes back.
- Remaining ideas: (a) iPhone capture of the app talking directly to the module (PacketLogger, "New iOS Trace", Apple Bluetooth logging profile), best odds; (b) a random own-address on the board (the Mac connects with a random address, the board with its public one), low odds; (c) Android HCI snoop.

## Resolution (2026-11-25)
- Protocol decoded from a PacketLogger capture of Epoch Pro on the Mac (the Mac Bluetooth logging profile works). See docs/PROTOCOL.md and tools/bms_decode.py.
- The relay never got replies because the module ignores NimBLE as a central (same bytes, same link parameters, silent), while the Arduino core's Bluedroid stack and the Mac both get replies. The dashboard (`src/ble_source.cpp`) now uses Bluedroid with the `huge_app.csv` partition. Proxy and probe tools still use NimBLE and cannot talk to the module.
- `tools/mac_poll.py` polls the module from the Mac with bleak. `tools/probe_bd/` is the Bluedroid test.
- Still to do: replace placeholder thresholds in src/alerts.cpp with real limits, check the display on the cart, review unknown fields (alarm flags), reconnect behaviour over days, and remove the Bluetooth logging profile from the Mac (it logs private Bluetooth data and removes itself after 3 days).
