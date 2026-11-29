#!/usr/bin/env python3
"""Spotlight / Logitech HID++ feature-table dumper (empirically correct framing).

Findings this encodes (verified against the live device):
  * feature IDs in Root.getFeature(featureId) and FeatureSet.getFeatureID(index)
    are BIG-ENDIAN on this firmware  -> struct.pack(">H", fid)
  * FeatureSet(index 0x01): fn0 = getCount, fn1 = getFeatureID(index)
  * replies arrive as LONG reports (0x11) even for SHORT requests
  * the reply's 4th byte echoes the request's function|software-id byte exactly,
    so match on equality, not on the function nibble (notifications use 0x00)
  * errors use sub-id 0xFF in the *device's* replies but 0x8F from the receiver
"""

from __future__ import annotations

import argparse
import os
import select
import struct
import sys
import time

FEATURE_NAMES = {
    0x0000: "ROOT", 0x0001: "FEATURE_SET", 0x0002: "FEATURE_INFO",
    0x0003: "DEVICE_FW_VERSION", 0x0004: "DEVICE_UNIT_ID", 0x0005: "DEVICE_NAME",
    0x0006: "DEVICE_GROUPS", 0x0007: "DEVICE_FRIENDLY_NAME", 0x0008: "KEEP_ALIVE",
    0x0020: "RESET", 0x0021: "CRYPTO_ID", 0x0030: "TARGET_SOFTWARE",
    0x0080: "WIRELESS_SIGNAL_STRENGTH", 0x00C2: "DFUCONTROL_SIGNED",
    0x1000: "BATTERY_STATUS", 0x1001: "BATTERY_VOLTAGE", 0x1004: "UNIFIED_BATTERY",
    0x1814: "CHANGE_HOST", 0x1840: "??", 0x1850: "??", 0x1860: "??", 0x1861: "??",
    0x1890: "??", 0x1891: "??", 0x1A00: "PRESENTER_CONTROL", 0x1A01: "SENSOR_3D",
    0x1B04: "REPROG_CONTROLS_V4", 0x1B0C: "SUPERSTRIKE_TUNING",
    0x1C00: "PERSISTENT_REMAPPABLE_ACTION", 0x1D4B: "WIRELESS_DEVICE_STATUS",
    0x1DF0: "REMAINING_PAIRING", 0x1F1F: "FIRMWARE_PROPERTIES",
    0x1802: "DEVICE_RESET", 0x1805: "OOBSTATE", 0x1806: "CONFIG_DEVICE_PROPS",
    0x2005: "SWAP_BUTTON_CANCEL", 0x2200: "MOUSE_POINTER", 0x2201: "ADJUSTABLE_DPI",
    0x2205: "POINTER_SPEED", 0x40A0: "FN_INVERSION", 0x1801: "??",
}


def log(msg: str) -> None:
    print(f"{time.strftime('%H:%M:%S')} {msg}", flush=True)


class Device:
    def __init__(self, node: str, dev: int, swid: int = 0x0A):
        self.fd = os.open(node, os.O_RDWR | os.O_NONBLOCK)
        self.dev = dev
        self.swid = swid
        self.notifications: list[tuple[float, bytes]] = []

    def drain(self, wait: float) -> list[bytes]:
        out, deadline = [], time.monotonic() + wait
        while True:
            remain = deadline - time.monotonic()
            if remain <= 0:
                break
            r, _, _ = select.select([self.fd], [], [], remain)
            if not r:
                break
            try:
                data = os.read(self.fd, 64)
            except BlockingIOError:
                continue
            if not data:
                break
            out.append(data)
            deadline = min(deadline, time.monotonic() + 0.05)
        return out

    def call(self, feat: int, fn: int, params: bytes = b"", timeout: float = 0.8,
             attempts: int = 3) -> bytes | None:
        func_byte = ((fn & 7) << 4) | (self.swid & 0x0F)
        frame = bytes([0x10, self.dev, feat, func_byte]) + params.ljust(3, b"\x00")[:3]
        for _ in range(attempts):
            os.write(self.fd, frame)
            for r in self.drain(timeout):
                if len(r) < 4:
                    continue
                if r[2] in (0x8F, 0xFF):          # error form A / form B
                    if r[3] == feat and (r[4] if len(r) > 4 else 0) == func_byte:
                        code = r[5] if len(r) > 5 else 0
                        raise HidppError(f"feat 0x{feat:02X} fn {fn}: error 0x{code:02X}")
                    continue
                if r[2] == feat and r[3] == func_byte:
                    return r
                if r[3] == 0x00:
                    self.notifications.append((time.monotonic(), r))
            time.sleep(0.05)
        return None


