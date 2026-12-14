"""``usb_info`` (sysfs only, never the device) and ``streamdock info``."""
import json
import os

import yaml
from typer.testing import CliRunner

from streamdock.cli import app
from streamdock.device import usb_info
from streamdock.sets import PadSettings, save_pad, write_current

runner = CliRunner()

N1_ATTRS = {"idVendor": "5548", "idProduct": "1002", "manufacturer": "HOTSPOTEKUSB",
            "product": "HOTSPOTEKUSB HID DEMO", "serial": "0123456789AB", "speed": "480",
            "busnum": "3", "devpath": "2.3.4"}


def _usb_device(root, name, **attrs):
    d = root / name
    d.mkdir(parents=True)
    for k, v in attrs.items():
        (d / k).write_text(v + "\n")
    return d


def _sysfs(tmp_path):
    root = tmp_path / "sys"
    _usb_device(root, "usb3", idVendor="1d6b", idProduct="0002", product="xHCI Host Controller")
    _usb_device(root, "3-1", idVendor="046d", idProduct="c52b", product="Receiver")
    (root / "3-2.3.4:1.0").mkdir(parents=True)          # an interface dir: no ids
    _usb_device(root, "3-2.3.4", **N1_ATTRS)
    return root


EXPECTED = {"product": "Stream Dock N1", "usb_product": "HOTSPOTEKUSB HID DEMO",
            "manufacturer": "HOTSPOTEKUSB", "serial": "0123456789AB", "vid_pid": "5548:1002",
            "port": "bus 3, port 2.3.4", "speed_mbps": 480, "count": 1}


def test_usb_info_reads_the_pad_from_sysfs(tmp_path):
    assert usb_info(_sysfs(tmp_path)) == EXPECTED


def test_usb_info_no_matching_device_is_none(tmp_path):
    root = tmp_path / "sys"
    _usb_device(root, "3-1", idVendor="046d", idProduct="c52b")
    assert usb_info(root) is None
    assert usb_info(tmp_path / "missing") is None


def test_usb_info_unreadable_attribute_is_null(tmp_path):
    root = _sysfs(tmp_path)
    (root / "3-2.3.4" / "serial").unlink()
    (root / "3-2.3.4" / "busnum").unlink()
    (root / "3-2.3.4" / "speed").write_text("fast\n")
    os.chmod(root / "3-2.3.4" / "manufacturer", 0)
    try:
        info = usb_info(root)
    finally:
        os.chmod(root / "3-2.3.4" / "manufacturer", 0o644)
    assert info["serial"] is None and info["port"] is None and info["speed_mbps"] is None
    if os.geteuid() != 0:                      # root reads mode-0 files anyway
        assert info["manufacturer"] is None
    assert info["vid_pid"] == "5548:1002" and info["product"] == "Stream Dock N1"


def test_usb_info_low_speed_keeps_the_fraction(tmp_path):
    root = tmp_path / "sys"
    _usb_device(root, "1-1", **{**N1_ATTRS, "speed": "1.5"})
    assert usb_info(root)["speed_mbps"] == 1.5


def test_usb_info_several_pads_takes_the_first_by_name_and_counts(tmp_path):
    root = tmp_path / "sys"
    _usb_device(root, "3-4", **{**N1_ATTRS, "serial": "SECOND", "devpath": "4"})
    _usb_device(root, "3-2", **{**N1_ATTRS, "serial": "FIRST", "devpath": "2"})
    info = usb_info(root)
    assert info["serial"] == "FIRST" and info["port"] == "bus 3, port 2" and info["count"] == 2


# ---- streamdock info -------------------------------------------------------

def _sets_root(tmp_path):
    root = tmp_path / "cfg"
    d = root / "sets" / "daily"
    d.mkdir(parents=True)
    (d / "set.yaml").write_text(yaml.safe_dump(
        {"settings": {"name": "Daily"}, "pages": [{"name": "main", "keys": []}]}))
    write_current(root, "daily")
    save_pad(root, PadSettings(brightness=70, style="slate", night_dim=True, night_brightness=20))
    return root


def _state(tmp_path, **fields):
    live = tmp_path / "run" / "streamdock" / "live"
    live.mkdir(parents=True)
    (live / "state.json").write_text(json.dumps(fields))


def _info(tmp_path, monkeypatch, root, sysfs):
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path / "run"))
    r = runner.invoke(app, ["info", "--json", "--root", str(root), "--sysfs", str(sysfs)])
    assert r.exit_code == 0, r.output
    return json.loads(r.stdout)


