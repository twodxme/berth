"""The M18's hardware image contract, independent of a connected device."""
import io
import struct

from PIL import Image

from streamdock.device import StreamDock
from streamdock.profile import HOTSPOTEK_M18, profile_for


def test_exact_usb_id_selects_the_64px_m18_profile():
    profile = profile_for(0x5548, 0x1000)
    assert profile is HOTSPOTEK_M18
    assert profile.key_px == 64


def test_unknown_usb_id_has_no_guessed_geometry():
    assert profile_for(0xFFFF, 0xFFFF) is None


def test_transport_encodes_a_64px_jpeg():
    """Catch regressions between renderer geometry and the actual BAT payload."""
    sd = object.__new__(StreamDock)
    sd.profile = HOTSPOTEK_M18
    captured = {}
    sd._write = lambda payload, prefix=b"": captured.setdefault("header", payload)
    sd._write_raw_chunks = lambda data: captured.setdefault("jpeg", data)
    sd.refresh = lambda: None

    sd.set_slot_image(11, Image.new("RGB", (137, 91), "red"))

    header = captured["header"]
    jpeg = captured["jpeg"]
    assert header[:3] == b"BAT"
    assert struct.unpack(">I", header[3:7])[0] == len(jpeg)
    assert header[7] == 11
    assert Image.open(io.BytesIO(jpeg)).size == (64, 64)


# ---- find_device: which pad is plugged in, without a --pid ----

def _hid(vid, pid):
    return {"vendor_id": vid, "product_id": pid, "usage_page": 0xFFA0}


def test_find_device_finds_the_n1_among_other_hid_devices():
    from streamdock.device import find_device
    def fake():
        return [_hid(0x046D, 0xC52B), _hid(0x5548, 0x1002)]
    assert find_device(fake) == (0x5548, 0x1002)


def test_find_device_finds_the_m18():
    from streamdock.device import find_device
    assert find_device(lambda: [_hid(0x5548, 0x1000)]) == (0x5548, 0x1000)


def test_find_device_returns_none_without_a_known_pad():
    from streamdock.device import find_device
    assert find_device(lambda: []) is None
    assert find_device(lambda: [_hid(0x046D, 0xC52B), _hid(0x5548, 0x9999)]) is None


def test_find_device_survives_an_enumeration_error():
    from streamdock.device import find_device

    def boom():
        raise OSError("hid unavailable")
    assert find_device(boom) is None
