"""Map reader events onto desktop functions, with optional uinput injection."""

from __future__ import annotations

import logging
import os
import struct
import subprocess
from dataclasses import dataclass, field

from .constants import CID
from .input import Event, EventKind

log = logging.getLogger(__name__)

# minimal keycode table (linux/input-event-codes.h)
KEYS = {
    "KEY_ESC": 1, "KEY_1": 2, "KEY_A": 30, "KEY_B": 48, "KEY_C": 46, "KEY_D": 32,
    "KEY_E": 18, "KEY_F": 33, "KEY_H": 35, "KEY_M": 50, "KEY_P": 25, "KEY_S": 31,
    "KEY_T": 20, "KEY_V": 47, "KEY_W": 17, "KEY_Z": 44,
    "KEY_SPACE": 57, "KEY_ENTER": 28, "KEY_TAB": 15, "KEY_BACKSPACE": 14,
    "KEY_LEFT": 105, "KEY_RIGHT": 106, "KEY_UP": 103, "KEY_DOWN": 108,
    "KEY_PAGEUP": 104, "KEY_PAGEDOWN": 109, "KEY_HOME": 102, "KEY_END": 107,
    "KEY_F5": 63, "KEY_F11": 87, "KEY_F12": 88,
    "KEY_BRIGHTNESSDOWN": 224, "KEY_BRIGHTNESSUP": 225,
}


@dataclass
class Action:
    """One mapped behaviour.

    kind: ``key`` (tap arg), ``exec`` (run arg), ``log``, ``none``; for hold-move
    also ``pointer`` (move the cursor) and ``scroll`` (vertical wheel).
    """

    kind: str
    arg: object = None


def key(name: str) -> Action:
    return Action("key", name)


@dataclass
class Profile:
    """Default profile. Anything left unmapped stays native HID behaviour."""

    events: dict[EventKind, Action] = field(default_factory=lambda: {
        # next/back/click already reach applications as arrow keys and BTN_LEFT
        EventKind.NEXT: Action("none"),
        EventKind.BACK: Action("none"),
        EventKind.CLICK: Action("none"),
        # no native equivalent: only exists via HID++ diversion
        EventKind.DOUBLE_CLICK: key("KEY_B"),      # black screen
    })
    # what motion does while a diverted control is held, per control id
    hold: dict[int, Action] = field(default_factory=lambda: {
        # diverting the main button removes the native cursor motion, so the
        # default has to put it back
        int(CID.POINTER): Action("pointer"),
        int(CID.NEXT): Action("scroll"),
        int(CID.BACK): Action("scroll"),
    })
    # raw hold-move units per wheel click
    scroll_divisor: int = 24
    # raw hold-move units -> cursor units (not yet calibrated against native)
    pointer_scale: float = 1.0


