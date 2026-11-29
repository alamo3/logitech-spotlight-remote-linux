"""HID++ transport for Logitech receivers, tuned for the Spotlight firmware.

Verified behaviours encoded here:

* feature ids travel **big-endian** (``struct.pack(">H", ...)``)
* short requests may be answered with 20-byte long reports
* a reply echoes the request's function|software-id byte exactly, so replies are
  matched on equality; frames with software id 0 are notifications
* errors carry sub-id 0x8F when the receiver answers and 0xFF when the device does
"""

from __future__ import annotations

import errno
import os
import select
import struct
import time
from dataclasses import dataclass

from .constants import (
    ERROR_SUBID_DEVICE,
    ERROR_SUBID_RECEIVER,
    NOTIFY_REPORT_IDS,
    REPORT_LONG,
    REPORT_SHORT,
    SWID,
)


class HidppError(Exception):
    """Raised when the device returns a HID++ error reply."""

    def __init__(self, feature: int, function: int, code: int):
        self.feature = feature
        self.function = function
        self.code = code
        try:
            name = ErrorCodeName(code)
        except ValueError:
            name = f"0x{code:02X}"
        super().__init__(f"feature 0x{feature:04X} fn {function}: {name}")


def ErrorCodeName(code: int) -> str:
    from .constants import ErrorCode

    try:
        return ErrorCode(code).name
    except ValueError:
        return f"0x{code:02X}"


class Transport:
    """Raw HID++ messaging on one hidraw node."""

    def __init__(self, path: str, timeout: float = 0.6):
        self.path = path
        self.timeout = timeout
        self.fd = os.open(path, os.O_RDWR | os.O_NONBLOCK)
        self.notifications: list[bytes] = []
        self._swid = SWID

    # -- lifecycle ---------------------------------------------------

    def close(self) -> None:
        try:
            os.close(self.fd)
        except OSError:
            pass

    def __enter__(self) -> "Transport":
        return self

    def __exit__(self, *exc) -> None:
        self.close()

    @property
    def fileno(self) -> int:
        return self.fd

    # -- io ----------------------------------------------------------

    def _read_frames(self, wait: float, settle: float = 0.05) -> list[bytes]:
        frames: list[bytes] = []
        deadline = time.monotonic() + wait
        while True:
            # a zero wait must still poll once, otherwise queued notifications
            # are never collected
            remain = deadline - time.monotonic()
            try:
                ready, _, _ = select.select([self.fd], [], [],
                                            remain if remain > 0 else 0.0)
            except InterruptedError:
                continue
            if not ready:
                break
            try:
                data = os.read(self.fd, 64)
            except BlockingIOError:
                continue
            except OSError as exc:
                raise HidppError(0, 0, exc.errno or 0) from exc
            if not data:
                break
            frames.append(data)
            deadline = min(deadline, time.monotonic() + settle)
        return frames

    def _next_swid(self) -> int:
        """Rotate the software id (1..15) so a late reply to an earlier request
        can never be mistaken for the reply to the current one."""
        self._swid = self._swid % 15 + 1
        return self._swid

    def call(
        self,
        device: int,
        feature_index: int,
        function: int,
        params: bytes = b"",
        *,
        timeout: float | None = None,
        attempts: int = 2,
        software_id: int | None = None,
    ) -> bytes | None:
        """Send one request and return the matching reply frame.

        Returns ``None`` on timeout; raises :class:`HidppError` on an error reply.
        """
        if software_id is None:
            software_id = self._next_swid()
        func_byte = ((function & 0x0F) << 4) | (software_id & 0x0F)
        frame = bytes([REPORT_SHORT, device, feature_index, func_byte])
        frame += params.ljust(3, b"\x00")[:3]
        wait = self.timeout if timeout is None else timeout

        for attempt in range(attempts):
            try:
                os.write(self.fd, frame)
            except OSError as exc:
                if exc.errno == errno.EPIPE:
                    # wrong report length or device gone
                    raise HidppError(feature_index, function, 0xEE) from exc
                raise
            for reply in self._read_frames(wait):
                if len(reply) < 5:
                    continue
                if reply[2] in (ERROR_SUBID_RECEIVER, ERROR_SUBID_DEVICE):
                    if reply[3] == feature_index and reply[4] == func_byte:
                        code = reply[5] if len(reply) > 5 else 0
                        raise HidppError(feature_index, function, code)
                    continue
                if reply[2] == feature_index and reply[3] == func_byte:
                    return reply
                if not reply[3] & 0x0F:
                    self.notifications.append(reply)
            if attempt + 1 < attempts:
                time.sleep(0.05)
        return None

    def write_long(self, device: int, feature_index: int, function: int,
                   params: bytes, software_id: int | None = None) -> bytes | None:
        """Long (20-byte) request, used by the control-diversion API."""
        if software_id is None:
            software_id = self._next_swid()
        func_byte = ((function & 0x0F) << 4) | (software_id & 0x0F)
        frame = bytes([REPORT_LONG, device, feature_index, func_byte])
        frame += params.ljust(16, b"\x00")[:16]
        os.write(self.fd, frame)
        for reply in self._read_frames(self.timeout):
            if len(reply) < 5:
                continue
            if reply[2] in (ERROR_SUBID_RECEIVER, ERROR_SUBID_DEVICE):
                if reply[3] == feature_index and reply[4] == func_byte:
                    raise HidppError(feature_index, function,
                                     reply[5] if len(reply) > 5 else 0)
                continue
            if reply[2] == feature_index and reply[3] == func_byte:
                return reply
            if not reply[3] & 0x0F:
                self.notifications.append(reply)
        return None

    def drain(self, wait: float = 0.02) -> list[bytes]:
        """Collect notifications that arrived since the last request."""
        queued, self.notifications = self.notifications, []
        return queued + self._read_frames(wait)


@dataclass
class Notification:
    """A decoded device notification (software id 0)."""

    device: int
    feature_index: int
    function: int
    params: bytes
    raw: bytes

    @classmethod
    def parse(cls, frame: bytes) -> "Notification | None":
        if len(frame) < 4 or frame[3] & 0x0F:
            return None
        if frame[0] not in (REPORT_SHORT, REPORT_LONG):
            return None
        return cls(
            device=frame[1],
            feature_index=frame[2],
            function=frame[3] >> 4,
            params=frame[4:],
            raw=frame,
        )

    @property
    def u16_be(self) -> int:
        return (self.params[0] << 8) | self.params[1] if len(self.params) > 1 else 0