class HidppError(Exception):
    pass


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--node", default="/dev/hidraw5")
    ap.add_argument("--dev", type=int, default=1)
    ap.add_argument("--wait", type=float, default=60.0)
    args = ap.parse_args()

    d = Device(args.node, args.dev)

    log(f"waiting for device {args.dev}")
    deadline = time.monotonic() + args.wait
    online = False
    while time.monotonic() < deadline and not online:
        try:
            r = d.call(0x00, 1, b"\x00\x00\x5A", timeout=0.4, attempts=1)
        except HidppError:
            r = None
        if r:
            online = True
            log(f"HID++ version bytes {r[4]:02X} {r[5]:02X}  echo 0x{r[6]:02X}")
        else:
            time.sleep(0.5)
    if not online:
        log("device offline")
        return 3

    def get_feature(fid: int) -> tuple[int, int]:
        r = d.call(0x00, 0, struct.pack(">H", fid) + b"\x00")
        return (r[4], r[5]) if r else (0, 0)

    fs, _ = get_feature(0x0001)
    log(f"FeatureSet at index 0x{fs:02X}")
    count_r = d.call(fs, 0, b"")
    count = count_r[4] if count_r else 0
    log(f"feature count = {count}")

    table = []
    print(f"\n{'idx':>3}  {'feature':>7}  {'type':>4}  name")
    print("-" * 62)
    for i in range(0, count + 1):
        try:
            r = d.call(fs, 1, bytes([i, 0, 0]))
        except HidppError as exc:
            print(f"{i:>3}  <{exc}>")
            continue
        if not r:
            print(f"{i:>3}  <no reply>")
            continue
        fid = struct.unpack(">H", r[4:6])[0]      # big-endian on this firmware
        ftype = r[6]
        flags = [n for bit, n in ((0x40, "hidden"), (0x80, "obsolete")) if ftype & bit]
        note = f"   [{'/'.join(flags)}]" if flags else ""
        print(f"{i:>3}   0x{fid:04X}   0x{ftype:02X}  {FEATURE_NAMES.get(fid, 'UNKNOWN')}{note}")
        table.append((i, fid, ftype))

    present = {fid for _i, fid, _t in table}

    # ---- identity ----
    print()
    try:
        idx, _ = get_feature(0x0005)
        name = b""
        for off in range(0, 20):
            r = d.call(idx, 1, bytes([off, 0, 0]))
            if not r:
                break
            chunk = r[4:].rstrip(b"\x00")
            if not chunk:
                break
            name += chunk
            if len(chunk) < 16:
                break
        log(f"DeviceName = {name.decode('ascii', 'replace')!r}")
    except HidppError as exc:
        log(f"name: {exc}")

    try:
        idx, _ = get_feature(0x0003)
        ents = d.call(idx, 0, b"")
        n = ents[4] if ents else 0
        for e in range(min(n, 6)):
            r = d.call(idx, 1, bytes([e, 0, 0]))
            if r:
                log(f"fw entity {e}: type=0x{r[4]:02X} name={r[5:9]!r} "
                    f"ver={r[9]}.{r[10]}.{r[11]} pid={'%02X%02X' % (r[12], r[13])}")
    except HidppError as exc:
        log(f"firmware: {exc}")

    for fid, label in ((0x1000, "battery"), (0x1004, "unified battery")):
        if fid not in present:
            continue
        idx, _ = get_feature(fid)
        try:
            r = d.call(idx, 0, b"")
            if r:
                log(f"{label}: bytes {r[4:12].hex(' ')}")
        except HidppError as exc:
            log(f"{label}: {exc}")

    if 0x1A01 in present:
        idx, _ = get_feature(0x1A01)
        log(f"SENSOR_3D present at index 0x{idx:02X}")
    print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