class UInputInjector:
    """Small uinput writer for keys, cursor motion and vertical scroll."""

    UI_DEV_CREATE = 0x5501
    UI_DEV_DESTROY = 0x5502
    UI_SET_EVBIT = 0x40045564
    UI_SET_KEYBIT = 0x40045565
    UI_SET_RELBIT = 0x40045566
    EV_SYN, EV_KEY, EV_REL = 0x00, 0x01, 0x02
    REL_X, REL_Y, REL_WHEEL = 0x00, 0x01, 0x08
    BTN_LEFT = 0x110

    def __init__(self, name: str = "spotlight-reader"):
        import fcntl

        self._fcntl = fcntl
        self.fd = os.open("/dev/uinput", os.O_WRONLY | os.O_NONBLOCK)
        fcntl.ioctl(self.fd, self.UI_SET_EVBIT, self.EV_KEY)
        fcntl.ioctl(self.fd, self.UI_SET_EVBIT, self.EV_REL)
        for code in KEYS.values():
            fcntl.ioctl(self.fd, self.UI_SET_KEYBIT, code)
        # BTN_LEFT is never pressed; libinput needs it to treat this as a pointer
        fcntl.ioctl(self.fd, self.UI_SET_KEYBIT, self.BTN_LEFT)
        for rel in (self.REL_X, self.REL_Y, self.REL_WHEEL):
            fcntl.ioctl(self.fd, self.UI_SET_RELBIT, rel)

        # struct uinput_user_dev
        setup = struct.pack("80sHHHHi", name.encode()[:79], 0x03, 0x046D, 0xC53E, 1, 0)
        setup += b"\x00" * (64 * 4 * 4)
        os.write(self.fd, setup)
        fcntl.ioctl(self.fd, self.UI_DEV_CREATE)

    def _emit(self, etype: int, code: int, value: int) -> None:
        os.write(self.fd, struct.pack("qqHHi", 0, 0, etype, code, value))

    def tap(self, name: str) -> None:
        code = KEYS.get(name)
        if code is None:
            log.warning("unknown key %s", name)
            return
        self._emit(self.EV_KEY, code, 1)
        self._emit(self.EV_SYN, 0, 0)
        self._emit(self.EV_KEY, code, 0)
        self._emit(self.EV_SYN, 0, 0)

    def move(self, dx: int, dy: int) -> None:
        if not dx and not dy:
            return
        if dx:
            self._emit(self.EV_REL, self.REL_X, dx)
        if dy:
            self._emit(self.EV_REL, self.REL_Y, dy)
        self._emit(self.EV_SYN, 0, 0)

    def scroll(self, clicks: int) -> None:
        if not clicks:
            return
        self._emit(self.EV_REL, self.REL_WHEEL, clicks)
        self._emit(self.EV_SYN, 0, 0)

    def close(self) -> None:
        try:
            self._fcntl.ioctl(self.fd, self.UI_DEV_DESTROY)
        except OSError:
            pass
        os.close(self.fd)


class Mapper:
    """Applies a :class:`Profile` to the event stream."""

    def __init__(self, profile: Profile | None = None,
                 injector: UInputInjector | None = None):
        self.profile = profile or Profile()
        self.injector = injector
        self._scroll_acc = 0.0
        self._move_acc = [0.0, 0.0]

    def handle(self, event: Event) -> str | None:
        """Act on one event, returning a short description (for logging)."""
        if event.kind in (EventKind.HOLD_START, EventKind.HOLD_END):
            self._scroll_acc = 0.0
            self._move_acc = [0.0, 0.0]
            return None

        if event.kind is EventKind.HOLD_MOVE:
            return self._handle_hold(event)

        action = self.profile.events.get(event.kind)
        if action is None or action.kind == "none":
            return None

        if action.kind == "key":
            self._inject_key(str(action.arg))
            return f"key {action.arg}"
        if action.kind == "exec":
            try:
                subprocess.Popen(str(action.arg), shell=True)
            except OSError as exc:
                log.warning("exec failed: %s", exc)
                return None
            return f"exec {action.arg}"
        if action.kind == "log":
            log.info("%s", event)
            return "logged"
        return None

    def _handle_hold(self, event: Event) -> str | None:
        action = self.profile.hold.get(event.cid or int(CID.POINTER))
        if action is None:
            return None
        if action.kind == "pointer":
            scale = self.profile.pointer_scale
            self._move_acc[0] += event.dx * scale
            self._move_acc[1] += event.dy * scale
            dx, dy = int(self._move_acc[0]), int(self._move_acc[1])
            if not dx and not dy:
                return None
            self._move_acc[0] -= dx
            self._move_acc[1] -= dy
            if self.injector:
                self.injector.move(dx, dy)
            return f"move {dx:+d},{dy:+d}"
        if action.kind != "scroll":
            return None
        self._scroll_acc += event.dy
        divisor = max(self.profile.scroll_divisor, 1)
        clicks = int(self._scroll_acc / divisor)
        if not clicks:
            return None
        self._scroll_acc -= clicks * divisor
        if self.injector:
            self.injector.scroll(-clicks)
        return f"scroll {clicks:+d}"

    def _inject_key(self, name: str) -> None:
        if self.injector:
            self.injector.tap(name)
