#!/usr/bin/env python3
"""Read-only HID++ 2.0 probe for Logitech receivers / presenter devices.

Issues only *read* requests:
  Root(0x0000) fn1 ping / fn0 getFeature
  FeatureSet(0x0001) fn0 getCount / fn1 getFeatureID
  DeviceName(0x0005) fn0 getCount / fn1 getDeviceName
  DeviceFwVersion(0x0003) fn0 getEntityCount / fn1 getVersionInfo
  BatteryStatus(0x1000) fn0 getStatus
No state-changing writes (no reset, no remap, no pointer-speed set).

Frame layout (7-byte short message, report ID included):
    [0]=0x10 report id  [1]=device index  [2]=feature index
    [3]=function<<4 | software id  [4..6]=params
  20-byte long message: [0]=0x11, same header, params 4..19.
  Error reply: [2]=0x8F, [3]=original feature index, [4]=original func byte, [5]=error code.

Usage:
    sudo python3 tools/hidpp_probe.py            # human readable
    sudo python3 tools/hidpp_probe.py --json     # machine readable
"""

from __future__ import annotations

import argparse
import glob
import json
import os
import select
import struct
import sys
import time

MAX_DEVICE_INDEX = 6
REPORT_SHORT = 0x10
REPORT_LONG = 0x11
NOTIFY_IDS = (0x20, 0x21, 0x40, 0x41)
SW_ID = 0x0D

FEATURE_NAMES = {
    0x0000: "ROOT", 0x0001: "FEATURE_SET", 0x0002: "FEATURE_INFO",
    0x0003: "DEVICE_FW_VERSION", 0x0004: "DEVICE_UNIT_ID", 0x0005: "DEVICE_NAME",
    0x0006: "DEVICE_GROUPS", 0x0007: "DEVICE_FRIENDLY_NAME", 0x0008: "KEEP_ALIVE",
    0x0020: "RESET", 0x0021: "CRYPTO_ID", 0x0030: "TARGET_SOFTWARE",
    0x0080: "WIRELESS_SIGNAL_STRENGTH", 0x00C0: "DFUCONTROL_LEGACY",
    0x00C1: "DFUCONTROL_UNSIGNED", 0x00C2: "DFUCONTROL_SIGNED", 0x00D0: "DFU",
    0x1000: "BATTERY_STATUS", 0x1001: "BATTERY_VOLTAGE", 0x1004: "UNIFIED_BATTERY",
    0x1010: "CHARGING_CONTROL", 0x1300: "LED_CONTROL", 0x1500: "FORCE_PAIRING",
    0x1800: "GENERIC_TEST", 0x1802: "DEVICE_RESET", 0x1805: "OOBSTATE",
    0x1806: "CONFIG_DEVICE_PROPS", 0x1814: "CHANGE_HOST", 0x1815: "HOSTS_INFO",
    0x1981: "BACKLIGHT", 0x1982: "BACKLIGHT2", 0x1983: "BACKLIGHT3",
    0x1A00: "PRESENTER_CONTROL", 0x1A01: "SENSOR_3D",
    0x1B00: "REPROG_CONTROLS", 0x1B01: "REPROG_CONTROLS_V2",
    0x1B02: "REPROG_CONTROLS_V2_2", 0x1B03: "REPROG_CONTROLS_V3",
    0x1B04: "REPROG_CONTROLS_V4", 0x1B0C: "SUPERSTRIKE_TUNING",
    0x1BC0: "REPORT_HID_USAGE", 0x1C00: "PERSISTENT_REMAPPABLE_ACTION",
    0x1D4B: "WIRELESS_DEVICE_STATUS", 0x1DB4: "WIRELESS_DEVICE_STATUS_ALT",
    0x1DF0: "REMAINING_PAIRING", 0x1F1F: "FIRMWARE_PROPERTIES",
    0x1F20: "ADC_MEASUREMENT", 0x2001: "LEFT_RIGHT_SWAP",
    0x2005: "SWAP_BUTTON_CANCEL", 0x2006: "POINTER_AXIS_ORIENTATION",
    0x2100: "VERTICAL_SCROLLING", 0x2110: "SMART_SHIFT", 0x2111: "SMART_SHIFT_ENHANCED",
    0x2120: "HI_RES_SCROLLING", 0x2121: "HIRES_WHEEL", 0x2130: "LOWRES_WHEEL",
    0x2150: "THUMB_WHEEL", 0x2200: "MOUSE_POINTER", 0x2201: "ADJUSTABLE_DPI",
    0x2202: "EXTENDED_ADJUSTABLE_DPI", 0x2205: "POINTER_SPEED",
    0x2230: "ANGLE_SNAPPING", 0x2240: "SURFACE_TUNING", 0x2250: "XY_STATS",
    0x2251: "WHEEL_STATS", 0x2400: "HYBRID_TRACKING", 0x40A0: "FN_INVERSION",
    0x40A2: "NEW_FN_INVERSION", 0x40A3: "K375S_FN_INVERSION", 0x4100: "ENCRYPTION",
    0x4220: "LOCK_KEY_STATE", 0x4301: "SOLAR_DASHBOARD", 0x4520: "KEYBOARD_LAYOUT",
    0x4521: "KEYBOARD_DISABLE_KEYS", 0x4522: "KEYBOARD_DISABLE_BY_USAGE",
    0x4530: "DUALPLATFORM", 0x4531: "MULTIPLATFORM", 0x4540: "KEYBOARD_LAYOUT_2",
    0x4600: "CROWN", 0x6010: "TOUCHPAD_FW_ITEMS", 0x6011: "TOUCHPAD_SW_ITEMS",
}


