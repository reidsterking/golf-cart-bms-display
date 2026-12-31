#!/usr/bin/env python3
"""Reads the driving history files from the display's SD card.

Usage:
  python3 tools/bms_log.py /Volumes/SDCARD/bms            summary of every session
  python3 tools/bms_log.py /Volumes/SDCARD/bms --csv out.csv   also write every record to a CSV

Each file is one power-up of the display: a 16 byte header, then 40 byte records
(see src/history_core.h). Records with a bad CRC (a write cut off by a power loss) are skipped.
Time is seconds since the display booted, plus the real UTC time once GPS provides it.
"""
import argparse
import csv
import glob
import os
import struct
import sys
from datetime import datetime, timezone

HDR = 16
REC = 40


def crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def read_session(path):
    raw = open(path, "rb").read()
    if len(raw) < HDR or raw[:4] != b"GCB1":
        return None, []
    session = struct.unpack_from("<I", raw, 8)[0]
    recs, bad = [], 0
    for off in range(HDR, len(raw) - REC + 1, REC):
        r = raw[off:off + REC]
        if crc16(r[:38]) != struct.unpack_from("<H", r, 38)[0]:
            bad += 1
            continue
        t, epoch = struct.unpack_from("<II", r, 0)
        volts = struct.unpack_from("<HH", r, 8)
        amps = struct.unpack_from("<hh", r, 12)
        soc = struct.unpack_from("<HH", r, 16)
        temp = [None if t == -128 else t for t in struct.unpack_from("<bb", r, 20)]  # -128 = no reading
        flags, sats = r[22], r[23]
        lat, lon = struct.unpack_from("<ii", r, 24)
        speed, heading = struct.unpack_from("<HH", r, 32)
        recs.append(dict(
            session=session, t=t / 1000.0, epoch=epoch, flags=flags, sats=sats,
            v=[volts[i] / 100.0 for i in range(2)], a=[amps[i] / 10.0 for i in range(2)],
            soc=[soc[i] / 10.0 for i in range(2)], temp=temp,
            valid=[bool(flags & 1), bool(flags & 2)], charging=bool(flags & 8),
            lat=lat / 1e6 if flags & 16 else None, lon=lon / 1e6 if flags & 16 else None,
            speed_kmh=speed / 10.0 if flags & 16 else None, heading=heading / 10.0 if flags & 16 else None))
    return session, recs, bad


def watts(r):
    return sum(r["v"][i] * r["a"][i] for i in range(2) if r["valid"][i])


DRIVE_ACTIVE_A = 1.0
DRIVE_END_IDLE_S = 600
DRIVE_MIN_ACTIVE_S = 60.0
DRIVE_HARD_W = 3000.0


def drives(recs):
    """Splits a session into drives with the same rules as src/history_core.cpp, so this table
    matches the Drive page on the display. A drive starts at 1 A or more of total discharge and
    ends after 10 minutes without that, or when charging starts. Each reading is held until the
    next one (the module only updates every 5 s)."""
    out, cur, prev, rest_v = [], None, None, None

    def close():
        nonlocal cur
        if cur and cur["active_s"] >= DRIVE_MIN_ACTIVE_S and cur["wh"] >= 5.0:
            out.append(cur)
        cur = None

    for r in recs:
        if not any(r["valid"]):
            continue
        amps = sum(r["a"][i] for i in range(2) if r["valid"][i])
        volts = sum(r["v"][i] for i in range(2) if r["valid"][i]) / sum(r["valid"])
        soc = sum(r["soc"][i] for i in range(2) if r["valid"][i]) / sum(r["valid"])
        temp = max((r["temp"][i] for i in range(2) if r["valid"][i] and r["temp"][i] is not None), default=-100)
        w = watts(r)
        active = amps >= DRIVE_ACTIVE_A and not r["charging"]
        dt = (r["t"] - prev["t"]) if prev and r["t"] > prev["t"] else 0
        if r["charging"]:
            close()
        else:
            if cur and not active and r["t"] - cur["last_active"] > DRIVE_END_IDLE_S:
                close()
            if cur is None and active:
                cur = dict(start=r["t"], last_active=r["t"], wh=0.0, hard_wh=0.0, peak_w=0.0, active_s=0.0,
                           soc_start=soc, soc_end=soc, max_temp=-100, sag_v=0.0, sag_a=0.0)
        if cur:
            if 0 < dt <= 120:
                held = watts(prev)
                if held > 0:
                    cur["wh"] += held * dt / 3600
                    if held >= DRIVE_HARD_W:
                        cur["hard_wh"] += held * dt / 3600
                if active:
                    cur["active_s"] += dt
            cur["peak_w"] = max(cur["peak_w"], w)
            cur["soc_end"] = soc
            cur["max_temp"] = max(cur["max_temp"], temp)
            if active:
                cur["last_active"] = r["t"]
            if rest_v is not None and amps > cur["sag_a"]:
                cur["sag_a"] = amps
                cur["sag_v"] = max(0.0, rest_v - volts)
        if not active and not r["charging"] and -DRIVE_ACTIVE_A < amps < DRIVE_ACTIVE_A:
            rest_v = volts
        prev = r
    close()
    return out


