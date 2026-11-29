"""High-level Spotlight device: discovery, identity, controls, notification decoding."""

from __future__ import annotations

import glob
import logging
import os
import struct
import time
from dataclasses import dataclass, field

from .constants import CID, DivertFlag, Feature, RECEIVER_PIDS, VENDOR_ID
from .hidpp import HidppError, Notification, Transport

log = logging.getLogger(__name__)


@dataclass
class ReceiverNodes:
    """hidraw nodes of one Logitech receiver, classified by role."""

    vendor: str
    pointer: str | None = None
    keyboard: str | None = None
    vid: int = 0
    pid: int = 0

    def __str__(self) -> str:
        return (f"receiver {self.vid:04X}:{self.pid:04X} "
                f"vendor={self.vendor} pointer={self.pointer} keyboard={self.keyboard}")


def _uevent(node: str) -> dict[str, str]:
    out: dict[str, str] = {}
    try:
        with open(os.path.join(node, "device", "uevent"), "r", errors="replace") as fh:
            for line in fh:
                if "=" in line:
                    k, v = line.strip().split("=", 1)
                    out[k] = v
    except OSError:
        pass
    return out


def _descriptor(node: str) -> bytes:
    try:
        with open(os.path.join(node, "device", "report_descriptor"), "rb") as fh:
            return fh.read()
    except OSError:
        return b""


def _classify(desc: bytes) -> str | None:
    if b"\x06\x00\xff" in desc and b"\x85\x10" in desc and b"\x85\x11" in desc:
        return "vendor"
    if b"\x85\x02" in desc and b"\x05\x01" in desc and b"\x09\x02" in desc:
        return "pointer"
    if b"\x05\x07" in desc and b"\x19\xe0" in desc:
        return "keyboard"
    return None


def find_receivers() -> list[ReceiverNodes]:
    """Locate every Logitech receiver exposing a HID++ vendor interface."""
    found: dict[tuple[int, int], ReceiverNodes] = {}
    for node in sorted(glob.glob("/sys/class/hidraw/hidraw*")):
        uevent = _uevent(node)
        hid_id = uevent.get("HID_ID", "")
        try:
            _bus, vid, pid = (int(x, 16) for x in hid_id.split(":"))
        except ValueError:
            continue
        if vid != VENDOR_ID:
            continue
        role = _classify(_descriptor(node))
        if role is None:
            continue
        key = (vid, pid)
        entry = found.get(key)
        if entry is None:
            entry = found[key] = ReceiverNodes(vendor="", vid=vid, pid=pid)
        devpath = "/dev/" + os.path.basename(node)
        if role == "vendor":
            entry.vendor = devpath
        elif role == "pointer":
            entry.pointer = devpath
        elif role == "keyboard":
            entry.keyboard = devpath
    return [r for r in found.values() if r.vendor]


@dataclass
class FeatureEntry:
    index: int
    feature: int
    type: int

    @property
    def name(self) -> str:
        try:
            return Feature(self.feature).name
        except ValueError:
            return "UNKNOWN"

    @property
    def hidden(self) -> bool:
        return bool(self.type & 0x40)

    @property
    def obsolete(self) -> bool:
        return bool(self.type & 0x80)


@dataclass
class Battery:
    percent: int
    next_percent: int
    status: int

    STATUS = {0: "discharging", 1: "charging", 2: "almost-full", 3: "full",
              4: "slow-charging", 5: "invalid", 6: "thermal-error", 7: "charge-error"}

    @property
    def status_name(self) -> str:
        return self.STATUS.get(self.status, f"0x{self.status:02X}")


@dataclass
class FirmwareEntity:
    kind: int
    name: str          # 3-character prefix
    version: str       # BCD major.minor
    build: str         # BCD build number