def fname(fid: int) -> str:
    return FEATURE_NAMES.get(fid, "UNKNOWN")


# ------------------------------------------------------------------ discovery

def _text(path: str) -> str:
    try:
        with open(path, "r", errors="replace") as fh:
            return fh.read().strip()
    except OSError:
        return ""


def discover() -> list[dict]:
    out = []
    for node in sorted(glob.glob("/sys/class/hidraw/hidraw*")):
        base = os.path.basename(node)
        devpath = f"/dev/{base}"
        uevent = _text(os.path.join(node, "device/uevent"))
        hid_id, name = "", ""
        for line in uevent.splitlines():
            if line.startswith("HID_ID="):
                hid_id = line.split("=", 1)[1]
            elif line.startswith("HID_NAME="):
                name = line.split("=", 1)[1]
        try:
            rdesc = open(os.path.join(node, "device/report_descriptor"), "rb").read()
        except OSError:
            rdesc = b""
        try:
            _bus, vid, pid = (int(x, 16) for x in hid_id.split(":"))
        except ValueError:
            vid = pid = 0
        out.append({
            "node": devpath,
            "name": name,
            "vid": vid,
            "pid": pid,
            "rdesc_len": len(rdesc),
            # vendor usage page 0xFF00 + report ids 0x10/0x11 => HID++ channel
            "hidpp": b"\x06\x00\xff" in rdesc and b"\x85\x10" in rdesc and b"\x85\x11" in rdesc,
            "access": os.access(devpath, os.R_OK | os.W_OK),
        })
    return out


# ------------------------------------------------------------------ transport

class HidppError(Exception):
    pass


