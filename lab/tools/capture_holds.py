#!/usr/bin/env python3
"""Guided capture: what do Next and Back send on a short press and on a hold,
with and without HID++ diversion?

Walks through five timed phases, records every frame from the receiver's three
interfaces and prints a per-phase summary.

    python3 lab/tools/capture_holds.py [--seconds 8] [--log docs/captures/hold-next-back.log]

Stop spotlightd first: it would re-divert controls behind this script's back.
"""

from __future__ import annotations

import argparse
import os
import select
import subprocess
import sys
import time

LAB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
ROOT = os.path.join(LAB, "..")
sys.path.insert(0, LAB)

from spotlight import CID, Spotlight, find_receivers  # noqa: E402

PHASES = [
    # (name, divert, instruction)
    ("native-short", False, "Press NEXT once, then BACK once (short presses)."),
    ("native-hold", False, "HOLD NEXT ~2 s while moving the remote, release. Then the same with BACK."),
    ("divert-short", True, "Press NEXT once, then BACK once (short presses)."),
    ("divert-hold-next", True, "HOLD NEXT ~2 s while moving the remote up and down, release."),
    ("divert-hold-back", True, "HOLD BACK ~2 s while moving the remote up and down, release."),
]
KEYS = {0x4F: "Right", 0x50: "Left", 0x4B: "PageUp", 0x4E: "PageDown", 0x05: "B",
        0x29: "Esc", 0x3E: "F5", 0x37: "."}


def describe(role: str, data: bytes, controls_index: int) -> str:
    if role == "keyboard":
        keys = [KEYS.get(k, f"0x{k:02X}") for k in data[2:8] if k]
        mods = f" mods=0x{data[0]:02X}" if data and data[0] else ""
        return "KEY " + ("+".join(keys) if keys else "release") + mods
    if role == "pointer":
        if len(data) >= 6 and data[0] == 0x02:
            buttons = data[1] | (data[2] << 8)
            return f"POINTER buttons=0x{buttons:04X}" + (" motion" if any(data[3:6]) else "")
        return "POINTER other"
    if len(data) >= 6 and data[2] == controls_index and not data[3] & 0x0F:
        if data[3] >> 4 == 0:
            cids = [int.from_bytes(data[i:i + 2], "big") for i in range(4, 12, 2)]
            held = [f"0x{c:04X}" for c in cids if c]
            return "HIDPP buttons " + (",".join(held) if held else "none")
        if data[3] >> 4 == 1:
            return "HIDPP rawxy"
    if len(data) >= 4 and not data[3] & 0x0F:
        return f"HIDPP notify feat=0x{data[2]:02X} fn={data[3] >> 4}"
    return "HIDPP reply"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--seconds", type=float, default=8.0, help="length of each phase")
    ap.add_argument("--log", default=os.path.join(ROOT, "docs", "captures", "hold-next-back.log"))
    args = ap.parse_args()

    if subprocess.run(["pgrep", "-x", "spotlightd"], capture_output=True).returncode == 0:
        print("spotlightd is running; stop it first (it re-diverts controls).", file=sys.stderr)
        return 2
    receivers = find_receivers()
    if not receivers:
        print("no receiver found", file=sys.stderr)
        return 3
    nodes = receivers[0]

    print("Press any button on the remote to wake it...", flush=True)
    device = Spotlight.open(vendor_node=nodes.vendor, wait=30)
    controls_index = device.controls_index()
    fds = {device.transport.fd: "vendor"}
    for path, role in ((nodes.keyboard, "keyboard"), (nodes.pointer, "pointer")):
        if path:
            fds[os.open(path, os.O_RDONLY | os.O_NONBLOCK)] = role

    summary: dict[str, dict[str, int]] = {}
    log = open(args.log, "w")
    log.write(f"# capture_holds.py {time.strftime('%Y-%m-%d %H:%M:%S')} "
              f"nodes vendor={nodes.vendor} keyboard={nodes.keyboard} pointer={nodes.pointer}\n")
    try:
        for number, (name, divert, instruction) in enumerate(PHASES, 1):
            flags = {}
            for cid in (CID.NEXT, CID.BACK):
                flags[cid.name] = (device.divert(cid, raw_xy=True) if divert
                                   else device.release(cid))
            state = " ".join(f"{k}=0x{v:02X}" for k, v in flags.items())
            log.write(f"# PHASE {name} divert={'on' if divert else 'off'} {state}\n")
            print(f"\n[{number}/{len(PHASES)}] {'DIVERTED' if divert else 'native'}  ({state})")
            print(f"    >>> {instruction}")
            counts = summary.setdefault(name, {})
            deadline = time.monotonic() + args.seconds
            shown = None
            while (remain := deadline - time.monotonic()) > 0:
                if int(remain) != shown:
                    shown = int(remain)
                    print(f"\r    {shown + 1:2d} s left ", end="", flush=True)
                ready, _, _ = select.select(list(fds), [], [], min(remain, 0.2))
                for fd in ready:
                    while True:
                        try:
                            data = os.read(fd, 64)
                        except BlockingIOError:
                            break
                        if not data:
                            break
                        desc = describe(fds[fd], data, controls_index)
                        stamp = f"{time.strftime('%H:%M:%S')}.{int(time.time() * 1000) % 1000:03d}"
                        log.write(f"{stamp} {fds[fd]:<8} {data.hex(' ')} | {desc}\n")
                        counts[desc] = counts.get(desc, 0) + 1
            print("\r    done.       ")
    except KeyboardInterrupt:
        print("\ninterrupted")
    finally:
        for cid in (CID.NEXT, CID.BACK):
            try:
                device.release(cid)
            except Exception:  # best effort on the way out
                pass
        device.close()

    log.write("# SUMMARY\n")
    print("\nsummary")
    for name, counts in summary.items():
        line = ", ".join(f"{k} x{v}" for k, v in sorted(counts.items())) or "nothing"
        print(f"  {name:<17} {line}")
        log.write(f"# {name}: {line}\n")
    log.close()
    print(f"\nlog saved to {os.path.relpath(args.log)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
