"""Python control layer for the Logitech Spotlight presentation remote on Linux.

Protocol facts, wire formats and the reasoning behind them live in
docs/reverse-engineering-notes.md.
"""

from .constants import CID, DivertFlag, Feature
from .device import Battery, FirmwareEntity, Spotlight, find_receivers
from .hidpp import HidppError, Notification, Transport
from .input import Event, EventKind, EvdevSource, HidrawSource
from .mapping import Action, Mapper, Profile, UInputInjector, key
from .reader import Reader, open_reader

__all__ = [
    "Action", "Battery", "CID", "DivertFlag", "Event", "EventKind", "EvdevSource",
    "Feature", "FirmwareEntity", "HidppError", "HidrawSource", "Mapper",
    "Notification", "Profile", "Reader", "Spotlight", "Transport",
    "UInputInjector", "find_receivers", "key", "open_reader",
]
__version__ = "0.1.0"
