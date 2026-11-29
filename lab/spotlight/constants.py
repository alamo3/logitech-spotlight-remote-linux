"""Constants for the Logitech Spotlight (HID++ 4.2, receiver 046d:c53e).

Every value here was verified against the live device; see
docs/reverse-engineering-notes.md for the evidence trail.
"""

from __future__ import annotations

import enum

VENDOR_ID = 0x046D
RECEIVER_PIDS = (0xC53E,)

REPORT_SHORT = 0x10
REPORT_LONG = 0x11
REPORT_NOTIFY_SHORT = 0x20
REPORT_NOTIFY_LONG = 0x21
NOTIFY_REPORT_IDS = (0x20, 0x21, 0x40, 0x41)

ERROR_SUBID_RECEIVER = 0x8F   # receiver-generated errors
ERROR_SUBID_DEVICE = 0xFF     # device-generated errors

SWID = 0x0A                   # request software id (bit 3 set, per Solaar)


class Feature(enum.IntEnum):
    ROOT = 0x0000
    FEATURE_SET = 0x0001
    FW_VERSION = 0x0003
    DEVICE_NAME = 0x0005
    RESET = 0x0020
    BATTERY_STATUS = 0x1000
    PRESENTER_CONTROL = 0x1A00
    SENSOR_3D = 0x1A01
    REPROG_CONTROLS_V4 = 0x1B04
    WIRELESS_STATUS = 0x1D4B
    SWAP_BUTTON_CANCEL = 0x2005
    POINTER_SPEED = 0x2205


class CID(enum.IntEnum):
    """Control ids from REPROG_CONTROLS_V4 on the Spotlight (6 controls)."""

    # Press-and-HOLD of the main button. A short press is never reported here:
    # it stays a native BTN_LEFT even while this control is diverted
    # (docs/captures/divert.log).
    POINTER = 0x00D8
    DOUBLE_CLICK = 0x00DF
    UNKNOWN_D9 = 0x00D9
    NEXT = 0x00DA           # hold of Next (short press stays a native Right arrow)
    UNKNOWN_DB = 0x00DB
    BACK = 0x00DC           # hold of Back

    CLICK = 0x00D8          # deprecated alias of POINTER


class DivertFlag(enum.IntFlag):
    """Flag byte of setCidReporting (standard HID++ 2.0 feature 0x1B04).

    Every setting has its own *valid* bit one position higher; a setting whose
    valid bit is clear is left unchanged by the write. getCidReporting returns
    only the setting bits (0x01 / 0x04 / 0x10).
    """

    DIVERTED = 0x01
    DIVERTED_VALID = 0x02
    PERSIST = 0x04
    PERSIST_VALID = 0x08
    RAW_XY = 0x10           # raw X/Y stream while held; replaces native motion
    RAW_XY_VALID = 0x20


class ErrorCode(enum.IntEnum):
    SUCCESS = 0x00
    UNKNOWN = 0x01
    INVALID_ARGUMENT = 0x02
    OUT_OF_RANGE = 0x03
    HARDWARE_ERROR = 0x04
    LOGITECH_INTERNAL = 0x05
    INVALID_FEATURE_INDEX = 0x06
    INVALID_FUNCTION = 0x07
    BUSY = 0x08
    UNSUPPORTED = 0x09


# --- HID report layouts (interface 1.0 and 1.1 of the receiver) -------------

# interface 1.0, descriptor: 8-byte boot-style report, no report id
#   [modifiers][reserved][key1..key6]  (HID usage ids)
HID_KEY_NEXT = 0x4F   # Right arrow
HID_KEY_BACK = 0x50   # Left arrow

# interface 1.1, report id 0x02: 16 button bits + two 12-bit rel axes + wheel + pan
POINTER_REPORT_ID = 0x02
POINTER_BIT_LEFT = 0x0001