def test_info_json_prints_device_service_and_pad(tmp_path, monkeypatch):
    _state(tmp_path, connected=True, firmware="V1.2.3", connected_since=1700000100.5,
           service_started=1700000000.0, set="daily", set_name="Daily", page="main",
           night=True, away=False)
    out = _info(tmp_path, monkeypatch, _sets_root(tmp_path), _sysfs(tmp_path))
    from streamdock import __version__
    assert out == {
        "device": {**EXPECTED, "firmware": "V1.2.3", "connected": True,
                   "connected_since": 1700000100.5},
        "service": {"version": __version__, "started": 1700000000.0},
        "pad": {"keys": 15, "screens": 3, "buttons": 2, "knob": True, "key_px": 128,
                "set": "Daily", "page": "main", "brightness": 70,
                "effective_brightness": 20, "style": "slate"},
    }


def test_info_json_away_pad_off_is_null(tmp_path, monkeypatch):
    root = _sets_root(tmp_path)
    save_pad(root, PadSettings(brightness=70, away_off=True))
    _state(tmp_path, connected=True, away=True, night=False)
    out = _info(tmp_path, monkeypatch, root, _sysfs(tmp_path))
    assert out["pad"]["effective_brightness"] is None and out["pad"]["brightness"] == 70


def test_info_accepts_and_ignores_vid_pid(tmp_path, monkeypatch):
    # the installed wrapper appends --pid 4098 to every command
    root, sysfs = _sets_root(tmp_path), _sysfs(tmp_path)
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path / "run"))
    base = ["info", "--json", "--root", str(root), "--sysfs", str(sysfs)]
    plain = runner.invoke(app, base)
    r = runner.invoke(app, base + ["--vid", "21832", "--pid", "4098"])
    assert r.exit_code == 0, r.output
    assert json.loads(r.stdout) == json.loads(plain.stdout)


def test_info_text_without_state_says_program_not_running(tmp_path, monkeypatch):
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path / "run"))
    r = runner.invoke(app, ["info", "--root", str(_sets_root(tmp_path)),
                            "--sysfs", str(_sysfs(tmp_path))])
    lines = dict(line.split(":", 1) for line in r.stdout.splitlines())
    for row in ("firmware", "connected", "since"):
        assert lines[row.ljust(11)].strip() == "pad program not running"


def test_info_text_with_state_shows_connection(tmp_path, monkeypatch):
    _state(tmp_path, connected=True, firmware="V1.2.3", connected_since=1700000100.5)
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path / "run"))
    r = runner.invoke(app, ["info", "--root", str(_sets_root(tmp_path)),
                            "--sysfs", str(_sysfs(tmp_path))])
    assert "V1.2.3" in r.stdout and "True" in r.stdout
    assert "pad program not running" not in r.stdout


def test_info_json_nothing_there_is_null_not_a_traceback(tmp_path, monkeypatch):
    out = _info(tmp_path, monkeypatch, tmp_path / "no-root", tmp_path / "no-sys")
    from streamdock import __version__
    assert out["device"] is None
    assert out["service"] == {"version": __version__, "started": None}
    pad = out["pad"]
    assert pad["keys"] == 15 and pad["key_px"] == 128
    assert pad["set"] is None and pad["page"] is None and pad["effective_brightness"] is None
    assert pad["brightness"] is None and pad["style"] is None   # no sets root


def test_info_json_corrupt_files_are_null(tmp_path, monkeypatch):
    root = _sets_root(tmp_path)
    (root / "pad.yaml").write_text("brightness: [nope\n")
    live = tmp_path / "run" / "streamdock" / "live"
    live.mkdir(parents=True)
    (live / "state.json").write_text("{not json")
    out = _info(tmp_path, monkeypatch, root, _sysfs(tmp_path))
    assert out["device"]["firmware"] is None and out["device"]["connected"] is None
    assert out["device"]["connected_since"] is None and out["service"]["started"] is None
    assert out["pad"]["brightness"] is None and out["pad"]["style"] is None
    assert out["pad"]["set"] == "Daily"                  # from the sets root's current


def test_info_text_does_not_open_the_device(tmp_path, monkeypatch):
    import streamdock.cli as cli
    monkeypatch.setattr(cli, "StreamDock", None)         # any open would crash
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path / "run"))
    r = runner.invoke(app, ["info", "--root", str(_sets_root(tmp_path)),
                            "--sysfs", str(_sysfs(tmp_path))])
    assert r.exit_code == 0, r.output
    assert "Stream Dock N1" in r.stdout and "5548:1002" in r.stdout


def test_wrapper_pid_is_accepted_by_every_command_berth_runs_through_it(tmp_path, monkeypatch):
    # ~/.local/bin/streamdock appends --pid 4098 to everything except
    # sets|render-key|icons|migrate; Berth runs `features --json` and `info --json`.
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path / "run"))
    f = runner.invoke(app, ["features", "--json", "--pid", "4098"])
    assert f.exit_code == 0, f.output
    assert "folders" in json.loads(f.stdout)["features"]
    i = runner.invoke(app, ["info", "--json", "--root", str(_sets_root(tmp_path)),
                            "--sysfs", str(_sysfs(tmp_path)), "--pid", "4098"])
    assert i.exit_code == 0, i.output
    assert json.loads(i.stdout)["pad"]["keys"] == 15
