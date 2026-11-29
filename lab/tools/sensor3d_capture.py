#!/usr/bin/env python3
"""Capture-pointer: record everything the Spotlight sends while you use it.

Listens on the receiver's three interfaces at once and decodes HID++ frames
against the live feature table (index -> feature id), separating request
replies from device notifications.

  python3 lab/tools/sensor3d_capture.py [seconds] [--log /tmp/sensor3d.log]
"""

from __future__ import annotations

import os
import select
import sys
import time

NODES = ["/dev/hidraw5", "/dev/hidraw3", "/dev/hidraw4"]
# feature index -> (id, name), from docs/feature-table.json
IDX = {
    0x00: (0x0000, "ROOT"), 0x01: (0x0001, "FEATURE_SET"), 0x02: (0x0003, "FW_VERSION"),
    0x03: (0x0005, "DEVICE_NAME"), 0x04: (0x1D4B, "WIRELESS_STATUS"),
    0x05: (0x0020, "RESET"), 0x06: (0x1000, "BATTERY"), 0x07: (0x1B04, "REPROG_CONTROLS_V4"),
    0x08: (0x2005, "SWAP_BUTTON_CANCEL"), 0x09: (0x1A00, "PRESENTER_CONTROL"),
    0x0A: (0x2205, "POINTER_SPEED"), 0x0B: (0x1870, "hidden1870"),
    0x0C: (0x1A01, "SENSOR_3D"), 0x0D: (0x00C2, "DFUCONTROL_SIGNED"),
    0x0E: (0x1803, "hidden1803"), 0x0F: (0x1805, "OOBSTATE"),
    0x10: (0x1806, "CONFIG_DEVICE_PROPS"), 0x11: (0x1811, "hidden1811"),
    0x12: (0x1830, "hidden1830"), 0x13: (0x1890, "hidden1890"),
    0x14: (0x1891, "hidden1891"), 0x15: (0x18A1, "hidden18a1"),
    0x16: (0x1DF3, "hidden1df3"), 0x17: (0x1E00, "hidden1e00"),
    0x18: (0x1EB0, "hidden1eb0"), 0x19: (0x1861, "hidden1861"),
    0x1A: (0x1850, "hidden1850"),
}
CID = {0xD8: "click/highlight", 0xD9: "?-d9", 0xDA: "next", 0xDB: "?-db",
       0xDC: "back", 0xDF: "double-click"}


def decode(frame: bytes) -> str:
    if len(frame) < 4:
        return "short-frame"
    if frame[0] == 0x11 and len(frame) >= 8 and frame[2] == 0xFF:
        return f"ERROR feat 0x{frame[3]:02X} func 0x{frame[4]:02X} code 0x{frame[5]:02X}"
    if frame[0] == 0x11 and len(frame) >= 8 and frame[2] == 0x8F:
        return f"RECV-ERROR feat 0x{frame[3]:02X} func 0x{frame[4]:02X} code 0x{frame[5]:02X}"
    dev, feat, funcb = frame[1], frame[2], frame[3]
    fid, name = IDX.get(feat, (None, f"idx0x{feat:02X}"))
    fn, swid = funcb >> 4, funcb & 0x0F
    kind = "REPLY" if swid & 0x08 else "NOTIFY"
    params = frame[4:]
    extra = ""
    if fid == 0x1B04 and kind == "NOTIFY":
        # control event: params[0..1] = CID
        cid = params[0] | (params[1] << 8) if len(params) > 1 else None
        if cid is not None:
            extra = f"  cid=0x{cid:04X} ({CID.get(cid & 0xFF, '?')})"
        if len(params) > 2 and params[2]:
            extra += f" event=0x{params[2]:02X}"
    if fid == 0x1A01:
        extra = "  <<< SENSOR_3D"
    label = f"{name} (0x{fid:04X})" if fid is not None else name
    return (f"{kind} dev{dev} {label} fn{fn} swid0x{swid:X} "
            f"[{params.hex(' ')}]{extra}")


def main() -> int:
    seconds = float(sys.argv[1]) if len(sys.argv) > 1 and not sys.argv[1].startswith("-") else 40.0
    logpath = "/tmp/sensor3d.log"
    if "--log" in sys.argv:
        logpath = sys.argv[sys.argv.index("--log") + 1]
    log = open(logpath, "w")

    fds: dict[int, str] = {}
    for path in NODES:
        try:
            fds[os.open(path, os.O_RDONLY | os.O_NONBLOCK)] = path
        except OSError as exc:
            print(f"skip {path}: {exc}")
    counts: dict[str, int] = {}
    deadline = time.monotonic() + seconds
    print(f"capturing {seconds:.0f}s on {', '.join(v.split('/')[-1] for v in fds.values())}"
          f" -> {logpath}", flush=True)
    print(">>> press the big pointer button, wave the remote, then Next / Back", flush=True)
    while time.monotonic() < deadline:
        remain = max(deadline - time.monotonic(), 0)
        r, _, _ = select.select(list(fds), [], [], min(remain, 0.5))
        for f in r:
            try:
                data = os.read(f, 64)
            except BlockingIOError:
                continue
            if not data:
                continue
            node = os.path.basename(fds[f])
            line = f"{time.strftime('%H:%M:%S')}.{int(time.time()*1000)%1000:03d} {node} {data.hex(' ')}"
            desc = decode(data) if node == "hidraw5" else "HID report"
            out = f"{line:<62} | {desc}"
            print(out, flush=True)
            log.write(out + "\n")
            log.flush()
            counts[node] = counts.get(node, 0) + 1
            if node == "hidraw5":
                key = f"dev{data[1]} feat0x{data[2]:02X}" if len(data) > 2 else "?"
                counts[key] = counts.get(key, 0) + 1
    print()
    for k in sorted(counts):
        print(f"  {k}: {counts[k]}")
    log.write("\nSUMMARY\n" + "\n".join(f"{k}: {v}" for k, v in sorted(counts.items())) + "\n")
    log.close()
    for f in fds:
        os.close(f)
    return 0


if __name__ == "__main__":
    sys.exit(main())
