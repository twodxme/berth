import json
import os
import stat

from PIL import Image
from typer.testing import CliRunner

from streamdock.cli import app
from streamdock.control import KeyConfig, key_image
from streamdock.render import DEFAULT_STYLE
from streamdock.sets import PadSettings, load_pad, save_pad

runner = CliRunner()


def test_render_key_writes_png(tmp_path):
    out = tmp_path / "k.png"
    r = runner.invoke(app, ["render-key", "--json", '{"position":0,"icon":"lock","color":"blue"}',
                            "--out", str(out), "--style", "slate"])
    assert r.exit_code == 0 and Image.open(out).size == (128, 128)


def test_render_key_missing_image_is_blank_not_crash(tmp_path):
    out = tmp_path / "k.png"
    r = runner.invoke(app, ["render-key", "--json", '{"position":0,"image":"nope.png"}',
                            "--out", str(out), "--sets", str(tmp_path)])
    assert r.exit_code == 0 and Image.open(out).getextrema()[3] == (0, 0)


def test_render_key_bad_json_exits_1(tmp_path):
    r = runner.invoke(app, ["render-key", "--json", "{nope", "--out", str(tmp_path / "k.png"),
                            "--sets", str(tmp_path)])
    assert r.exit_code == 1 and not (tmp_path / "k.png").exists()


def test_render_key_set_resolves_image_in_set_folder(tmp_path):
    img_dir = tmp_path / "sets" / "daily" / "images"
    img_dir.mkdir(parents=True)
    Image.new("RGB", (32, 32), (255, 0, 0)).save(img_dir / "a.png")
    out = tmp_path / "k.png"
    r = runner.invoke(app, ["render-key", "--json", '{"position":0,"image":"images/a.png"}',
                            "--out", str(out), "--sets", str(tmp_path), "--set", "daily"])
    assert r.exit_code == 0
    assert Image.open(out).convert("RGBA").getpixel((64, 64)) == (255, 0, 0, 255)


def test_render_key_uses_pad_style_and_rejects_bad_style(tmp_path):
    out = tmp_path / "k.png"
    args = ["render-key", "--json", '{"position":0,"icon":"lock"}', "--out", str(out)]
    r = runner.invoke(app, [*args, "--style", "nonsense"])
    assert r.exit_code == 1
    (tmp_path / "pad.yaml").write_text("style: slate\n")
    assert runner.invoke(app, [*args, "--sets", str(tmp_path)]).exit_code == 0


def test_key_image_unreadable_file_returns_none(tmp_path):
    (tmp_path / "bad.png").write_bytes(b"not a png")
    assert key_image(KeyConfig(position=0, image="bad.png"), tmp_path, "slate") is None


def test_sets_create_list_activate_json(tmp_path):
    root = ["--root", str(tmp_path), "--json"]
    f = json.loads(runner.invoke(app, ["sets", "create", "Daily", *root]).stdout)["folder"]
    runner.invoke(app, ["sets", "activate", f, *root])
    assert json.loads(runner.invoke(app, ["sets", "list", *root]).stdout) == \
        [{"folder": "daily", "name": "Daily", "live": True}]


def test_sets_write_rejects_bad_set(tmp_path):
    f = json.loads(runner.invoke(app, ["sets", "create", "A", "--root", str(tmp_path),
                                       "--json"]).stdout)["folder"]
    r = runner.invoke(app, ["sets", "write", f, "--root", str(tmp_path), "--json"],
                      input='{"pages": 5}')
    assert r.exit_code == 1 and "error" in json.loads(r.stdout)


def test_sets_show_write_roundtrip_and_errors(tmp_path):
    root = ["--root", str(tmp_path), "--json"]
    f = json.loads(runner.invoke(app, ["sets", "create", "A", *root]).stdout)["folder"]
    data = json.loads(runner.invoke(app, ["sets", "show", f, *root]).stdout)
    assert data["settings"]["name"] == "A"
    data["pages"][0]["keys"] = [{"position": 0, "label": "Hi"}]
    r = runner.invoke(app, ["sets", "write", f, *root], input=json.dumps(data))
    assert r.exit_code == 0
    again = json.loads(runner.invoke(app, ["sets", "show", f, *root]).stdout)
    assert again["pages"][0]["keys"][0]["label"] == "Hi"
    r = runner.invoke(app, ["sets", "show", "missing", *root])
    assert r.exit_code == 1 and "error" in json.loads(r.stdout)


