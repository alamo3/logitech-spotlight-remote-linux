#!/usr/bin/env python3
"""Read-only receiver-level HID++1.0 probe (Unifying/Lightspeed/Nano style).

Frame dialects (verified against Solaar's base.py/hidpp10.py):
  short register read  0x10 FF 81 <reg>            <3 params>
  long  register read  0x11 FF 83 <reg>            <16 params>
  receiver info reg    0xB5 with sub-register:
      0x02 receiver firmware       0x03 receiver information
      0x20+n-1  pairing info for device n
      0x40+n-1  device codename for device n
  devices activity     0xB3
  notification flags   0x00
  connection state     0x02

Nothing here writes state.
"""

from __future__ import annotations

import os
import select
import struct
import sys
import time

NODE = os.environ.get("HIDPP_NODE", "/dev/hidraw5")
SWID = 0x0D
LISTEN_S = 10.0
DEVICE_KIND = {0x00: "unknown", 0x01: "keyboard", 0x02: "mouse", 0x03: "numpad",
               0x04: "presenter", 0x05: "remote", 0x06: "trackball", 0x07: "touchpad",
               0x08: "tablet", 0x09: "gamepad", 0x0A: "joystick", 0x0B: "headset"}


def exchange(fd: int, frame: bytes, wait: float = 0.4) -> list[bytes]:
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


def is_error(frame: bytes) -> bool:
    return len(frame) > 2 and frame[2] == 0x8F


def show(label: str, frame: bytes) -> None:
    print(f"    req {frame.hex(' ')}")


def main() -> int:
    node = sys.argv[1] if len(sys.argv) > 1 else NODE
    fd = os.open(node, os.O_RDWR | os.O_NONBLOCK)
    print(f"node {node}\n")

    def do(title: str, frame: bytes, wait: float = 0.4) -> list[bytes]:
        try:
            replies = exchange(fd, frame, wait)
        except OSError as exc:
            print(f"[{title}] write error {exc}")
            return []
        print(f"[{title}]  {frame.hex(' ')}")
        for r in replies:
            note = "  <error>" if is_error(r) else ""
            print(f"    -> {r.hex(' ')}{note}")
        if not replies:
            print("    -> <no reply>")
        return replies

    # --- receiver level -------------------------------------------------
    do("recv notification flags (reg 0x00)", bytes([0x10, 0xFF, 0x81, 0x00, 0, 0, 0]))
    do("recv connection state (reg 0x02)", bytes([0x10, 0xFF, 0x81, 0x02, 0, 0, 0]))
    do("recv fw version      (reg B5.02)",
       bytes([0x11, 0xFF, 0x83, 0xB5, 0x02]) + b"\x00" * 15)
    info = do("recv information     (reg B5.03)",
              bytes([0x11, 0xFF, 0x83, 0xB5, 0x03]) + b"\x00" * 15)
    for r in info:
        if not is_error(r) and len(r) >= 8:
            print(f"       max devices = {r[6] if len(r) > 6 else '?'}")

    do("devices activity     (reg B3.00)",
       bytes([0x11, 0xFF, 0x83, 0xB3, 0x00]) + b"\x00" * 15)

    # --- per device slot ------------------------------------------------
    for n in range(1, 7):
        print(f"\n--- device slot {n} ---")
        ping = do(f"ping dev {n}", bytes([0x10, n, 0x00, 0x10 | (SWID & 7),
                                          0x00, 0x00, 0x5A]))
        pair = do(f"pairing info  (B5.{0x20 + n - 1:02X})",
                  bytes([0x11, 0xFF, 0x83, 0xB5, 0x20 + n - 1]) + b"\x00" * 15)
        for r in pair:
            if not is_error(r) and len(r) >= 8:
                wpid = r[4:6].hex().upper()
                kind = DEVICE_KIND.get(r[8] & 0x0F, "?") if len(r) > 8 else "?"
                print(f"       WPID=0x{wpid} kind={kind} polling={r[3]}ms")
        name = do(f"codename      (B5.{0x40 + n - 1:02X})",
                  bytes([0x11, 0xFF, 0x83, 0xB5, 0x40 + n - 1]) + b"\x00" * 15)
        for r in name:
            if not is_error(r) and len(r) > 3:
                length = r[3]
                try:
                    print(f"       name={r[4:4 + min(length, 14)].decode('ascii', 'replace')!r}")
                except Exception:
                    pass

    # --- passive listen on every interface at once ----------------------
    watch = {fd: node}
    for extra in ("/dev/hidraw3", "/dev/hidraw4"):
        if extra == node or not os.path.exists(extra):
            continue
        try:
            watch[os.open(extra, os.O_RDONLY | os.O_NONBLOCK)] = extra
        except OSError as exc:
            print(f"    ({extra}: {exc})")
    print(f"\nlistening {LISTEN_S}s on {', '.join(watch.values())}")
    print("   >>> press Next, Back, then the pointer button, and move the remote")
    counts = {f: 0 for f in watch}
    deadline = time.monotonic() + LISTEN_S
    while time.monotonic() < deadline:
        remain = max(deadline - time.monotonic(), 0)
        r, _, _ = select.select(list(watch), [], [], remain)
        for f in r:
            try:
                data = os.read(f, 64)
            except BlockingIOError:
                continue
            if data:
                counts[f] += 1
                tag = os.path.basename(watch[f])
                print(f"    {tag}: {data.hex(' ')}")
    for f, where in watch.items():
        print(f"    {os.path.basename(where)}: {counts[f]} report(s)")
        if f != fd:
            os.close(f)
    if not sum(counts.values()):
        print("    nothing at all - the remote is not sending anything")

    os.close(fd)
    return 0


if __name__ == "__main__":
    sys.exit(main())
