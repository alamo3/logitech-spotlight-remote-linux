#!/usr/bin/env python3
"""Spotlight reader demo: decode the remote, optionally map it to functions.

    python3 lab/tools/spotlight_reader.py info
    python3 lab/tools/spotlight_reader.py watch --divert
    python3 lab/tools/spotlight_reader.py watch --divert --inject
    python3 lab/tools/spotlight_reader.py watch --backend evdev --divert
"""

from __future__ import annotations

import argparse
import json
import logging
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

from spotlight import (  # noqa: E402
    CID,
    EventKind,
    Mapper,
    Profile,
    Spotlight,
    UInputInjector,
    find_receivers,
    open_reader,
)


def cmd_info(args: argparse.Namespace) -> int:
    for receiver in find_receivers():
        print(receiver)
    with Spotlight.open(vendor_node=args.node, wait=args.wait) as device:
        protocol = device.protocol
        print(f"\nHID++ bytes {protocol[0]:02X} {protocol[1]:02X}" if protocol else "")
        print(f"name    : {device.read_name()!r}")
        battery = device.read_battery()
        if battery:
            print(f"battery : {battery.percent}% (next report {battery.next_percent}%, "
                  f"{battery.status_name})")
        speed = device.read_pointer_speed()
        if speed is not None:
            print(f"pointer : level 0x{speed:02X} ({speed})")
        for entity in device.read_firmware():
            print(f"fw      : type=0x{entity.kind:02X} name={entity.name!r} "
                  f"{entity.version} build {entity.build}")
        print("\nfeatures:")
        for entry in device.feature_table():
            flags = " hidden" if entry.hidden else ""
            print(f"  {entry.index:>3}  0x{entry.feature:04X}  {entry.name}{flags}")
        print("\ndivert state:")
        for cid in (CID.POINTER, CID.DOUBLE_CLICK, CID.NEXT, CID.BACK):
            flags = device.reporting_flags(cid)
            print(f"  0x{int(cid):04X} {cid.name:<13} flags=0x{flags:02X} "
                  f"diverted={'yes' if flags & 1 else 'no'}")
    return 0


def cmd_watch(args: argparse.Namespace) -> int:
    profile = Profile()
    if args.scroll_divisor:
        profile.scroll_divisor = args.scroll_divisor
    injector = None
    if args.inject:
        try:
            injector = UInputInjector()
        except OSError as exc:
            print(f"cannot open /dev/uinput: {exc}", file=sys.stderr)
            return 4
    mapper = Mapper(profile, injector)

    reader = open_reader(divert=args.divert, backend=args.backend,
                         vendor_node=args.node, wait=args.wait)
    print(f"reading {[type(s).__name__ + ':' + getattr(s, 'role', '') for s in reader.sources]}"
          f"  divert={'on' if reader.diverted else 'off'}"
          f"  inject={'on' if injector else 'off'}")
    print("press Ctrl-C to stop\n")

    start = time.monotonic()

    stats_at = time.monotonic() + 2.0

    def on_event(event) -> None:
        nonlocal stats_at
        if args.json:
            print(json.dumps({"t": round(event.ts - start, 3), "kind": event.kind.value,
                              "dx": event.dx, "dy": event.dy, "cid": event.cid}))
            return
        action = mapper.handle(event)
        stamp = f"{event.ts - start:7.3f}"
        if not args.verbose and (event.kind is EventKind.POINTER_MOVE or
                                 (action or "").startswith("move")):
            return
        line = f"{stamp}  {str(event):<34}"
        if action:
            line += f" -> {action}"
        print(line, flush=True)

    def tick() -> None:
        nonlocal stats_at
        if not args.stats or time.monotonic() < stats_at:
            return
        stats_at = time.monotonic() + 2.0
        print(f"[stats] hid={reader.raw_reports} hidpp={reader.raw_notifications}"
              f" sources={len(reader.sources)}", flush=True)

    try:
        if args.stats:
            deadline = None if not args.duration else time.monotonic() + args.duration
            while deadline is None or time.monotonic() < deadline:
                for ev in reader.poll(0.25):
                    on_event(ev)
                tick()
        else:
            reader.run(on_event, duration=args.duration)
    finally:
        reader.close()
        if injector:
            injector.close()
    return 0


def cmd_vibrate(args: argparse.Namespace) -> int:
    with Spotlight.open(vendor_node=args.node, wait=args.wait) as device:
        ok = device.vibrate(args.length, args.intensity)
        print("acknowledged" if ok else "no reply")
    return 0 if ok else 3


def cmd_divert(args: argparse.Namespace) -> int:
    # no context manager: leaving it would undo the diversion we just set
    device = Spotlight.open(vendor_node=args.node, wait=args.wait)
    try:
        for cid in (CID.POINTER, CID.DOUBLE_CLICK):
            if args.release:
                flags = device.release(cid)
            else:
                flags = device.divert(cid, raw_xy=cid is CID.POINTER)
            print(f"{'released' if args.release else 'diverted'} 0x{int(cid):04X}"
                  f" -> flags=0x{flags:02X}")
    finally:
        device.close()
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--node", help="vendor hidraw node (default: autodetect)")
    ap.add_argument("--wait", type=float, default=15.0, help="seconds to wait for device")
    ap.add_argument("-v", "--verbose", action="store_true")
    sub = ap.add_subparsers(dest="cmd", required=True)

    info = sub.add_parser("info", help="identity, battery, feature table, divert state")
    info.set_defaults(func=cmd_info)

    watch = sub.add_parser("watch", help="stream decoded events")
    watch.add_argument("--divert", action="store_true",
                       help="divert double-click and main-button hold (raw X/Y) to HID++")
    watch.add_argument("--inject", action="store_true", help="emit mapped actions via uinput")
    watch.add_argument("--backend", choices=("hidraw", "evdev"), default="hidraw")
    watch.add_argument("--json", action="store_true")
    watch.add_argument("--duration", type=float, default=None)
    watch.add_argument("--scroll-divisor", type=int, default=0)
    watch.add_argument("--stats", action="store_true",
                       help="print raw HID/HID++ frame counters every 2s")
    watch.set_defaults(func=cmd_watch)

    divert = sub.add_parser("divert", help="divert or release main-button hold / double-click")
    divert.add_argument("--release", action="store_true")
    divert.set_defaults(func=cmd_divert)

    vibrate = sub.add_parser("vibrate", help="buzz the remote")
    vibrate.add_argument("--length", type=int, default=3, help="0..10")
    vibrate.add_argument("--intensity", type=int, default=128, help="25..255")
    vibrate.set_defaults(func=cmd_vibrate)

    args = ap.parse_args()
    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.WARNING,
                        format="%(levelname)s %(name)s: %(message)s")
    try:
        return args.func(args)
    except PermissionError as exc:
        print(f"error: {exc}\ninstall udev/70-spotlight.rules (see the file) and replug "
              "the receiver", file=sys.stderr)
        return 4
    except (TimeoutError, RuntimeError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 3


if __name__ == "__main__":
    sys.exit(main())