def test_sets_duplicate_delete_and_live_refusal(tmp_path):
    root = ["--root", str(tmp_path), "--json"]
    a = json.loads(runner.invoke(app, ["sets", "create", "A", *root]).stdout)["folder"]
    b = json.loads(runner.invoke(app, ["sets", "duplicate", a, "B", *root]).stdout)["folder"]
    assert b == "b"
    runner.invoke(app, ["sets", "activate", a, *root])
    r = runner.invoke(app, ["sets", "delete", a, *root])
    assert r.exit_code == 1 and "error" in json.loads(r.stdout)
    assert runner.invoke(app, ["sets", "delete", b, *root]).exit_code == 0


def test_sets_error_plain_text_without_json(tmp_path):
    r = runner.invoke(app, ["sets", "show", "missing", "--root", str(tmp_path)])
    assert r.exit_code == 1 and r.stdout == ""


def test_sets_rename_partial_error_reports_new_folder(tmp_path):
    root = ["--root", str(tmp_path), "--json"]
    a = json.loads(runner.invoke(app, ["sets", "create", "A", *root]).stdout)["folder"]
    b = json.loads(runner.invoke(app, ["sets", "create", "B", *root]).stdout)["folder"]
    (tmp_path / "sets" / b / "set.yaml").write_text("{: not yaml")
    r = runner.invoke(app, ["sets", "rename", a, "Renamed", *root])
    out = json.loads(r.stdout)
    assert r.exit_code == 1 and "error" in out and out["folder"] == "renamed"
    assert (tmp_path / "sets" / "renamed").is_dir()


def test_sets_rename_ok(tmp_path):
    root = ["--root", str(tmp_path), "--json"]
    a = json.loads(runner.invoke(app, ["sets", "create", "A", *root]).stdout)["folder"]
    r = runner.invoke(app, ["sets", "rename", a, "Zed", *root])
    assert r.exit_code == 0 and json.loads(r.stdout) == {"folder": "zed"}


def test_sets_pad_show_and_update(tmp_path):
    root = ["--root", str(tmp_path), "--json"]
    r = runner.invoke(app, ["sets", "pad", *root])
    assert json.loads(r.stdout) == {"brightness": 80, "style": DEFAULT_STYLE,
                                    "keepalive_seconds": 2.0, "clear_on_exit": True,
                                    "away_off": False, "night_dim": False,
                                    "night_brightness": 25, "app_rules": [],
                                    "agent_machines": ["local"], "animation_fps": 8,
                                    "agent_ignore": [], "knob_reverse": False}
    r = runner.invoke(app, ["sets", "pad", "--knob-reverse", *root])
    assert r.exit_code == 0 and json.loads(r.stdout)["knob_reverse"] is True
    assert "knob_reverse: true" in (tmp_path / "pad.yaml").read_text()
    r = runner.invoke(app, ["sets", "pad", "--brightness", "150", "--style", "slate", *root])
    assert r.exit_code == 0
    assert json.loads(r.stdout)["brightness"] == 100 and json.loads(r.stdout)["style"] == "slate"
    saved = json.loads(runner.invoke(app, ["sets", "pad", *root]).stdout)
    assert saved["brightness"] == 100 and saved["style"] == "slate"
    r = runner.invoke(app, ["sets", "pad", "--style", "bogus", *root])
    assert r.exit_code == 1 and "error" in json.loads(r.stdout)


def test_sets_pad_clear_on_exit(tmp_path):
    root = ["--root", str(tmp_path), "--json"]
    runner.invoke(app, ["sets", "pad", "--brightness", "55", "--style", "slate", *root])
    r = runner.invoke(app, ["sets", "pad", "--no-clear-on-exit", *root])
    assert r.exit_code == 0
    out = json.loads(r.stdout)
    assert out["clear_on_exit"] is False and out["brightness"] == 55 and out["style"] == "slate"
    assert "clear_on_exit: false" in (tmp_path / "pad.yaml").read_text()
    out = json.loads(runner.invoke(app, ["sets", "pad", "--clear-on-exit", *root]).stdout)
    assert out["clear_on_exit"] is True and out["brightness"] == 55 and out["style"] == "slate"


