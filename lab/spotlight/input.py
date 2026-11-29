"""Unified event model plus the HID (hidraw) and evdev input backends."""

from __future__ import annotations

import enum
import os
import select
import struct
import time
from dataclasses import dataclass, field

from .constants import HID_KEY_BACK, HID_KEY_NEXT, POINTER_BIT_LEFT, POINTER_REPORT_ID


class EventKind(enum.Enum):
    NEXT = "next"
    BACK = "back"
    CLICK = "click"                  # short press of the main button (native HID)
    DOUBLE_CLICK = "double_click"    # HID++ only, needs diversion
    HOLD_START = "hold_start"        # a diverted control went down (event.cid)
    HOLD_END = "hold_end"
    HOLD_MOVE = "hold_move"          # raw X/Y while event.cid is held (HID++)
    POINTER_MOVE = "pointer_move"    # ordinary relative motion (HID)
    DEVICE_ONLINE = "device_online"
    DEVICE_OFFLINE = "device_offline"
    BATTERY = "battery"


@dataclass
class Event:
    kind: EventKind
    ts: float = field(default_factory=time.monotonic)
    dx: int = 0
    dy: int = 0
    cid: int = 0
    value: object = None

    def __str__(self) -> str:
        extra = ""
        if self.dx or self.dy:
            extra = f" dx={self.dx:+d} dy={self.dy:+d}"
        if self.cid:
            extra += f" cid=0x{self.cid:04X}"
        if self.value is not None:
            extra += f" {self.value}"
        return f"{self.kind.value}{extra}"


def _sign12(value: int) -> int:
    return value - 4096 if value >= 2048 else value


class KeyboardReportDecoder:
    """Interface 1.0: 8-byte report, no report id -> [mods][res][key1..key6]."""

    SIZE = 8

    def __init__(self) -> None:
        self._pressed: set[int] = set()

    def feed(self, report: bytes) -> list[Event]:
        keys = {k for k in report[2:8] if k}
        events = []
        for key in keys - self._pressed:
            if key == HID_KEY_NEXT:
                events.append(Event(EventKind.NEXT))
            elif key == HID_KEY_BACK:
                events.append(Event(EventKind.BACK))
        self._pressed = keys
        return events


class PointerReportDecoder:
    """Interface 1.1: report id 0x02, 16 button bits, two 12-bit rel axes."""

    def __init__(self) -> None:
        self._buttons = 0

    def feed(self, report: bytes) -> list[Event]:
        if len(report) < 6 or report[0] != POINTER_REPORT_ID:
            return []
        buttons = report[1] | (report[2] << 8)
        dx = _sign12(report[3] | ((report[4] & 0x0F) << 8))
        dy = _sign12((report[4] >> 4) | (report[5] << 4))
        events = []
        if buttons & POINTER_BIT_LEFT and not self._buttons & POINTER_BIT_LEFT:
            events.append(Event(EventKind.CLICK))
        if dx or dy:
            events.append(Event(EventKind.POINTER_MOVE, dx=dx, dy=dy))
        self._buttons = buttons
        return events


class HidrawSource:
    """Reads one receiver interface and decodes it with the given strategy."""

    def __init__(self, path: str, role: str):
        self.path = path
        self.role = role
        self.fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK)
        self.decoder = (KeyboardReportDecoder() if role == "keyboard"
                        else PointerReportDecoder())

    @property
    def fileno(self) -> int:
        return self.fd

    def read(self) -> list[Event]:
        events: list[Event] = []
        while True:
            try:
                data = os.read(self.fd, 64)
            except BlockingIOError:
                break
            if not data:
                break
            try:
                events.extend(self.decoder.feed(data))
            except (IndexError, struct.error):
                continue
        return events

    def close(self) -> None:
        try:
            os.close(self.fd)
        except OSError:
            pass


# --- evdev backend (structure-compatible with Linux input_event) -----------

EV_SYN, EV_KEY, EV_REL = 0, 1, 2
KEY_RIGHT, KEY_LEFT, KEY_B = 106, 105, 48
BTN_LEFT = 0x110
REL_X, REL_Y = 0, 1
EVENT_FORMAT = "qqHHi"
EVENT_SIZE = struct.calcsize(EVENT_FORMAT)


class EvdevSource:
    """Minimal evdev reader so the same event stream works from /dev/input.

    Prefer this in production: it coexists with the input subsystem and can be
    grabbed (EVIOCGRAB) when remapping is required.
    """

    KEYS = {KEY_RIGHT: EventKind.NEXT, KEY_LEFT: EventKind.BACK, BTN_LEFT: EventKind.CLICK}

    def __init__(self, path: str, grab: bool = False):
        self.path = path
        self.fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK)
        if grab:
            import fcntl
            EVIOCGRAB = 0x40044590
            fcntl.ioctl(self.fd, EVIOCGRAB, 1)
        self._buf = b""

    @property
    def fileno(self) -> int:
        return self.fd

    def read(self) -> list[Event]:
        events: list[Event] = []
        try:
            data = os.read(self.fd, 64 * EVENT_SIZE)
        except BlockingIOError:
            return events
        self._buf += data
        while len(self._buf) >= EVENT_SIZE:
            chunk, self._buf = self._buf[:EVENT_SIZE], self._buf[EVENT_SIZE:]
            _sec, _usec, etype, code, value = struct.unpack(EVENT_FORMAT, chunk)
            if etype == EV_KEY and value == 1:
                kind = self.KEYS.get(code)
                if kind:
                    events.append(Event(kind))
            elif etype == EV_REL:
                if code == REL_X:
                    events.append(Event(EventKind.POINTER_MOVE, dx=value))
                elif code == REL_Y:
                    events.append(Event(EventKind.POINTER_MOVE, dy=value))
        return events

    def close(self) -> None:
        try:
            os.close(self.fd)
        except OSError:
            pass


def select_sources(sources: list, timeout: float | None) -> list:
    """Return the subset of sources with data pending."""
    if not sources:
        if timeout:
            time.sleep(timeout)
        return []
    try:
        ready, _, _ = select.select([s.fileno for s in sources], [], [], timeout)
    except InterruptedError:
        return []
    by_fd = {s.fileno: s for s in sources}
    return [by_fd[fd] for fd in ready]
