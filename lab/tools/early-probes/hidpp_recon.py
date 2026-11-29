#!/usr/bin/env python3
"""Recon: fingerprint the receiver registers + watch all interfaces with pings."""

from __future__ import annotations

import os
import select
import time

NODE = "/dev/hidraw5"
WATCH = ["/dev/hidraw5", "/dev/hidraw3", "/dev/hidraw4"]
SWID = 0x0A
LISTEN = float(os.environ.get("LISTEN", "15"))


def short(dev: int, sub: int, addr: int, p: bytes = b"", swid: int = SWID) -> bytes:
    return bytes([0x10, dev, sub, addr]) + p.ljust(3, b"\x00")[:3]


def x(fd: int, frame: bytes, wait: float = 0.6) -> list[bytes]:
    try:
        os.write(fd, frame)
    except OSError as exc:
        print(f"    write failed: {exc}")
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


def main() -> int:
    fd = os.open(NODE, os.O_RDWR | os.O_NONBLOCK)
    print(f"== receiver register scan on {NODE} (sub_id 0x81 = read)")
    hits = {}
    for reg in list(range(0x00, 0x10)) + [0xF1, 0xF2, 0xB5]:
        got = x(fd, short(0xFF, 0x81, reg, bytes([0, 0, 0]), swid=0x01), 0.25)
        for g in got:
            if len(g) > 4 and g[2] != 0x8F:
                print(f"   reg 0x{reg:02X} -> {g.hex(' ')}")
                hits[reg] = g.hex()
    if not hits:
        print("   no shallow register answered")

    print("\n== device 1 ping + getFeature(0x0001)")
    for g in x(fd, short(1, 0x00, 0x10 | SWID, b"\x00\x00\x5a")):
        print(f"   ping   -> {g.hex(' ')}")
    for g in x(fd, short(1, 0x00, 0x00 | SWID, b"\x01\x00\x00")):
        print(f"   feat   -> {g.hex(' ')}")

    print(f"\n== watching {', '.join(WATCH)} for {LISTEN:.0f}s with pings")
    print("   >>> PRESS the remote buttons now (next / back / pointer)")
    fds = {}
    for path in WATCH:
        try:
            fds[os.open(path, os.O_RDWR | os.O_NONBLOCK if path == NODE
                        else os.O_RDONLY | os.O_NONBLOCK)] = path
        except OSError as exc:
            print(f"   skip {path}: {exc}")
    counts = {f: 0 for f in fds}
    deadline = time.monotonic() + LISTEN
    next_ping = 0.0
    while time.monotonic() < deadline:
        if time.monotonic() >= next_ping:
            next_ping = time.monotonic() + 2.0
            try:
                os.write(fd, short(1, 0x00, 0x10 | SWID, b"\x00\x00\x5a"))
            except OSError:
                pass
        remain = max(deadline - time.monotonic(), 0)
        r, _, _ = select.select(list(fds), [], [], min(remain, 0.4))
        for f in r:
            try:
                data = os.read(f, 64)
            except BlockingIOError:
                continue
            if data:
                counts[f] += 1
                print(f"   {time.strftime('%H:%M:%S')} {os.path.basename(fds[f])}: "
                      f"{data.hex(' ')}")
    print()
    for f, path in fds.items():
        print(f"   {os.path.basename(path)}: {counts[f]} report(s) - {fds[f]}")
    for f in fds:
        os.close(f)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
