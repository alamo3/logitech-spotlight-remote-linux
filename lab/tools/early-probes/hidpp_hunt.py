#!/usr/bin/env python3
"""Hunt for an awake presenter: ping device 1 repeatedly while listening on every
interface, and walk the HID++2.0 feature table as soon as a ping succeeds.

  python3 tools/hidpp_hunt.py [seconds]        # default 60
"""

from __future__ import annotations

import os
import select
import struct
import sys
import time

NODE = "/dev/hidraw5"
WATCH = ["/dev/hidraw5", "/dev/hidraw3", "/dev/hidraw4"]
SWID = 0x0A


def ts() -> str:
    return time.strftime("%H:%M:%S")


FEATURE_NAMES = {
    0x0000: "ROOT", 0x0001: "FEATURE_SET", 0x0002: "FEATURE_INFO",
    0x0003: "DEVICE_FW_VERSION", 0x0004: "DEVICE_UNIT_ID", 0x0005: "DEVICE_NAME",
    0x0007: "DEVICE_FRIENDLY_NAME", 0x1000: "BATTERY_STATUS", 0x1004: "UNIFIED_BATTERY",
    0x1814: "CHANGE_HOST", 0x1A00: "PRESENTER_CONTROL", 0x1A01: "SENSOR_3D",
    0x1B04: "REPROG_CONTROLS_V4", 0x1D4B: "WIRELESS_DEVICE_STATUS",
    0x2200: "MOUSE_POINTER", 0x2205: "POINTER_SPEED", 0x0020: "RESET",
}


def exchange(fds: dict, out: dict, fd: int, frame: bytes, wait: float) -> list[bytes]:
    os.write(fd, frame)
    replies = []
    deadline = time.monotonic() + wait
    while True:
        remain = deadline - time.monotonic()
        if remain <= 0:
            break
        r, _, _ = select.select(list(fds), [], [], remain)
        for f in r:
            try:
                data = os.read(f, 64)
            except BlockingIOError:
                continue
            if not data:
                continue
            name = os.path.basename(fds[f])
            print(f"{ts()} [{name}] {data.hex(' ')}", flush=True)
            out.setdefault(name, 0)
            out[name] += 1
            if f == fd:
                replies.append(data)
                deadline = min(deadline, time.monotonic() + 0.10)
    return replies


def feature_table(fds, out, fd, dev: int) -> None:
    def call(feat: int, fn: int, params: bytes = b"") -> bytes | None:
        func_byte = ((fn & 0xF) << 4) | SWID
        frame = bytes([0x10, dev, feat, func_byte]) + params.ljust(3, b"\x00")[:3]
        for r in exchange(fds, out, fd, frame, 0.5):
            if len(r) > 3 and r[2] == 0x8F:
                print(f"    feat 0x{feat:02X} fn {fn}: error 0x{r[5]:02X}", flush=True)
                return None
            if len(r) > 3 and r[2] == feat:
                return r
        return None

    r = call(0x00, 1, b"\x00\x00\x5a")
    if not r:
        print("    ping failed", flush=True)
        return
    print(f"    HID++ {r[4]}.{r[5]}  (echo 0x{r[6]:02X})", flush=True)

    r = call(0x00, 0, struct.pack("<H", 0x0001) + b"\x00")
    if not r:
        print("    cannot find FeatureSet", flush=True)
        return
    fs = r[4]
    print(f"    FeatureSet index 0x{fs:02X}", flush=True)

    r = call(fs, 0)
    if not r:
        return
    count = r[4]
    print(f"    {count} features\n", flush=True)
    print(f"    {'idx':>3} {'id':>6}  name", flush=True)
    for i in range(1, count + 1):
        r = call(fs, 1, bytes([i, 0, 0]))
        if not r:
            continue
        fid = struct.unpack("<H", r[4:6])[0]
        flags = []
        if r[6] & 0x40:
            flags.append("hidden")
        if r[6] & 0x80:
            flags.append("obsolete")
        note = f"   [{'/'.join(flags)}]" if flags else ""
        print(f"    {i:>3} 0x{fid:04X}  {FEATURE_NAMES.get(fid, 'UNKNOWN')}{note}", flush=True)


def main() -> int:
    seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 60.0
    fds: dict[int, str] = {}
    for path in WATCH:
        try:
            fds[os.open(path, os.O_RDWR | os.O_NONBLOCK) if path == NODE
                else os.open(path, os.O_RDONLY | os.O_NONBLOCK)] = path
        except OSError as exc:
            print(f"skip {path}: {exc}", flush=True)
    fd = next(f for f, p in fds.items() if p == NODE)

    print(f"{ts()} hunting for {seconds:.0f}s - PING + listen on "
          f"{', '.join(os.path.basename(p) for p in fds.values())}", flush=True)
    print(f"{ts()} >>> press Next / Back / pointer now, and move the remote", flush=True)

    out: dict[str, int] = {}
    found = False
    deadline = time.monotonic() + seconds
    next_ping = 0.0
    while time.monotonic() < deadline and not found:
        if time.monotonic() >= next_ping:
            next_ping = time.monotonic() + 1.0
            for dev in (1, 2, 3):
                r = exchange(fds, out, fd, bytes([0x10, dev, 0x00, 0x10 | SWID,
                                                  0x00, 0x00, 0x5A]), 0.20)
                ok = [x for x in r if len(x) > 3 and x[2] != 0x8F]
                if ok:
                    print(f"{ts()} *** device {dev} ANSWERED ***", flush=True)
                    feature_table(fds, out, fd, dev)
                    found = True
                    break
        remain = max(deadline - time.monotonic(), 0)
        if remain:
            select.select([], [], [], min(0.2, remain))

    print(f"{ts()} done. reports per interface: {out or 'none'}", flush=True)
    for f in fds:
        os.close(f)
    return 0


if __name__ == "__main__":
    sys.exit(main())