class Hidpp:
    def __init__(self, path: str, timeout: float = 0.5):
        self.path = path
        self.timeout = timeout
        self.fd = os.open(path, os.O_RDWR | os.O_NONBLOCK)
        self.trace: list[dict] = []
        self.skipped: list[dict] = []

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        try:
            os.close(self.fd)
        except OSError:
            pass

    def _frames(self, first_wait: float, settle: float = 0.10) -> list[bytes]:
        frames: list[bytes] = []
        deadline = time.monotonic() + first_wait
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
            except OSError as exc:
                raise HidppError(f"read: {exc}") from exc
            if not data:
                break
            frames.append(data)
            self.trace.append({"dir": "in", "hex": data.hex()})
            deadline = min(deadline, time.monotonic() + settle)
        return frames

    def request(self, dev: int, feat: int, func: int, params: bytes = b"",
                long_msg: bool = False) -> bytes:
        """Send one request and return the matching reply frame (report id included)."""
        func_byte = ((func & 0x0F) << 4) | (SW_ID & 0x0F)
        if long_msg:
            frame = bytes([REPORT_LONG, dev, feat, func_byte]) + params.ljust(16, b"\x00")[:16]
        else:
            frame = bytes([REPORT_SHORT, dev, feat, func_byte]) + params.ljust(3, b"\x00")[:3]
        os.write(self.fd, frame)
        self.trace.append({"dir": "out", "hex": frame.hex()})

        for reply in self._frames(self.timeout):
            if len(reply) < 6:
                continue
            if reply[0] in NOTIFY_IDS:
                self.skipped.append({"reason": "notification", "hex": reply.hex()})
                continue
            if reply[1] != dev:
                self.skipped.append({"reason": "other device", "hex": reply.hex()})
                continue
            if reply[2] == 0x8F:
                orig_feat, orig_func, code = reply[3], reply[4], reply[5]
                if orig_feat == feat and (orig_func & 0xF0) == (func_byte & 0xF0):
                    raise HidppError(
                        f"device 0x{dev:02X} feat 0x{feat:02X} fn {func}: "
                        f"HID++ error 0x{code:02X} (frame {reply.hex()})")
                self.skipped.append({"reason": "8F for other request", "hex": reply.hex()})
                continue
            if reply[2] == feat and (reply[3] & 0xF0) == (func_byte & 0xF0):
                return reply
            self.skipped.append({"reason": "unmatched", "hex": reply.hex()})
        raise HidppError(f"no reply: dev 0x{dev:02X} feat 0x{feat:02X} fn {func}")

    # ---- helpers -------------------------------------------------

    def listen(self, seconds: float) -> list[bytes]:
        """Passively collect whatever the receiver/device emits."""
        frames: list[bytes] = []
        deadline = time.monotonic() + seconds
        while True:
            remain = deadline - time.monotonic()
            if remain <= 0:
                break
            r, _, _ = select.select([self.fd], [], [], remain)
            if not r:
                continue
            try:
                data = os.read(self.fd, 64)
            except BlockingIOError:
                continue
            except OSError as exc:
                raise HidppError(f"read: {exc}") from exc
            if data:
                frames.append(data)
                self.trace.append({"dir": "in", "hex": data.hex()})
        return frames

    def send_raw(self, frame: bytes) -> None:
        os.write(self.fd, frame)
        self.trace.append({"dir": "out", "hex": frame.hex()})

    def ping(self, dev: int) -> dict:
        r = self.request(dev, 0x00, 1, b"\x00\x00\x5A")
        return {"major": r[4], "minor": r[5], "echo": r[6], "matches": r[6] == 0x5A}

    def get_feature_index(self, dev: int, fid: int) -> int:
        return self.request(dev, 0x00, 0, struct.pack("<H", fid) + b"\x00")[4]

    def feature_count(self, dev: int, fs: int) -> int:
        return self.request(dev, fs, 0)[4]

    def feature_at(self, dev: int, fs: int, index: int) -> tuple[int, int]:
        r = self.request(dev, fs, 1, bytes([index, 0, 0]))
        return struct.unpack("<H", r[4:6])[0], r[6]


# ------------------------------------------------------------------ probes

