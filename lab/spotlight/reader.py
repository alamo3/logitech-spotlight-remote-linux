"""Reader: one event stream over HID++ notifications and HID reports."""

from __future__ import annotations

import logging
import time

from .constants import CID, RECEIVER_PIDS, VENDOR_ID
from .device import Spotlight, find_receivers
from .hidpp import HidppError, Notification
from .input import Event, EventKind, EvdevSource, HidrawSource, select_sources

log = logging.getLogger(__name__)


class Reader:
    """Merges the receiver's HID and HID++ channels into a single event stream.

    ``divert=True`` enables the HID++ side: double-click, plus hold start/end and
    raw X/Y for the main button. Note that this *replaces* the native pointer
    motion: the remote only moves the cursor while the main button is held, and
    a diverted hold sends HOLD_MOVE instead of POINTER_MOVE. Short clicks, Next
    and Back stay native either way.
    """

    def __init__(self, device: Spotlight, open_inputs: bool = True,
                 divert: bool = False, backend: str = "hidraw"):
        self.device = device
        self.sources: list = []
        self.events: list[Event] = []
        self._pending: list[Event] = []
        self.diverted = False
        self.raw_reports = 0
        self.raw_notifications = 0
        self.device.prime()               # cache before the notification path

        if open_inputs:
            if backend == "evdev":
                self._open_evdev()
            else:
                self._open_hidraw()

        if divert:
            try:
                self.device.divert_defaults()
            except HidppError as exc:
                log.warning("could not divert controls: %s", exc)
            # trust the device, not the write: verify the read-back
            flags = self.device.reporting_flags(CID.DOUBLE_CLICK)
            self.diverted = bool(flags & 0x01)
            if not self.diverted:
                log.warning("divert did not stick (flags=0x%02X); device may be asleep",
                            flags)

    # -- setup --------------------------------------------------------

    def _open_hidraw(self) -> None:
        for receiver in find_receivers():
            if receiver.vendor != self.device.transport.path:
                continue
            for path, role in ((receiver.keyboard, "keyboard"),
                               (receiver.pointer, "pointer")):
                if not path:
                    continue
                try:
                    self.sources.append(HidrawSource(path, role))
                except OSError as exc:
                    log.warning("cannot open %s: %s", path, exc)

    def _open_evdev(self) -> None:
        import glob
        for path in sorted(glob.glob("/dev/input/event*")):
            ids = f"/sys/class/input/{path.rsplit('/', 1)[-1]}/device/id/"
            try:
                with open(ids + "vendor") as fh:
                    vendor = int(fh.read(), 16)
                with open(ids + "product") as fh:
                    product = int(fh.read(), 16)
            except (OSError, ValueError):
                continue
            if vendor != VENDOR_ID or product not in RECEIVER_PIDS:
                continue
            try:
                self.sources.append(EvdevSource(path))
            except OSError as exc:
                log.warning("cannot open %s: %s", path, exc)

    def close(self) -> None:
        for source in self.sources:
            source.close()
        self.sources.clear()
        self.device.release_diverts()
        self.diverted = False
        self.device.close()

    # -- polling ------------------------------------------------------

    def poll(self, timeout: float = 0.2) -> list[Event]:
        """Wait up to ``timeout`` and return every event seen."""
        out = self._pending
        self._pending = []

        sources = list(self.sources) + [self.device.transport]
        ready = select_sources(sources, timeout)
        transport = self.device.transport
        for source in ready:
            if source is not transport:
                for event in source.read():
                    self.raw_reports += 1
                    out.append(event)
        # also flush notifications that were queued while a request was pending
        if transport in ready or transport.notifications:
            reconnect = False
            for frame in transport.drain(0.0):
                self.raw_notifications += 1
                notification = Notification.parse(frame)
                if notification is None:
                    continue
                for event in self.device.decode(notification):
                    reconnect |= event.kind is EventKind.DEVICE_ONLINE
                    out.append(event)
            if reconnect and self.diverted:
                try:
                    self.device.reapply_diverts()
                except (HidppError, OSError) as exc:
                    log.warning("could not re-apply diverts: %s", exc)
        return out

    def run(self, callback, duration: float | None = None) -> None:
        """Call ``callback(event)`` until ``duration`` elapses."""
        deadline = None if duration is None else time.monotonic() + duration
        try:
            while deadline is None or time.monotonic() < deadline:
                remaining = None if deadline is None else max(deadline - time.monotonic(), 0)
                wait = 0.25 if remaining is None else min(0.25, remaining)
                for event in self.poll(wait):
                    if callback(event) is False:
                        return
        except KeyboardInterrupt:
            return


def open_reader(divert: bool = False, backend: str = "hidraw",
                vendor_node: str | None = None, wait: float = 15.0) -> Reader:
    device = Spotlight.open(vendor_node=vendor_node, wait=wait)
    return Reader(device, divert=divert, backend=backend)
