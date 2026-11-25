#!/usr/bin/env python3
"""Poll the GC2RB module from the Mac the way the official app does, and decode the replies.

    python3 tools/mac_poll.py [seconds]

Needs bleak (see tools/mac_scan.py) and Bluetooth permission for the app that runs it
(run it from Terminal.app). Quit Epoch Pro and anything else connected to the module first;
the module accepts one connection at a time. Sends only the read requests documented in
docs/PROTOCOL.md: a ping, then the system block and both battery blocks.
"""
import asyncio
import sys

from bleak import BleakClient, BleakScanner

import bms_decode as d

SVC = "0000ffe0-0000-1000-8000-00805f9b34fb"
FFE1 = "0000ffe1-0000-1000-8000-00805f9b34fb"
FFE4 = "0000ffe4-0000-1000-8000-00805f9b34fb"


def block_req(reg, idx, n):
    f = bytes([0xFA, 0xF3, 0x16, reg >> 8, reg & 255, idx, 0, n])
    c = d.crc16(f)
    return f + bytes([c & 255, c >> 8])


PING = bytes.fromhex("fa00f100756c")
SYS, B1, B2 = block_req(0x7654, 1, 0x37), block_req(0x75F8, 1, 0x52), block_req(0x75F8, 2, 0x52)


async def main():
    secs = float(sys.argv[1]) if len(sys.argv) > 1 else 25
    print("scanning ...", flush=True)
    found = await BleakScanner.discover(timeout=8, return_adv=True)
    target = None
    for addr, (dev, adv) in found.items():
        if SVC in [u.lower() for u in adv.service_uuids] and 0xFFFF in adv.manufacturer_data:
            target = dev
    if target is None:
        print("module not found (is something else connected to it?)")
        return
    print("module:", target.address, flush=True)
    buf = bytearray()
    got = []

    def on_notify(_, data):
        nonlocal buf
        buf += data
        if d.frame_ok(bytes(buf)):
            got.append(bytes(buf))
            print("reply", len(buf), "bytes:", bytes(buf).hex(" ")[:80], flush=True)
            f = bytes(buf)
            if f[1:3] == b"\xf3\x16" and len(f) > 8:
                body = f[5:-2]
                if len(body) == 110:
                    print("  SYSTEM ", d.decode_system(body), flush=True)
                elif len(body) == 164:
                    print("  BATTERY", f[3], d.decode_battery(body), flush=True)
            buf = bytearray()

    async with BleakClient(target) as cl:
        print("connected, mtu", cl.mtu_size, flush=True)
        await cl.start_notify(FFE4, on_notify)
        await asyncio.sleep(5)  # the app waits about 5 s after subscribing
        end = asyncio.get_event_loop().time() + secs
        first = True
        while asyncio.get_event_loop().time() < end:
            for name, fr in ((["ping", PING],) if first else ()) + (("sys", SYS), ("b1", B1), ("b2", B2)):
                buf = bytearray()
                await cl.write_gatt_char(FFE1, fr, response=False)
                print("sent", name, flush=True)
                await asyncio.sleep(0.4)
            first = False
            await asyncio.sleep(4)
    print("replies received:", len(got))


asyncio.run(main())
