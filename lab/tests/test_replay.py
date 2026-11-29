"""Replay docs/captures/divert.log through the decoder and mapper (no hardware)."""

import os
import sys
import unittest

LAB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
ROOT = os.path.join(LAB, "..")
sys.path.insert(0, LAB)

from spotlight import CID, EventKind, Mapper, Notification, Spotlight  # noqa: E402
from spotlight.input import PointerReportDecoder  # noqa: E402

LOG = os.path.join(ROOT, "docs", "captures", "divert.log")


class FakeTransport:
    """Records writes; answers getCidReporting with whatever was last set."""

    def __init__(self):
        self.sent = []
        self.state = {}

    def call(self, device, index, function, params=b"", **kw):
        if index == 0:                      # Root.getFeature -> controls at 7
            return bytes([0x11, device, 0, 0x0A, 7])
        cid = (params[0] << 8) | params[1]
        return bytes([0x11, device, index, 0x2A, params[0], params[1],
                      self.state.get(cid, 0)])

    def write_long(self, device, index, function, params):
        self.sent.append(bytes(params[:3]))
        cid, value = (params[0] << 8) | params[1], params[2]
        old = self.state.get(cid, 0)
        for bit in (0x01, 0x04, 0x10):      # setting applies only with its valid bit
            if value & (bit << 1):
                old = (old & ~bit) | (value & bit)
        self.state[cid] = old

    def close(self):
        pass


def frames(node):
    with open(LOG) as fh:
        for line in fh:
            parts = line.split("|")[0].split()
            if len(parts) > 2 and parts[1] == node:
                yield bytes(int(b, 16) for b in parts[2:])


def offline_device():
    device = Spotlight(FakeTransport())
    device._controls_index, device._wireless_index = 7, 4
    return device


class ReplayTest(unittest.TestCase):
    def decode_all(self):
        device, events = offline_device(), []
        for frame in frames("hidraw5"):
            note = Notification.parse(frame)
            if note:
                events.extend(device.decode(note))
        return events

    def test_capture_decodes_to_three_double_clicks_and_two_holds(self):
        kinds = [(e.kind, e.cid) for e in self.decode_all()
                 if e.kind is not EventKind.HOLD_MOVE]
        hold = [(EventKind.HOLD_START, CID.POINTER), (EventKind.HOLD_END, CID.POINTER)]
        self.assertEqual(kinds, [(EventKind.DOUBLE_CLICK, CID.DOUBLE_CLICK)] * 3 + hold * 2)

    def test_raw_xy_is_attributed_to_the_held_control(self):
        moves = [e for e in self.decode_all() if e.kind is EventKind.HOLD_MOVE]
        self.assertEqual(len(moves), 408)
        self.assertTrue(all(e.cid == CID.POINTER for e in moves))

    def test_short_clicks_stay_native(self):
        decoder, clicks = PointerReportDecoder(), 0
        for frame in frames("hidraw4"):
            clicks += sum(e.kind is EventKind.CLICK for e in decoder.feed(frame))
        self.assertEqual(clicks, 4)

    def test_hold_move_becomes_cursor_motion(self):
        class Sink:
            x = y = wheel = 0
            def move(self, dx, dy): self.x += dx; self.y += dy
            def scroll(self, n): self.wheel += n
            def tap(self, name): pass
        sink = Sink()
        mapper = Mapper(injector=sink)
        events = self.decode_all()
        for event in events:
            mapper.handle(event)
        moves = [e for e in events if e.kind is EventKind.HOLD_MOVE]
        self.assertEqual(sink.wheel, 0)
        self.assertEqual((sink.x, sink.y), (sum(e.dx for e in moves), sum(e.dy for e in moves)))


class DivertFlagTest(unittest.TestCase):
    def test_divert_and_release_send_both_valid_bits(self):
        device = offline_device()
        self.assertEqual(device.divert(CID.POINTER, raw_xy=True), 0x11)
        self.assertEqual(device.divert(CID.DOUBLE_CLICK), 0x01)
        device.release_diverts()
        self.assertEqual(device.transport.sent, [
            bytes([0x00, 0xD8, 0x33]), bytes([0x00, 0xDF, 0x23]),
            bytes([0x00, 0xD8, 0x22]), bytes([0x00, 0xDF, 0x22])])
        self.assertEqual(device.transport.state, {0xD8: 0, 0xDF: 0})

    def test_battery_notification(self):
        device = offline_device()
        device._battery_index = 6
        note = Notification.parse(bytes.fromhex("1101060019050000000000000000000000000000"))
        (event,) = device.decode(note)
        self.assertEqual(event.kind, EventKind.BATTERY)
        self.assertEqual((event.value.percent, event.value.next_percent), (25, 5))

    def test_reapply_after_reconnect(self):
        device = offline_device()
        device.divert_defaults()
        device.transport.state.clear()          # remote power-cycled
        device.reapply_diverts()
        self.assertEqual(device.transport.state, {0xD8: 0x11, 0xDF: 0x01})


if __name__ == "__main__":
    unittest.main()