def summarize(session, recs, bad):
    if not recs:
        return None
    wh_out = wh_in = 0.0
    peak = 0.0
    for a, b in zip(recs, recs[1:]):
        dt = b["t"] - a["t"]
        if dt <= 0 or dt > 120:  # a gap, do not integrate across it
            continue
        p = watts(a)
        if p > 0:
            wh_out += p * dt / 3600
        else:
            wh_in += -p * dt / 3600
    for r in recs:
        peak = max(peak, watts(r))
    socs = [sum(r["soc"][i] for i in range(2) if r["valid"][i]) / max(1, sum(r["valid"])) for r in recs]
    temps = [r["temp"][i] for r in recs for i in range(2) if r["valid"][i] and r["temp"][i] is not None]
    first_epoch = next((r["epoch"] for r in recs if r["epoch"]), 0)
    when = datetime.fromtimestamp(first_epoch, timezone.utc).strftime("%Y-%m-%d %H:%M UTC") if first_epoch else "time unknown"
    return dict(session=session, when=when, minutes=(recs[-1]["t"] - recs[0]["t"]) / 60.0, records=len(recs), bad=bad,
                soc_start=socs[0], soc_end=socs[-1], wh_out=wh_out, wh_in=wh_in, peak_kw=peak / 1000.0,
                max_temp_c=max(temps) if temps else None)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folder", help="the bms folder copied from (or mounted from) the SD card")
    ap.add_argument("--csv", help="write every record of every session to this CSV file")
    args = ap.parse_args()

    files = sorted(glob.glob(os.path.join(args.folder, "[Ss]*.[Bb][Ii][Nn]")))
    if not files:
        sys.exit("no session files found in " + args.folder)

    writer = None
    out = open(args.csv, "w", newline="") if args.csv else None
    if out:
        writer = csv.writer(out)
        writer.writerow(["session", "seconds_since_boot", "utc_epoch", "charging",
                         "b1_valid", "b1_volts", "b1_amps", "b1_soc", "b1_temp_c",
                         "b2_valid", "b2_volts", "b2_amps", "b2_soc", "b2_temp_c",
                         "total_watts", "lat", "lon", "speed_kmh", "heading"])

    print(f"{'session':>7}  {'when':<20} {'min':>6} {'recs':>6} {'SOC start>end':>14} {'out Wh':>8} {'in Wh':>8} {'peak kW':>8} {'max C':>6}")
    for f in files:
        res = read_session(f)
        if res[0] is None:
            continue
        session, recs, bad = res
        s = summarize(session, recs, bad)
        if s is None:
            continue  # an empty session, for example the display was powered with no battery link
        print(f"{s['session']:>7}  {s['when']:<20} {s['minutes']:>6.1f} {s['records']:>6} "
              f"{s['soc_start']:>6.1f}>{s['soc_end']:<6.1f} {s['wh_out']:>8.0f} {s['wh_in']:>8.0f} {s['peak_kw']:>8.2f} "
              f"{s['max_temp_c'] if s['max_temp_c'] is not None else '':>6}" + (f"  ({bad} damaged records skipped)" if bad else ""))
        for k, d in enumerate(drives(recs), 1):
            share = 100 * d["hard_wh"] / d["wh"] if d["wh"] else 0
            print(f"           drive {k}: {(d['last_active'] - d['start']) / 60:.1f} min, {d['wh']:.0f} Wh, "
                  f"SOC {d['soc_start']:.1f}>{d['soc_end']:.1f}, peak {d['peak_w'] / 1000:.2f} kW, "
                  f"{share:.0f}% of energy above 3 kW, sag {d['sag_v']:.2f} V at {d['sag_a']:.0f} A, "
                  + (f"hottest {d['max_temp']} C" if d['max_temp'] > -100 else "no temperature"))
        if writer:
            for r in recs:
                writer.writerow([r["session"], r["t"], r["epoch"] or "", int(r["charging"]),
                                 int(r["valid"][0]), r["v"][0], r["a"][0], r["soc"][0], r["temp"][0],
                                 int(r["valid"][1]), r["v"][1], r["a"][1], r["soc"][1], r["temp"][1],
                                 round(watts(r), 1), r["lat"] or "", r["lon"] or "",
                                 r["speed_kmh"] if r["speed_kmh"] is not None else "", r["heading"] if r["heading"] is not None else ""])
    if out:
        out.close()
        print("wrote", args.csv)


if __name__ == "__main__":
    main()
