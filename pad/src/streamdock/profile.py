"""Per-model device contracts.

Image geometry is not exposed by the HID descriptor, so it must be part of the
device profile just like the button/slot layout.  Keeping it here prevents the
renderer, transport, CLI, and documentation from growing independent guesses.
"""
from __future__ import annotations

from dataclasses import dataclass

from .layout import HOTSPOTEK_5548_1000, VSD_N1_5548_1002, Layout


@dataclass(frozen=True)
class DeviceProfile:
    name: str
    vid: int
    pid: int
    layout: Layout
    key_px: int
    rotation: int = 0


HOTSPOTEK_M18 = DeviceProfile(
    name="VSD Inside M18 / HOTSPOTEK 0x5548:0x1000",
    vid=0x5548,
    pid=0x1000,
    layout=HOTSPOTEK_5548_1000,
    key_px=64,
)

# VSD Inside Stream Dock N1 reports 0x5548:0x1002. Same HOTSPOTEK vendor and
# protocol as the M18; layout reused pending confirmation of its key grid.
HOTSPOTEK_N1 = DeviceProfile(
    name="VSD Inside Stream Dock N1 / HOTSPOTEK 0x5548:0x1002",
    vid=0x5548,
    pid=0x1002,
    layout=VSD_N1_5548_1002,
    # The panel scales whatever it is given to fit a key, so this is a quality
    # knob rather than a hardware constant -- 64 looked soft, 128 is crisp.
    key_px=128,
)

DEFAULT_PROFILE = HOTSPOTEK_M18
PROFILES = {
    (HOTSPOTEK_M18.vid, HOTSPOTEK_M18.pid): HOTSPOTEK_M18,
    (HOTSPOTEK_N1.vid, HOTSPOTEK_N1.pid): HOTSPOTEK_N1,
}


def profile_for(vid: int, pid: int) -> DeviceProfile | None:
    return PROFILES.get((vid, pid))
