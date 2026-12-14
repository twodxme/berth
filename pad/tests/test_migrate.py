import re
from pathlib import Path

import pytest
import yaml
from PIL import Image

from streamdock.sets import (
    PadSettings,
    SetError,
    dump_set,
    load_pad,
    migrate_toml,
    read_current,
)

FIXTURES = Path(__file__).parent / "fixtures"


def test_migrate_tims_layout(tmp_path):
    src = FIXTURES / "n1.toml"
    before = src.read_bytes()
    f = migrate_toml(src, tmp_path)
    assert f == "default" and read_current(tmp_path) == "default"
    d = dump_set(tmp_path, f)
    keys = {k["position"]: k for k in d["pages"][0]["keys"]}
    assert len(keys) == 18 and keys[14]["icon"] == "lock" and keys[15]["color"] == "muted"
    assert {c["name"] for c in d["controls"]} == {
        "knob_cw", "knob_ccw", "knob_press", "circle_1", "circle_2"}
    assert next(c for c in d["controls"] if c["name"] == "knob_ccw")["command"] == \
        "omarchy-audio-output-volume raise"
    assert load_pad(tmp_path) == PadSettings(
        brightness=100, style="slate", keepalive_seconds=2.0, clear_on_exit=True)
    assert d["settings"]["name"] == "Default"
    assert src.read_bytes() == before


def test_migrate_refuses_existing(tmp_path):
    migrate_toml(FIXTURES / "n1.toml", tmp_path)
    with pytest.raises(SetError):
        migrate_toml(FIXTURES / "n1.toml", tmp_path)


def test_migrate_keeps_existing_pad_yaml(tmp_path):
    (tmp_path / "pad.yaml").write_text("brightness: 7\n")
    migrate_toml(FIXTURES / "n1.toml", tmp_path)
    assert load_pad(tmp_path).brightness == 7


def test_migrate_missing_image_leaves_nothing(tmp_path):
    toml = tmp_path / "old.toml"
    toml.write_text('[[keys]]\nposition = 0\nimage = "nope.jpg"\n')
    root = tmp_path / "root"
    with pytest.raises(SetError):
        migrate_toml(toml, root)
    assert not (root / "sets").exists() or not list((root / "sets").iterdir())
    assert read_current(root) is None


def test_migrate_copies_images(tmp_path):
    src_dir = tmp_path / "old"
    src_dir.mkdir()
    jpg = src_dir / "pic.jpg"
    Image.new("RGB", (200, 200), (200, 30, 30)).save(jpg, "JPEG")
    jpg_before = jpg.read_bytes()
    toml = src_dir / "old.toml"
    toml.write_text('[[keys]]\nposition = 0\nimage = "pic.jpg"\n')
    root = tmp_path / "root"
    f = migrate_toml(toml, root, name="Mine")
    assert f == "mine"
    d = dump_set(root, f)
    rel = d["pages"][0]["keys"][0]["image"]
    assert re.fullmatch(r"images/[0-9a-f]{16}\.png", rel)
    out = root / "sets" / f / rel
    assert out.is_file()
    with Image.open(out) as im:
        assert im.format == "PNG" and im.width >= 128 and im.height >= 128
    assert jpg.read_bytes() == jpg_before
    assert yaml.safe_load((root / "sets" / f / "set.yaml").read_text())["settings"]["name"] == "Mine"


def test_migrate_command_json(tmp_path):
    import json

    from typer.testing import CliRunner

    from streamdock.cli import app

    runner = CliRunner()
    args = ["migrate", str(FIXTURES / "n1.toml"), "--root", str(tmp_path), "--json"]
    r = runner.invoke(app, args)
    assert r.exit_code == 0 and json.loads(r.output) == {"folder": "default"}
    r = runner.invoke(app, args)
    assert r.exit_code == 1 and "error" in json.loads(r.output)


def test_migrate_failed_image_write_removes_half_made_folder(tmp_path, monkeypatch):
    src = tmp_path / "in" / "l.toml"
    src.parent.mkdir()
    Image.new("RGB", (8, 8), "red").save(src.parent / "a.png")
    src.write_text('[[keys]]\nposition=0\nimage="a.png"\n')
    real = Path.write_bytes

    def fail(self, data):
        if self.suffix == ".png" and "sets" in self.parts:
            raise OSError("disk full")
        return real(self, data)
    monkeypatch.setattr(Path, "write_bytes", fail)
    root = tmp_path / "root"
    with pytest.raises(OSError):
        migrate_toml(src, root)
    assert not (root / "sets" / "default").exists()


def test_migrate_command_is_registered():
    from typer.testing import CliRunner

    from streamdock.cli import app
    r = CliRunner().invoke(app, ["migrate", "--help"])
    assert r.exit_code == 0 and "TOML" in r.output