def probe_device(h: Hidpp, dev: int) -> dict:
    info: dict = {"device_index": dev, "online": False}
    try:
        info["version"] = h.ping(dev)
    except HidppError as exc:
        info["error"] = str(exc)
        return info
    info["online"] = True

    # 0x0005 DeviceName
    try:
        idx = h.get_feature_index(dev, 0x0005)
        info["name_index"] = idx
        if idx:
            count = h.request(dev, idx, 0)[4]
            length = h.request(dev, idx, 1, bytes([0, 0, 0]))[4]
            name = h.request(dev, idx, 2, bytes([0, 0, 0]))[4:7]
            info["name"] = {"count": count, "length": length,
                            "first_chunk": name.rstrip(b"\x00").decode("latin-1", "replace")}
    except HidppError as exc:
        info["name_error"] = str(exc)

    # 0x0003 DeviceFwVersion (entity 0 usually carries product id)
    try:
        idx = h.get_feature_index(dev, 0x0003)
        info["fw_index"] = idx
        if idx:
            entities = h.request(dev, idx, 0)[4]
            rows = []
            for e in range(min(entities, 6)):
                r = h.request(dev, idx, 1, bytes([e, 0, 0]))
                rows.append({
                    "entity": e, "type": r[4],
                    "name": r[5:9].rstrip(b"\x00").decode("latin-1", "replace"),
                    "version": r[9], "build": r[10], "revision": r[11],
                })
            info["entities"] = rows
    except HidppError as exc:
        info["fw_error"] = str(exc)

    # 0x1000 BatteryStatus
    try:
        idx = h.get_feature_index(dev, 0x1000)
        info["battery_index"] = idx
        if idx:
            r = h.request(dev, idx, 0)
            info["battery"] = {"percent": r[4], "next_percent": r[5], "status": r[6]}
    except HidppError as exc:
        info["battery_error"] = str(exc)

    # 0x0001 FeatureSet -> full feature table
    try:
        fs = h.get_feature_index(dev, 0x0001)
        info["featureset_index"] = fs
        if fs:
            count = h.feature_count(dev, fs)
            info["feature_count"] = count
            rows = []
            for i in range(1, count + 1):
                try:
                    fid, ftype = h.feature_at(dev, fs, i)
                except HidppError as exc:
                    rows.append({"index": i, "error": str(exc)})
                    continue
                flags = []
                if ftype & 0x40:
                    flags.append("hidden")
                if ftype & 0x80:
                    flags.append("obsolete")
                rows.append({"index": i, "id": fid, "id_hex": f"0x{fid:04X}",
                             "name": fname(fid), "type": ftype, "flags": flags})
            info["features"] = rows
    except HidppError as exc:
        info["featureset_error"] = str(exc)
    return info


