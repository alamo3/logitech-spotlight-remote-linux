#!/usr/bin/env python3
"""Send a curated set of READ-ONLY HID++ frames and dump every reply.

Each candidate is tried in isolation with a short timeout, so the output tells us
exactly which frame dialect this dongle/device speaks:

  * HID++2.0 Root ping            {0x10,dev,0x00,0x1d,...}
  * HID++2.0 Root getFeature(id)  {0x10,dev,0x00,0x0d,lo,hi,0x00}
  * HID++1.0 receiver register reads on 0xFF (0x81/0x02/0xB5)
  * alternative software-id nibbles, and long (0x11) variants

Nothing here writes device state.
"""

from __future__ import annotations

import os
import select
import sys
import time

NODE = os.environ.get("HIDPP_NODE", "/dev/hidraw5")
SWID = 0x0D


def frames_for(dev: int, feat: int, fn: int, params: bytes, swid: int = SWID,
               long_msg: bool = False) -> bytes:
    hdr = bytes([0x11 if long_msg else 0x10, dev, feat, ((fn & 0xF) << 4) | (swid & 0xF)])
    if long_msg:
        return hdr + params.ljust(16, b"\x00")[:16]
    return hdr + params.ljust(3, b"\x00")[:3]


def exchange(fd: int, frame: bytes, wait: float = 0.35) -> list[bytes]:
    os.write(fd, frame)
    out: list[bytes] = []
    deadline = time.monotonic() + wait
    while True:
        remain = deadline - time.monotonic()
        if remain <= 0:
            break
        r, _, _ = select.select([fd], [], [], remain)
        if not r:
            continue
        try:
            data = os.read(fd, 64)
        except BlockingIOError:
            continue
        if not data:
            break
        out.append(data)
        deadline = min(deadline, time.monotonic() + 0.08)
    return out


def main() -> int:
    node = sys.argv[1] if len(sys.argv) > 1 else NODE
    fd = os.open(node, os.O_RDWR | os.O_NONBLOCK)
    print(f"node {node}\n")

    def run(label: str, frame: bytes, wait: float = 0.35) -> None:
        try:
            replies = exchange(fd, frame, wait)
        except OSError as exc:
            print(f"{label:<46} {frame.hex(' ')}\n    write error: {exc}")
            return
        print(f"{label:<46} {frame.hex(' ')}")
        if not replies:
            print("    <no reply>")
        for r in replies:
            print(f"    -> {r.hex(' ')}")
        print()

    # --- HID++2.0 pings (identical frame shape to HID++1.0 register-0x00 read)
    for dev in (0x01, 0x02, 0xFF):
        run(f"ping dev 0x{dev:02X} fn1 swid 0x0d", frames_for(dev, 0x00, 0x01, b"\x00\x00\x5a"))
    run("ping dev 0x01 fn1 swid 0x01", frames_for(0x01, 0x00, 0x01, b"\x00\x00\x5a", swid=0x01))
    run("ping dev 0x01 long msg", frames_for(0x01, 0x00, 0x01, b"\x00\x00\x5a", long_msg=True))

    # --- HID++2.0 getFeature for feature 0x0000 / 0x0001
    run("getFeature(0x0000) dev 0x01", frames_for(0x01, 0x00, 0x00, b"\x00\x00\x00"))
    run("getFeature(0x0001) dev 0x01", frames_for(0x01, 0x00, 0x00, b"\x01\x00\x00"))
    run("getFeature(0x0003) dev 0x01", frames_for(0x01, 0x00, 0x00, b"\x03\x00\x00"))

    # --- HID++1.0 receiver registers on 0xFF
    run("recv reg 0x81 sub 0x00 (wireless notif)", frames_for(0xFF, 0x81, 0x00, b"\x00\x00\x00"))
    run("recv reg 0x81 swid 0x01", frames_for(0xFF, 0x81, 0x00, b"\x00\x00\x00", swid=0x01))
    run("recv reg 0x02 (receiver info) short", frames_for(0xFF, 0x02, 0x00, b"\x00\x00\x00"))
    run("recv reg 0x02 long", frames_for(0xFF, 0x02, 0x10, b"\x00\x00\x00", long_msg=True))
    run("recv reg 0xB5 long (pairing info)", frames_for(0xFF, 0xB5, 0x10, b"\x00\x00\x00", long_msg=True))
    run("recv reg 0x00 fn1 (with 0x5a)", frames_for(0xFF, 0x00, 0x01, b"\x00\x00\x5a"))

    # --- passive listen at the end
    print("listening passively for 4s - press buttons on the presenter now")
    heard: list[bytes] = []
    deadline = time.monotonic() + 4.0
    while time.monotonic() < deadline:
        remain = deadline - time.monotonic()
        r, _, _ = select.select([fd], [], [], max(remain, 0))
        if not r:
            continue
        try:
            data = os.read(fd, 64)
        except BlockingIOError:
            continue
        if data:
            heard.append(data)
            print(f"    heard {data.hex(' ')}")
    if not heard:
        print("    <nothing>")
    os.close(fd)
    return 0


if __name__ == "__main__":
    sys.exit(main())
