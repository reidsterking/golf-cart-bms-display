#!/usr/bin/env python3
"""Decode the Epoch GC2RB module protocol from a PacketLogger (.pklg) or btsnoop trace.

Standard library only.   python3 tools/bms_decode.py tools/epoch_direct_mac.pklg

Protocol (learned from a capture of the official app, see docs/PROTOCOL.md):
  frame   = 0xFA | addr | func | payload | CRC16   (CRC-16/MODBUS over the whole frame
            including 0xFA, low byte first)
  requests go to FFE1 (write without response), replies come back as notifications on FFE4
  split into 20 byte pieces; join them until the CRC checks out.
  Block read request: FA F3 16 <reg hi> <reg lo> <index> 00 <register count> CRC
  Block read reply:   FA F3 16 <index> <byte count> <data...> CRC
  System block  reg 0x7654 index 1 count 0x37 (110 bytes)
  Battery block reg 0x75F8 index 1 or 2 count 0x52 (164 bytes)
Fields marked (verified) match the numbers the app showed during the capture; the rest
are best guesses and are labelled as such.
"""
import struct
import sys

sys.path.insert(0, __file__.rsplit("/", 1)[0])
import btsnoop_att as bt  # noqa: E402

FFE1, FFE4 = 0x0010, 0x0016  # attribute handles of the module (from its service discovery)


def crc16(buf):
    c = 0xFFFF
    for x in buf:
        c ^= x
        for _ in range(8):
            c = (c >> 1) ^ 0xA001 if c & 1 else c >> 1
    return c


def frame_ok(f):
    return len(f) >= 5 and f[0] == 0xFA and crc16(f[:-2]) == struct.unpack("<H", f[-2:])[0]


def words(b):
    return list(struct.unpack(">%dH" % (len(b) // 2), b[: len(b) // 2 * 2]))


def s16(w):
    return w - 65536 if w >= 32768 else w


def decode_system(data):
    w = words(data)
    return {
        "soc_pct": w[4],                 # (verified) 33 while the app showed 33 %
        "volts": w[7] / 100.0,           # (verified) 53.39 while the app showed 53.4 V
        "amps": s16(w[8]) / 10.0,        # (verified idle) -0.3 while the app showed 0.0 A; sign: + is charge?
        "temp_c": w[9] / 10.0,           # (verified) 20.0 while the app showed 20.0 C
        "soh_pct": w[5],                 # guess: 100
        "charge_limit_v": w[0] / 10.0,   # guess: 58.4 V
    }


def decode_battery(data):
    w = words(data)
    serial = data[-9:].decode("ascii", "replace")  # (verified) ends with the number the app showed
    return {
        "serial": serial,
        "soc_pct": w[33] / 10.0,                 # (verified) 33.0 / 34.0 vs app 33 % / 34 %
        "volts": w[23] / 100.0,                  # (verified) 53.39 vs app 53.4 V (system)
        "amps": s16(w[24]) / 10.0,               # guess: same sign convention as the system block
        "design_ah": w[7] / 1000.0,              # (verified) 30.0, the app shows 60.0 Ah for two
        "cells_v": [x / 1000.0 for x in w[36:52]],   # 16 cell voltages in mV, plausible 3.34 V
        "temps_c": w[52:59],                     # guess: pack/cell/MOS temperatures in C
    }


def collect(path):
    data = open(path, "rb").read()
    import struct as st
    partial, t0, evts = {}, None, []
    for flags, ts, pkt in bt.records(data):
        if not pkt or pkt[0] != 2:
            continue
        sent = (flags & 1) == 0
        hdr, alen = st.unpack("<HH", pkt[1:5])
        conn, pb = hdr & 0xFFF, (hdr >> 12) & 3
        pl = pkt[5:5 + alen]
        if pb in (0, 2):
            if len(pl) < 4:
                continue
            l2, cid = st.unpack("<HH", pl[:4])
            body = bytearray(pl[4:])
            if len(body) < l2:
                partial[conn] = (l2, cid, body)
                continue
        else:
            if conn not in partial:
                continue
            l2, cid, body = partial[conn]
            body.extend(pl)
            if len(body) < l2:
                continue
            del partial[conn]
        if cid != 4 or not body:
            continue
        if t0 is None:
            t0 = ts
        op = body[0]
        if op in (0x52, 0x1B):
            h = st.unpack("<H", body[1:3])[0]
            evts.append(((ts - t0) / 1e6, op, h, bytes(body[3:])))
    return evts


def main():
    evts = collect(sys.argv[1])
    i, shown = 0, 0
    while i < len(evts):
        t, op, h, v = evts[i]
        if op == 0x52 and h == FFE1:
            req, buf = v, b""
            i += 1
            while i < len(evts) and evts[i][1] == 0x1B and evts[i][2] == FFE4:
                buf += evts[i][3]
                i += 1
                if frame_ok(buf):
                    break
            if not (frame_ok(req) and frame_ok(buf)):
                print(f"{t:8.2f}s request/reply failed the CRC check: {req.hex(' ')}")
                continue
            if buf[1:3] == b"\xf3\x16" and len(buf) > 8:
                data = buf[5:-2]
                reg = req[3:5].hex()
                if reg == "7654":
                    print(f"{t:8.2f}s SYSTEM  ", decode_system(data))
                    shown += 1
                elif reg == "75f8":
                    print(f"{t:8.2f}s BATTERY{req[5]}", decode_battery(data))
                    shown += 1
                if shown >= 3:
                    break
        else:
            i += 1


if __name__ == "__main__":
    main()