def main() -> int:
    ap = argparse.ArgumentParser(description="read-only HID++ 2.0 feature-table probe")
    ap.add_argument("--node", help="hidraw node (default: auto-detect)")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--trace", action="store_true", help="include raw frames")
    ap.add_argument("--timeout", type=float, default=0.5)
    ap.add_argument("--verbose", action="store_true")
    ap.add_argument("--scan", action="store_true",
                    help="ping every device index 0x00-0x0F and 0xFF, report who answers")
    ap.add_argument("--listen", type=float, default=0.0,
                    help="passively listen for N seconds and dump all frames")
    ap.add_argument("--dump-unmatched", action="store_true",
                    help="show frames that did not match a request")
    args = ap.parse_args()
    log = (lambda *a: None) if args.json else print

    devices = discover()
    if args.node:
        targets = [d for d in devices if d["node"] == args.node]
    else:
        targets = [d for d in devices if d["hidpp"]]
    if not targets:
        print(json.dumps({"error": "no matching hidraw node", "seen": devices}, indent=2))
        return 2

    out: dict = {"timestamp": time.strftime("%Y-%m-%dT%H:%M:%S"), "receivers": []}
    rc = 0
    for tgt in targets:
        log(f"== {tgt['node']}  {tgt['name']}  "
            f"{tgt['vid']:04X}:{tgt['pid']:04X}  rdesc={tgt['rdesc_len']}B")
        entry: dict = {"device": tgt, "devices": []}
        try:
            with Hidpp(tgt["node"], timeout=args.timeout) as h:
                if args.listen:
                    log(f"   listening passively for {args.listen:.1f}s "
                        f"(press buttons on the presenter now)")
                    heard = h.listen(args.listen)
                    log(f"   {len(heard)} frame(s) heard")
                    for f in heard:
                        log(f"     {f.hex(' ')}")
                    entry["heard"] = [f.hex() for f in heard]
                if args.scan:
                    log("   scanning device indexes")
                    answered = {}
                    for dev in list(range(0x00, 0x10)) + [0xFF]:
                        try:
                            h.send_raw(bytes([REPORT_SHORT, dev, 0x00, SW_ID, 0x00, 0x00, 0x5A]))
                        except OSError as exc:
                            log(f"     write to 0x{dev:02X} failed: {exc}")
                            continue
                        for f in h._frames(min(args.timeout, 0.25)):
                            h.skipped.append({"reason": "scan", "hex": f.hex()})
                            answered.setdefault(dev, []).append(f)
                    log(f"   {len(answered)} index(es) produced frames")
                    for dev, frames in sorted(answered.items()):
                        for f in frames:
                            log(f"     0x{dev:02X} <- {f.hex(' ')}")
                    entry["scan"] = {f"0x{d:02X}": [f.hex() for f in fs]
                                     for d, fs in answered.items()}
                    entry["scan_trace"] = h.trace if args.trace else None
                    if not answered:
                        log("   receiver produced no frames at all: either the presenter "
                            "is asleep/off, or this dongle does not tunnel HID++ messages")
                    if args.scan and not entry["devices"]:
                        out["receivers"].append(entry)
                        continue
                for dev in range(1, MAX_DEVICE_INDEX + 1):
                    if dev == 1 and args.verbose:
                        log("   probing device indexes 1..6")
                    info = probe_device(h, dev)
                    if not info["online"]:
                        if args.verbose:
                            log(f"   dev {dev}: {info.get('error', 'offline')[:90]}")
                        continue
                    v = info["version"]
                    nm = info.get("name", {}).get("first_chunk", "?")
                    log(f"   dev {dev}: ONLINE hid++ {v['major']}.{v['minor']} "
                        f"name={nm!r} features={info.get('feature_count', '?')}")
                    entry["devices"].append(info)
                if args.trace:
                    entry["trace"] = h.trace
                if args.dump_unmatched or args.verbose:
                    entry["skipped"] = h.skipped
                    if h.skipped and not args.json:
                        log(f"   {len(h.skipped)} unclaimed frame(s):")
                        for sk in h.skipped[:40]:
                            log(f"     [{sk['reason']}] {sk['hex']}")
                if not entry["devices"] and not args.json:
                    log("   no device answered a ping on indexes 1-6")
        except PermissionError:
            print(f"permission denied on {tgt['node']} - rerun with sudo", file=sys.stderr)
            entry["error"] = "permission denied"
            rc = 3
        except HidppError as exc:
            entry["error"] = str(exc)
            log(f"   transport error: {exc}")
            rc = 4
        out["receivers"].append(entry)

    if args.json:
        json.dump(out, sys.stdout, indent=2)
        print()
    else:
        for entry in out["receivers"]:
            for info in entry.get("devices", []):
                print(f"\n### device {info['device_index']} - feature table "
                      f"({info.get('name', {}).get('first_chunk', '?')})")
                print(f"{'idx':>3} {'id':>6}  name")
                for row in info.get("features", []):
                    if "error" in row:
                        print(f"{row['index']:>3}      -  <{row['error']}>")
                        continue
                    flag = f"   [{'/'.join(row['flags'])}]" if row["flags"] else ""
                    print(f"{row['index']:>3} {row['id_hex']:>6}  {row['name']}{flag}")
                bat = info.get("battery")
                if bat:
                    print(f"\n  battery: {bat['percent']}% (next {bat['next_percent']}%, "
                          f"status {bat['status']})")
                for e in info.get("entities", []):
                    print(f"  fw entity {e['entity']}: type={e['type']} name={e['name']!r} "
                          f"ver={e['version']}.{e['build']}.{e['revision']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
