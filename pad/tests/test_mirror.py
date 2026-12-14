import json
import os
from pathlib import Path

from PIL import Image
from test_control import FakeDock

from streamdock.control import Config, KeyConfig, Page, Runner
from streamdock.mirror import LiveMirror, default_live_dir
from streamdock.sets import create_set, resolve_active, write_current


def test_show_writes_png_atomically(tmp_path):
    m = LiveMirror(tmp_path)
    m.show(5, Image.new("RGB", (128, 128), (1, 2, 3)))
    assert (tmp_path / "slot-05.png").exists()
    assert not list(tmp_path.glob("*.tmp"))


def test_fill_and_clear(tmp_path):
    m = LiveMirror(tmp_path)
    m.fill(16, (255, 255, 255), 128)
    assert Image.open(tmp_path / "slot-16.png").getpixel((0, 0)) == (255, 255, 255)
    m.clear(16)
    assert not (tmp_path / "slot-16.png").exists()


def test_clear_all_removes_every_slot_but_not_state(tmp_path):
    m = LiveMirror(tmp_path)
    m.show(1, Image.new("RGB", (8, 8)))
    m.show(18, Image.new("RGB", (8, 8)))
    m.state(connected=True)
    m.clear_all()
    assert not list(tmp_path.glob("slot-*.png"))
    assert (tmp_path / "state.json").exists()


def test_state_merges(tmp_path):
    m = LiveMirror(tmp_path)
    m.state(connected=True, set="a")
    m.state(asleep=True)
    s = json.loads((tmp_path / "state.json").read_text())
    assert s["connected"] and s["asleep"] and s["set"] == "a" and s["updated"] > 0


def test_default_dir_without_xdg(monkeypatch):
    monkeypatch.delenv("XDG_RUNTIME_DIR", raising=False)
    assert default_live_dir() == Path(f"/run/user/{os.getuid()}/streamdock/live")


def test_default_dir_uses_xdg(monkeypatch, tmp_path):
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path))
    assert default_live_dir() == tmp_path / "streamdock" / "live"


def test_unwritable_dir_does_not_raise(tmp_path):
    ro = tmp_path / "ro"
    ro.mkdir()
    ro.chmod(0o500)
    try:
        m = LiveMirror(ro / "live")
        m.show(1, Image.new("RGB", (8, 8)))
        m.fill(1, (1, 1, 1), 8)
        m.state(connected=True)
        m.clear_all()
    finally:
        ro.chmod(0o700)


def _one_key_runner(tmp_path):
    cfg = Config(pages=[Page(keys=[KeyConfig(position=0, label="A")])])
    mirror = LiveMirror(tmp_path)
    return Runner(cfg, mirror=mirror), FakeDock()


def test_runner_mirrors_render_and_flash(tmp_path):
    r, dock = _one_key_runner(tmp_path)
    r.render_all(dock)
    slot1 = tmp_path / "slot-01.png"
    assert slot1.exists()
    assert Image.open(slot1).getpixel((0, 0)) != (255, 255, 255)
    r._fill(dock, 0, (255, 255, 255))                  # press flash
    assert ("set_position_color", 0, (255, 255, 255)) in dock.calls
    assert Image.open(slot1).getpixel((0, 0)) == (255, 255, 255)
    assert Image.open(slot1).size == (128, 128)
    r._show(dock, 0, r._rendered[0])                   # release restore
    assert Image.open(slot1).getpixel((0, 0)) != (255, 255, 255)


def test_render_all_clears_mirror_first(tmp_path):
    r, dock = _one_key_runner(tmp_path)
    r.mirror.show(9, Image.new("RGB", (8, 8)))
    r.render_all(dock, full=True)
    assert not (tmp_path / "slot-09.png").exists()


def test_runner_writes_sets_state(tmp_path):
    root = tmp_path / "root"
    folder = create_set(root, "My Set", None)
    write_current(root, folder)
    live = tmp_path / "live"
    r = Runner(resolve_active(root).config, sets_root=root, mirror=LiveMirror(live))
    r._write_state(connected=True, firmware="v1")
    s = json.loads((live / "state.json").read_text())
    assert s["set"] == folder and s["set_name"] == "My Set"
    assert s["page"] == r.cfg.pages[0].name
    assert s["connected"] is True and s["firmware"] == "v1"
    assert s["asleep"] is False and s["error"] is None and s["warning"] is None


def test_single_file_state_has_null_set(tmp_path):
    r, _ = _one_key_runner(tmp_path)
    r._write_state(connected=False)
    s = json.loads((tmp_path / "state.json").read_text())
    assert s["set"] is None and s["set_name"] is None and s["connected"] is False


def test_reload_error_lands_in_state(tmp_path):
    root = tmp_path / "root"
    folder = create_set(root, "A", None)
    write_current(root, folder)
    live = tmp_path / "live"
    r = Runner(resolve_active(root).config, sets_root=root, mirror=LiveMirror(live))
    (root / "sets" / folder / "set.yaml").write_text("pages: [unclosed")
    r._maybe_reload_config(FakeDock(), now=1e9, asleep=True)
    s = json.loads((live / "state.json").read_text())
    assert s["error"] and "set.yaml" in s["error"]


def test_runner_survives_broken_mirror(tmp_path):
    blocker = tmp_path / "file"
    blocker.write_text("x")
    cfg = Config(pages=[Page(keys=[KeyConfig(position=0, label="A")])])
    r = Runner(cfg, mirror=LiveMirror(blocker / "live"))
    dock = FakeDock()
    r.render_all(dock)
    r._write_state(connected=True)
    assert 0 in r._rendered