def test_sets_write_activate_delete_print_ok_json(tmp_path):
    root = ["--root", str(tmp_path), "--json"]
    a = json.loads(runner.invoke(app, ["sets", "create", "A", *root]).stdout)["folder"]
    b = json.loads(runner.invoke(app, ["sets", "create", "B", *root]).stdout)["folder"]
    data = runner.invoke(app, ["sets", "show", a, *root]).stdout
    for args, inp in ((["write", a], data), (["activate", a], None), (["delete", b], None)):
        r = runner.invoke(app, ["sets", *args, *root], input=inp)
        assert r.exit_code == 0 and json.loads(r.stdout) == {"ok": True}


def _pad(root, *args):
    return runner.invoke(app, ["sets", "pad", *args, "--root", str(root), "--json"])


def test_pad_new_keys_default(tmp_path):
    out = json.loads(_pad(tmp_path).stdout)
    assert out["away_off"] is False and out["night_dim"] is False
    assert out["night_brightness"] == 25 and out["app_rules"] == []


def test_pad_new_flags_roundtrip(tmp_path):
    _pad(tmp_path, "--brightness", "55", "--style", "slate")
    r = _pad(tmp_path, "--away-off", "--night-dim", "--night-brightness", "30")
    assert r.exit_code == 0
    for out in (json.loads(r.stdout), json.loads(_pad(tmp_path).stdout)):
        assert out["away_off"] is True and out["night_dim"] is True
        assert out["night_brightness"] == 30
        assert out["brightness"] == 55 and out["style"] == "slate"
    text = (tmp_path / "pad.yaml").read_text()
    assert "away_off: true" in text and "night_brightness: 30" in text
    out = json.loads(_pad(tmp_path, "--no-away-off", "--no-night-dim").stdout)
    assert out["away_off"] is False and out["night_dim"] is False and out["night_brightness"] == 30


def test_pad_night_brightness_range(tmp_path):
    _pad(tmp_path, "--brightness", "40")
    before = (tmp_path / "pad.yaml").read_text()
    r = _pad(tmp_path, "--night-brightness", "101", "--away-off")
    assert r.exit_code != 0 and "error" in json.loads(r.stdout)
    r = _pad(tmp_path, "--night-brightness", "-1")
    assert r.exit_code != 0
    assert (tmp_path / "pad.yaml").read_text() == before


def test_save_pad_keeps_rules_and_lines(tmp_path):
    save_pad(tmp_path, PadSettings(brightness=60, app_rules=[{"app": "code", "set": "work"}]))
    lines = (tmp_path / "pad.yaml").read_text().splitlines()
    assert "brightness: 60" in lines and any(line.startswith("style: ") for line in lines)
    assert [line.split(":")[0] for line in lines if not line.startswith((" ", "-"))] == [
        "brightness", "style", "keepalive_seconds", "clear_on_exit", "away_off",
        "night_dim", "night_brightness", "app_rules"]
    assert load_pad(tmp_path).app_rules == [{"app": "code", "set": "work"}]


def test_load_pad_drops_invalid_rules_and_values(tmp_path):
    (tmp_path / "pad.yaml").write_text(
        "away_off: maybe\nnight_brightness: 500\n"
        "app_rules:\n- {app: Code, set: work}\n- {app: '', set: work}\n"
        "- {app: x, set: Bad Name}\n- nope\n- {app: code, set: other}\n")
    pad = load_pad(tmp_path)
    assert pad.app_rules == [{"app": "code", "set": "work"}]
    assert pad.away_off is False and pad.night_brightness == 25


def test_rules_add_replace_remove(tmp_path):
    root = ["--root", str(tmp_path), "--json"]
    for name in ("Work", "Default"):
        runner.invoke(app, ["sets", "create", name, *root])

    def rules(*args):
        return runner.invoke(app, ["sets", "rules", *args, *root])

    assert json.loads(rules("--add", "Code", "--to", "work").stdout) == [
        {"app": "code", "set": "work"}]
    assert json.loads(rules("--add", "code", "--to", "default").stdout) == [
        {"app": "code", "set": "default"}]
    assert json.loads(rules().stdout) == [{"app": "code", "set": "default"}]
    assert json.loads(rules("--remove", "code").stdout) == []
    before = (tmp_path / "pad.yaml").read_text()
    r = rules("--add", "code", "--to", "nosuch")
    assert r.exit_code != 0 and "error" in json.loads(r.stdout)
    assert rules("--add", "code").exit_code != 0
    assert (tmp_path / "pad.yaml").read_text() == before


