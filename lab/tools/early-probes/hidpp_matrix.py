#!/usr/bin/env python3
"""Probe matrix: which HID++ dialect does the paired device really speak?

Correct frame lengths are critical (hidraw rejects wrong-length reports with EPIPE):
  short report 0x10 : 7 bytes total  (report id + 6)
  long  report 0x11 : 20 bytes total (report id + 19)
"""

from __future__ import annotations

import os
import select
import struct
import sys
import time

NODE = sys.argv[1] if len(sys.argv) > 1 else "/dev/hidraw5"
DEV = 1
SWID = 0x0A


def open_dev() -> int:
    return os.open(NODE, os.O_RDWR | os.O_NONBLOCK)


def x(fd: int, frame: bytes, wait: float = 0.8) -> list[bytes]:
    assert len(frame) in (7, 20), f"bad frame length {len(frame)}"
    try:
        os.write(fd, frame)
    except OSError as exc:
        print(f"     write failed: {exc}")
        return []
    got, deadline = [], time.monotonic() + wait
    while True:
        remain = deadline - time.monotonic()
        if remain <= 0:
            break
        r, _, _ = select.select([fd], [], [], remain)
        if not r:
            break
        try:
            data = os.read(fd, 64)
        except BlockingIOError:
            continue
        if not data:
            break
        got.append(data)
        deadline = min(deadline, time.monotonic() + 0.06)
    return got


def short(dev: int, feat: int, fn: int, params: bytes = b"", swid: int = SWID) -> bytes:
    return bytes([0x10, dev, feat, ((fn & 7) << 4) | (swid & 0xF)]) + params.ljust(3, b"\x00")[:3]


def long_(dev: int, feat: int, fn: int, params: bytes = b"", swid: int = SWID) -> bytes:
    return bytes([0x11, dev, feat, ((fn & 7) << 4) | (swid & 0xF)]) + params.ljust(16, b"\x00")[:16]


def run(fd: int, label: str, frame: bytes, wait: float = 0.8) -> list[bytes]:
    got = x(fd, frame, wait)
    print(f"{label:<44} {frame.hex(' ')}")
    for g in got:
        tag = ""
        if len(g) > 2 and g[2] == 0x8F:
            tag = f"   ERROR 0x{g[5]:02X}" if len(g) > 5 else "   ERROR"
        print(f"     -> {g.hex(' ')}{tag}")
    if not got:
        print("     -> <none>")
    return got


def main() -> int:
    fd = open_dev()
    print(f"node {NODE}  device {DEV}\n")

    print("=== HID++2.0 Root.getFeature(featureId) ===")
    for fid in (0x0000, 0x0001, 0x0002, 0x0003, 0x0005, 0x0020, 0x1000,
                0x1814, 0x1A00, 0x1A01, 0x1B04, 0x1D4B, 0x2205):
        got = run(fd, f"getFeature(0x{fid:04X})",
                  short(DEV, 0x00, 0x00, struct.pack("<H", fid) + b"\x00"))
        for g in got:
            if len(g) > 6 and g[2] == 0x00 and g[3] == 0x0A:
                print(f"        index=0x{g[4]:02X} type=0x{g[5]:02X}")
        time.sleep(0.03)

    print("\n=== long-message variants ===")
    run(fd, "getFeature(0x0001) long", long_(DEV, 0x00, 0x00, b"\x01\x00\x00"))
    run(fd, "getFeature(0x0001) short sw=0x02", short(DEV, 0x00, 0x00, b"\x01\x00\x00", swid=0x02))
    run(fd, "getFeature(0x0001) short sw=0x03", short(DEV, 0x00, 0x00, b"\x01\x00\x00", swid=0x03))

    print("\n=== HID++1.0 device registers (sub_id 0x81) ===")
    for reg, label in ((0x00, "notification flags"), (0x07, "battery status"),
                       (0xF1, "firmware"), (0x01, "button flags"), (0x03, "config pending")):
        run(fd, f"reg 0x{reg:02X} ({label})", short(DEV, 0x81, 0x00, bytes([reg, 0, 0]), swid=0x01))

    print("\n=== ping after the storm (is it still awake?) ===")
    run(fd, "ping", short(DEV, 0x00, 0x01, b"\x00\x00\x5a"))

    print("\n=== spontaneous traffic for 3s ===")
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        r, _, _ = select.select([fd], [], [], 0.5)
        if not r:
            continue
        try:
            data = os.read(fd, 64)
        except BlockingIOError:
            continue
        if data:
            print(f"     heard {data.hex(' ')}")
    os.close(fd)
    return 0


if __name__ == "__main__":
    sys.exit(main())