class Spotlight:
    """A paired Spotlight, addressed through a receiver HID++ transport."""

    def __init__(self, transport: Transport, device_index: int = 1):
        self.transport = transport
        self.device_index = device_index
        self._features: dict[int, int] = {}
        self._order: list[FeatureEntry] | None = None
        self.protocol: tuple[int, int] | None = None
        self.name: str | None = None
        self._wanted: dict[int, int] = {}     # cid -> setting bits we applied
        self._held: set[int] = set()          # diverted controls currently down
        self._controls_index: int | None = None
        self._wireless_index: int | None = None
        self._battery_index: int | None = None

    # -- construction -------------------------------------------------

    @classmethod
    def open(cls, vendor_node: str | None = None, timeout: float = 0.6,
             wait: float = 15.0, device_index: int = 1) -> "Spotlight":
        """Open the first receiver found (or ``vendor_node``) and wait for the device."""
        if vendor_node is None:
            receivers = find_receivers()
            if not receivers:
                raise RuntimeError("no Logitech receiver with a HID++ interface found")
            vendor_node = receivers[0].vendor
        device = cls(Transport(vendor_node, timeout=timeout), device_index)
        device.wait_online(wait)
        return device

    def close(self) -> None:
        self.transport.close()

    def __enter__(self) -> "Spotlight":
        return self

    def __exit__(self, *exc) -> None:
        self.release_diverts()
        self.close()

    # -- transport helpers -------------------------------------------

    def call(self, feature_index: int, function: int, params: bytes = b"",
             **kwargs) -> bytes | None:
        return self.transport.call(self.device_index, feature_index, function,
                                   params, **kwargs)

    def long_call(self, feature_index: int, function: int, params: bytes) -> bytes | None:
        return self.transport.write_long(self.device_index, feature_index, function, params)

    # -- identity -----------------------------------------------------

    def ping(self, attempts: int = 1, timeout: float = 0.4) -> tuple[int, int] | None:
        reply = self.transport.call(self.device_index, 0x00, 0x01, b"\x00\x00\x5a",
                                    attempts=attempts, timeout=timeout)
        if reply:
            self.protocol = (reply[4], reply[5])
            return self.protocol
        return None

    def wait_online(self, timeout: float = 15.0) -> None:
        """Block until the device answers a ping (it sleeps aggressively)."""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                if self.ping(timeout=0.4):
                    return
            except HidppError:
                pass
            time.sleep(0.25)
        raise TimeoutError(
            "Spotlight did not answer; press a button on the remote and retry "
            "(it sleeps when idle)")

    def feature_index(self, feature: int, refresh: bool = False) -> int:
        """Index of a feature inside this device, 0 when unsupported.

        Successful lookups are cached. Call :meth:`prime` before entering a
        notification loop so no lookup happens while events are flowing.
        """
        feature = int(feature)
        if not refresh and feature in self._features:
            return self._features[feature]
        reply = self.call(0x00, 0x00, struct.pack(">H", feature))
        index = reply[4] if reply else 0
        if index:
            self._features[feature] = index
        return index

    def prime(self) -> None:
        """Resolve the feature indexes used on the notification path."""
        self._controls_index = self.feature_index(Feature.REPROG_CONTROLS_V4)
        self._wireless_index = self.feature_index(Feature.WIRELESS_STATUS)
        self._battery_index = self.feature_index(Feature.BATTERY_STATUS)

    def feature_table(self) -> list[FeatureEntry]:
        if self._order is None:
            order: list[FeatureEntry] = []
            fs = self.feature_index(Feature.FEATURE_SET)
            if fs:
                count_reply = self.call(fs, 0x00)
                count = count_reply[4] if count_reply else 0
                for index in range(count + 1):
                    reply = self.call(fs, 0x01, bytes([index, 0, 0]))
                    if not reply:
                        continue
                    feature = struct.unpack(">H", reply[4:6])[0]
                    if index:
                        self._features[feature] = index
                    order.append(FeatureEntry(index, feature, reply[6]))
            self._order = order
        return self._order

    def supports(self, feature: int) -> bool:
        return self.feature_index(feature) > 0

    def read_name(self) -> str:
        index = self.feature_index(Feature.DEVICE_NAME)
        if not index:
            return ""
        chunks, offset = b"", 0
        while offset < 64:
            reply = self.call(index, 0x01, bytes([offset, 0, 0]))
            if not reply:
                break
            chunk = reply[4:].rstrip(b"\x00")
            if not chunk:
                break
            chunks += chunk
            if len(chunk) < 16:
                break
            offset += len(chunk)
        self.name = chunks.decode("ascii", "replace")
        return self.name

    def read_firmware(self) -> list[FirmwareEntity]:
        index = self.feature_index(Feature.FW_VERSION)
        if not index:
            return []
        count_reply = self.call(index, 0x00)
        count = count_reply[4] if count_reply else 0
        out = []
        for entity in range(min(count, 8)):
            reply = self.call(index, 0x01, bytes([entity, 0, 0]))
            if not reply:
                continue
            out.append(FirmwareEntity(
                kind=reply[4],
                name=reply[5:8].decode("ascii", "replace").rstrip("\x00"),
                version=f"{reply[8]:02X}.{reply[9]:02X}",
                build=f"{reply[10]:02X}{reply[11]:02X}",
            ))
        return out

    def read_battery(self) -> Battery | None:
        index = self.feature_index(Feature.BATTERY_STATUS)
        if not index:
            return None
        reply = self.call(index, 0x00)
        if not reply:
            return None
        return Battery(percent=reply[4], next_percent=reply[5], status=reply[6])

    def read_pointer_speed(self) -> int | None:
        index = self.feature_index(Feature.POINTER_SPEED)
        if not index:
            return None
        reply = self.call(index, 0x00)
        return reply[4] if reply else None

    # -- presenter control (0x1A00) -----------------------------------

    def vibrate(self, length: int = 3, intensity: int = 0x80) -> bool:
        """Buzz the remote: fn1 ``[length, 0xE8, intensity]``.

        Byte layout taken from Projecteur (length 0..10, intensity 25..255);
        the device ACKs it, the physical effect is still to be confirmed.
        """
        index = self.feature_index(Feature.PRESENTER_CONTROL)
        if not index:
            return False
        params = bytes([max(0, min(length, 10)), 0xE8, max(0, min(intensity, 255))])
        return self.call(index, 0x01, params) is not None

    # -- control diversion (REPROG_CONTROLS_V4) -----------------------

    def reporting_flags(self, cid: int) -> int:
        index = self.feature_index(Feature.REPROG_CONTROLS_V4)
        if not index:
            return 0
        reply = self.call(index, 0x02, bytes([cid >> 8, cid & 0xFF, 0]))
        return reply[6] if reply else 0

    def set_reporting(self, cid: int, flags: DivertFlag | int) -> int:
        """Set the divert and raw-X/Y state of one control; returns the read-back.

        ``flags`` holds the wanted *settings* (``DIVERTED`` and/or ``RAW_XY``).
        Both valid bits are always sent, so a setting that is absent is
        switched off rather than left as it was.
        """
        index = self.feature_index(Feature.REPROG_CONTROLS_V4)
        if not index:
            raise HidppError(Feature.REPROG_CONTROLS_V4, 0x03, 0x09)
        settings = int(flags) & int(DivertFlag.DIVERTED | DivertFlag.RAW_XY)
        value = settings | int(DivertFlag.DIVERTED_VALID | DivertFlag.RAW_XY_VALID)
        self.long_call(index, 0x03, bytes([cid >> 8, cid & 0xFF, value]))
        time.sleep(0.02)
        if settings:
            self._wanted[int(cid)] = settings
        else:
            self._wanted.pop(int(cid), None)
            self._held.discard(int(cid))
        return self.reporting_flags(cid)

    def divert(self, cid: int, raw_xy: bool = False) -> int:
        flags = DivertFlag.DIVERTED | (DivertFlag.RAW_XY if raw_xy else 0)
        return self.set_reporting(cid, flags)

    def release(self, cid: int) -> int:
        return self.set_reporting(cid, 0)

    def release_diverts(self) -> None:
        """Undo every diversion this object created (safe to call repeatedly)."""
        for cid in list(self._wanted):
            try:
                self.release(cid)
            except (HidppError, OSError):
                pass
        self._wanted.clear()
        self._held.clear()

    def reapply_diverts(self) -> None:
        """Re-send our diversions; they are volatile and lost when the remote
        power-cycles or reconnects."""
        self._held.clear()
        for cid, settings in list(self._wanted.items()):
            self.set_reporting(cid, settings)

    def divert_defaults(self) -> dict[str, int]:
        """Divert double-click and the main-button hold (with raw X/Y)."""
        out = {}
        out["double_click"] = self.divert(CID.DOUBLE_CLICK)
        out["pointer"] = self.divert(CID.POINTER, raw_xy=True)
        return out

    def divert_holds(self) -> dict[str, int]:
        """Also divert hold-Next / hold-Back with raw X/Y."""
        return {"next": self.divert(CID.NEXT, raw_xy=True),
                "back": self.divert(CID.BACK, raw_xy=True)}

    # -- notification decoding ---------------------------------------

    def controls_index(self) -> int:
        """Cached index of REPROG_CONTROLS_V4 (resolved once)."""
        if self._controls_index is None:
            self.prime()
        return self._controls_index or 0

    def decode(self, notification: Notification) -> list:
        """Turn a notification into zero or more :class:`spotlight.input.Event`."""
        from .input import Event, EventKind

        if notification.device != self.device_index:
            return []
        index = notification.feature_index
        if index and index == self._wireless_index:
            # 0x1D4B: the device (re)connected and has forgotten volatile state
            return [Event(EventKind.DEVICE_ONLINE, value=notification.params[:3].hex())]
        params = notification.params
        if index and index == self._battery_index:
            if notification.function != 0x00 or len(params) < 3:
                return []
            return [Event(EventKind.BATTERY,
                          value=Battery(params[0], params[1], params[2]))]
        if index != self.controls_index():
            return []

        if notification.function == 0x00:
            # divertedButtonsEvent: up to four CIDs currently held, big-endian
            pressed = {cid for cid in (int.from_bytes(params[i:i + 2], "big")
                                       for i in range(0, min(len(params), 8) - 1, 2)) if cid}
            events = []
            for cid in sorted(self._held - pressed):
                if cid != CID.DOUBLE_CLICK:
                    events.append(Event(EventKind.HOLD_END, cid=cid))
            for cid in sorted(pressed - self._held):
                kind = (EventKind.DOUBLE_CLICK if cid == CID.DOUBLE_CLICK
                        else EventKind.HOLD_START)
                events.append(Event(kind, cid=cid))
            self._held = pressed
            return events

        if notification.function == 0x01:
            # divertedRawXYEvent: int16 big-endian deltas
            if len(params) < 4:
                return []
            dx = int.from_bytes(params[0:2], "big", signed=True)
            dy = int.from_bytes(params[2:4], "big", signed=True)
            held = sorted(self._held - {int(CID.DOUBLE_CLICK)})
            return [Event(EventKind.HOLD_MOVE, dx=dx, dy=dy, cid=held[0] if held else 0)]

        return []