def _stub_hyprctl(directory, body):
    directory.mkdir()
    path = directory / "hyprctl"
    path.write_text("#!/bin/sh\n" + body)
    path.chmod(path.stat().st_mode | stat.S_IEXEC)


def test_apps_lists_classes(tmp_path, monkeypatch):
    clients = json.dumps([{"class": c} for c in ["code", "firefox", "code", ""]])
    _stub_hyprctl(tmp_path / "ok", f"echo '{clients}'\n")
    monkeypatch.setenv("PATH", f"{tmp_path / 'ok'}{os.pathsep}{os.environ['PATH']}")
    r = runner.invoke(app, ["sets", "apps", "--json"])
    assert r.exit_code == 0 and json.loads(r.stdout) == ["code", "firefox"]
    _stub_hyprctl(tmp_path / "bad", "exit 1\n")
    monkeypatch.setenv("PATH", str(tmp_path / "bad"))
    assert json.loads(runner.invoke(app, ["sets", "apps", "--json"]).stdout) == []
    monkeypatch.setenv("PATH", str(tmp_path / "empty"))
    assert json.loads(runner.invoke(app, ["sets", "apps", "--json"]).stdout) == []


def test_sets_rename_moves_app_rules_to_new_folder(tmp_path):
    root = ["--root", str(tmp_path), "--json"]
    w = json.loads(runner.invoke(app, ["sets", "create", "Work", *root]).stdout)["folder"]
    assert runner.invoke(app, ["sets", "rules", "--add", "code", "--to", w, *root]).exit_code == 0
    r = runner.invoke(app, ["sets", "rename", w, "Work Stuff", *root])
    assert r.exit_code == 0 and json.loads(r.stdout) == {"folder": "work-stuff"}
    rules = json.loads(runner.invoke(app, ["sets", "rules", *root]).stdout)
    assert rules == [{"app": "code", "set": "work-stuff"}]


def test_sets_rename_reports_unwritable_pad_rules(tmp_path):
    root = ["--root", str(tmp_path), "--json"]
    w = json.loads(runner.invoke(app, ["sets", "create", "Work", *root]).stdout)["folder"]
    (tmp_path / "pad.yaml").write_text("{: not yaml")
    r = runner.invoke(app, ["sets", "rename", w, "Work Stuff", *root])
    out = json.loads(r.stdout)
    assert r.exit_code == 1 and "pad.yaml" in out["error"] and out["folder"] == "work-stuff"


def test_render_key_icon_image_option(tmp_path):
    pic = tmp_path / "a.png"
    Image.new("RGBA", (128, 128), (255, 0, 0, 255)).save(pic)
    out = tmp_path / "k.png"
    r = runner.invoke(app, ["render-key", "--json", '{"position":0,"label":"A"}', "--out", str(out),
                            "--sets", str(tmp_path), "--style", "slate", "--icon-image", str(pic)])
    assert r.exit_code == 0
    px = Image.open(out).convert("RGB").getpixel((64, 40))
    assert px[0] > 200 and px[1] < 60


def test_features_json_lists_what_this_service_can_do():
    r = runner.invoke(app, ["features", "--json"])
    assert r.exit_code == 0 and json.loads(r.stdout) == {"features": ["pad-actions", "toggles", "folders", "timer", "agents", "info", "hold", "agent-slots", "agent-machines", "agent-warnings", "toggle-file", "animation", "agent_ignore", "agents_peek", "agent_jump_by_title", "only_if_app", "toggle_dim", "app_rule_globs", "knob_reverse", "agents_answer"]}


def test_render_key_agent_machine_option(tmp_path):
    def render(*extra):
        out = tmp_path / f"k{len(extra)}.png"
        r = runner.invoke(app, ["render-key", "--json", '{"position":0}', "--out", str(out),
                                "--style", "slate", "--live", "agent", "--agent-slot", "2", *extra])
        assert r.exit_code == 0, r.output
        return Image.open(out).tobytes()
    assert render() != render("--agent-machine", "a")
