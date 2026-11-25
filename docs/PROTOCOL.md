# GC2RB module protocol

Learned on 2026-11-25 from a PacketLogger capture of the official Epoch Pro app on a Mac talking
directly to the module (batteries idle, about 33 % charged). The raw capture is not stored in the
repo because it also contains unrelated Bluetooth traffic from the Mac. `tools/bms_decode.py` reads
such a capture and prints the decoded fields.

## Connection sequence (what the app does)
1. Connect, exchange MTU (the module allows 131 bytes).
2. Discover services. The module has GAP 0x1800 (handles 0x0001-0x0009), GATT 0x1801
   (0x000A-0x000D), FFE0 (0x000E-0x001B) and the TI update service f000ffc0 (0x001C-0x0024).
   The app never touches the update service.
3. Write 0x0002 (indications) to the Service Changed CCCD, handle 0x000D (standard GATT).
4. Write 0x0001 (notifications) to the FFE4 CCCD, handle 0x0017.
5. Read the GAP device name (the module returns a single carriage return).
6. About 5 s later send requests.

Step 3 is not required. A board using the Arduino core's Bluetooth stack (Bluedroid) got replies
without it, and a board using NimBLE got none even with it, on the same module and the same
connection parameters. The module accepts NimBLE's writes (the radio acknowledges them) but never
answers. Cause unknown; use Bluedroid (`BLEDevice.h`) on the ESP32.

## Framing
`0xFA | addr | func | payload | CRC16`. CRC-16/MODBUS over the whole frame including 0xFA,
low byte first. Requests go to FFE1 (handle 0x0010, write without response). Replies arrive as
notifications on FFE4 (handle 0x0016) in 20 byte pieces; join them until the CRC checks out.
Replies come about 100 to 250 ms after the request.

## Requests seen
| Name | Frame | Reply |
| --- | --- | --- |
| ping | `FA 00 F1 00 75 6C` | echoed unchanged |
| unknown A | `FA F3 16 EA 64 00 00 01 C9 EE` | `FA F3 16 00 02 01 22 3C 46` |
| unknown B | `FA F3 16 75 FC 01 00 02 63 53` | `FA F3 16 01 04 C8 78 00 00 06 AC` |
| system block | `FA F3 16 76 54 01 00 37 C7 24` | 117 bytes, 110 data bytes |
| battery 1 block | `FA F3 16 75 F8 01 00 52 62 5F` | 171 bytes, 164 data bytes |
| battery 2 block | `FA F3 16 75 F8 02 00 52 92 5F` | 171 bytes, 164 data bytes |
| read 0x9DC7 x2 | `FA F2 03 9D C7 00 02 0F 8D` | `FA F2 03 04 00 00 00 00 ED 0C` |
| read 0x9DC6 x1 | `FA F2 03 9D C6 00 01 1E 4C` | `FA F2 03 02 D0 01 10 10` |

Block read: `FA F3 16 <reg hi> <reg lo> <index> 00 <register count> CRC`, reply
`FA F3 16 <index> <byte count> <data> CRC` (byte count = 2 x register count). All requests are
reads. After the opening exchange the app repeats system block, battery 1, battery 2 every 5 s,
about 300 ms apart.

The app also sent two long frames (22 and 23 bytes, beginning `FA 00 F1 02` and `FA 00 F0 01`)
only on a fresh connection through the relay, never in the direct capture. They look like
configuration frames and are not needed.

## System block (110 bytes, big-endian 16 bit words)
| Word | Meaning | Check |
| --- | --- | --- |
| 4 | SOC in percent | 33, the app showed 33 |
| 7 | volts x 100 | 53.39, the app showed 53.4 |
| 8 | amps x 10, signed | -0.3 at idle, the app showed 0.0 |
| 9 | temperature x 10 in C | 20.0, the app showed 20.0 |
| 0 | charge limit x 10 | 58.4 (guess) |
| 5 | state of health percent | 100 (guess) |

## Battery block (164 bytes = 82 words)
| Word | Meaning | Check |
| --- | --- | --- |
| 7 | design capacity in mAh | 30000, the app showed 60.0 Ah for two |
| 23 | volts x 100 | 53.39 and 53.40 |
| 24 | amps x 10, signed | -0.1 and -0.2 at idle |
| 33 | SOC x 10 | 330 and 340, the app showed 33 % and 34 % |
| 36 to 51 | 16 cell voltages in mV | about 3.34 V each |
| 52 to 58 | temperatures in C | 20, 20, 20, 20, 26, 21, 21 (meaning of each unknown) |
| last 9 bytes | serial number as ASCII | 130030716 and 130030078; the app showed 0716 and 0078 |

## Not yet known
- Sign of the current. The app showed +14.9 A while charging. During a live run the system block
  read -9.6 to -11.9 A while the pack voltage sagged from 53.1 V to 52.7 V, so raw negative is
  discharge and raw positive is charge. The firmware maps this to the model (positive = discharging).
  The system block value is about twice a single battery's value (two packs in parallel).
- Meaning of the unknown requests and of the other words in the blocks (alarm and protection
  flags are probably in there).
