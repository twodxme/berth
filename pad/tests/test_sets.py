import logging
import os
import time

import pytest

from streamdock.sets import (
    MachineRef,
    PadSettings,
    SetError,
    create_set,
    delete_set,
    dump_set,
    folder_name,
    list_sets,
    load_pad,
    parse_machines,
    read_current,
    rename_set,
    resolve_active,
    save_pad,
    watched_files,
    write_current,
    write_set,
)


def test_folder_name_is_safe_and_unique():
    assert folder_name("Daily Work", set()) == "daily-work"
    assert folder_name("../etc/passwd", set()) == "etc-passwd"
    assert folder_name("🎮", set()) == "set"
    assert folder_name("Daily Work", {"daily-work"}) == "daily-work-2"


def test_display_name_round_trips(tmp_path):
    f = create_set(tmp_path, "Stream / Night ✨", None)
    assert [s.name for s in list_sets(tmp_path)] == ["Stream / Night ✨"]
    assert dump_set(tmp_path, f)["settings"]["name"] == "Stream / Night ✨"


def test_missing_current_falls_back_alphabetically(tmp_path):
    create_set(tmp_path, "Zeta", None)
    create_set(tmp_path, "Alpha", None)
    write_current(tmp_path, "gone")
    a = resolve_active(tmp_path)
    assert a.folder == "alpha" and "gone" in a.warning


def test_pad_settings_apply_to_active(tmp_path):
    create_set(tmp_path, "A", None)
    write_current(tmp_path, "a")
    save_pad(tmp_path, PadSettings(brightness=40, style="neon"))
    cfg = resolve_active(tmp_path).config
    assert (cfg.brightness, cfg.style, cfg.base_dir) == (40, "neon", tmp_path / "sets" / "a")


def test_rename_updates_set_actions_everywhere(tmp_path):
    a = create_set(tmp_path, "A", None)
    b = create_set(tmp_path, "B", None)
    data = dump_set(tmp_path, a)
    data["pages"][0]["keys"] = [{"position": 0, "action": "set:b"}]
    write_set(tmp_path, a, data)
    write_current(tmp_path, b)
    nb = rename_set(tmp_path, b, "Bee")
    assert nb == "bee"
    assert dump_set(tmp_path, a)["pages"][0]["keys"][0]["action"] == "set:bee"
    assert read_current(tmp_path) == "bee"


def test_delete_refuses_live_set(tmp_path):
    a = create_set(tmp_path, "A", None)
    write_current(tmp_path, a)
    with pytest.raises(SetError):
        delete_set(tmp_path, a)


def test_write_set_prunes_unused_images(tmp_path):
    a = create_set(tmp_path, "A", None)
    img = tmp_path / "sets" / a / "images" / "old.png"
    img.parent.mkdir(exist_ok=True)
    img.write_bytes(b"x")
    write_set(tmp_path, a, {"settings": {"name": "A"}, "pages": [{"name": "main", "keys": []}]})
    assert not img.exists()


def test_write_set_keeps_referenced_images_and_every_page(tmp_path):
    a = create_set(tmp_path, "A", None)
    imgs = tmp_path / "sets" / a / "images"
    imgs.mkdir(exist_ok=True)
    (imgs / "keep.png").write_bytes(b"x")
    (imgs / "drop.png").write_bytes(b"x")
    write_set(tmp_path, a, {"settings": {"name": "A", "brightness": 5},
                            "pages": [{"name": "one", "keys": [{"position": 0, "image": "images/keep.png"}]},
                                      {"name": "two", "keys": []}]})
    d = dump_set(tmp_path, a)
    assert d["settings"] == {"name": "A"} and [p["name"] for p in d["pages"]] == ["one", "two"]
    assert (imgs / "keep.png").exists() and not (imgs / "drop.png").exists()


def test_write_set_keeps_images_used_on_later_pages(tmp_path):
    a = create_set(tmp_path, "A", None)
    imgs = tmp_path / "sets" / a / "images"
    imgs.mkdir(exist_ok=True)
    (imgs / "page2.png").write_bytes(b"x")
    write_set(tmp_path, a, {"settings": {"name": "A"},
                            "pages": [{"name": "one", "keys": []},
                                      {"name": "two", "keys": [{"position": 0, "image": "images/page2.png"}]}]})
    assert (imgs / "page2.png").exists()


def test_write_set_rejects_invalid_data_without_touching_file(tmp_path):
    a = create_set(tmp_path, "A", None)
    before = (tmp_path / "sets" / a / "set.yaml").read_text()
    with pytest.raises(SetError):
        write_set(tmp_path, a, {"settings": {"name": "A"}, "pages": [{"keys": [{"label": "x"}]}]})
    assert (tmp_path / "sets" / a / "set.yaml").read_text() == before


def test_duplicate_and_create_from(tmp_path):
    from streamdock.sets import duplicate_set
    a = create_set(tmp_path, "A", None)
    d = dump_set(tmp_path, a)
    d["pages"][0]["keys"] = [{"position": 1, "label": "hi", "color": "blue"}]
    write_set(tmp_path, a, d)
    b = duplicate_set(tmp_path, a, "A copy")
    assert b == "a-copy"
    assert dump_set(tmp_path, b)["pages"][0]["keys"] == [{"position": 1, "label": "hi", "color": "blue"}]
    assert dump_set(tmp_path, b)["settings"]["name"] == "A copy"
    assert create_set(tmp_path, "A", None) == "a-2"


def test_resolve_active_without_sets_raises(tmp_path):
    with pytest.raises(SetError):
        resolve_active(tmp_path)


def test_load_pad_defaults_and_live_flag(tmp_path):
    from streamdock.sets import load_pad
    assert load_pad(tmp_path) == PadSettings()
    a = create_set(tmp_path, "A", None)
    create_set(tmp_path, "b", None)
    write_current(tmp_path, a)
    assert [(s.folder, s.live) for s in list_sets(tmp_path)] == [("a", True), ("b", False)]


def test_absent_current_warns_and_is_not_written(tmp_path):
    create_set(tmp_path, "Zeta", None)
    create_set(tmp_path, "Alpha", None)
    a = resolve_active(tmp_path)
    assert a.folder == "alpha" and "no live set" in a.warning
    assert read_current(tmp_path) is None


def test_rename_reports_unreadable_sets_but_completes(tmp_path):
    a = create_set(tmp_path, "A", None)
    b = create_set(tmp_path, "B", None)
    c = create_set(tmp_path, "C", None)
    broken = create_set(tmp_path, "Broken", None)
    data = dump_set(tmp_path, a)
    data["pages"][0]["keys"] = [{"position": 0, "action": "set:b"}]
    write_set(tmp_path, a, data)
    (tmp_path / "sets" / broken / "set.yaml").write_text("pages: [unclosed")
    c_before = (tmp_path / "sets" / c / "set.yaml").read_bytes()
    with pytest.raises(SetError, match="broken"):
        rename_set(tmp_path, b, "Bee")
    assert (tmp_path / "sets" / "bee").is_dir() and not (tmp_path / "sets" / b).exists()
    assert dump_set(tmp_path, a)["pages"][0]["keys"][0]["action"] == "set:bee"
    assert (tmp_path / "sets" / c / "set.yaml").read_bytes() == c_before


def test_watched_files(tmp_path):
    assert watched_files(tmp_path, "a") == [tmp_path / "pad.yaml", tmp_path / "current",
                                            tmp_path / "sets" / "a" / "set.yaml"]


def test_folder_name_rejects_trailing_newline(tmp_path):
    from streamdock.sets import _set_dir
    create_set(tmp_path, "A", None)
    with pytest.raises(SetError, match="invalid"):
        _set_dir(tmp_path, "a\n")


def test_rename_live_set_updates_current_before_rewriting_other_sets(tmp_path, monkeypatch):
    import streamdock.sets as sets_mod
    a = create_set(tmp_path, "A", None)
    create_set(tmp_path, "B", None)
    write_current(tmp_path, a)
    seen = []
    real = sets_mod._rewrite_set_actions

    def spy(root, old, new):
        seen.append(read_current(root))
        return real(root, old, new)
    monkeypatch.setattr(sets_mod, "_rewrite_set_actions", spy)
    new = rename_set(tmp_path, a, "Alpha")
    assert seen == [new] and read_current(tmp_path) == new


def test_write_set_prunes_unused_app_icons(tmp_path):
    a = create_set(tmp_path, "A", None)
    icons = tmp_path / "sets" / a / "icons"
    icons.mkdir()
    (icons / "Baldur's Gate 3.desktop.png").write_bytes(b"x")
    (icons / "firefox.desktop.png").write_bytes(b"x")
    (icons / "old.desktop.png").write_bytes(b"x")
    write_set(tmp_path, a, {"settings": {"name": "A"},
                            "pages": [{"name": "main", "keys": [
                                {"position": 0, "icon_image": "icons/Baldur's Gate 3.desktop.png"}]}],
                            "controls": [{"name": "knob_press",
                                          "icon_image": "icons/firefox.desktop.png"}]})
    assert (icons / "Baldur's Gate 3.desktop.png").exists()
    assert (icons / "firefox.desktop.png").exists()
    assert not (icons / "old.desktop.png").exists()
    write_set(tmp_path, a, {"settings": {"name": "A"}, "pages": [{"name": "main", "keys": []}]})
    assert list(icons.iterdir()) == []


# ---- folders -------------------------------------------------------------------
import json  # noqa: E402

from typer.testing import CliRunner  # noqa: E402

from streamdock.cli import app  # noqa: E402

FOLDER_SET = {
    "settings": {"name": "A"},
    "controls": [{"name": "knob_press", "label": "Mute", "action": "pad:dimmer"}],
    "pages": [
        {"name": "main", "keys": [{"position": 0, "label": "Home"},
                                  {"position": 1, "label": "Apps", "action": "folder:apps"},
                                  {"position": 2, "label": "Games", "action": "folder:games"}]},
        {"name": "apps", "keys": [{"position": 1, "label": "Term", "command": "alacritty"},
                                  {"position": 2, "label": "More", "action": "folder:games"}]},
        {"name": "games", "keys": [{"position": 3, "label": "Steam", "command": "steam"}]},
    ],
}


def test_cli_write_and_show_round_trip_main_and_two_folders(tmp_path):
    a = create_set(tmp_path, "A", None)
    cli = CliRunner()
    r = cli.invoke(app, ["sets", "write", a, "--root", str(tmp_path)],
                   input=json.dumps(FOLDER_SET))
    assert r.exit_code == 0, r.output
    r = cli.invoke(app, ["sets", "show", a, "--root", str(tmp_path), "--json"])
    assert r.exit_code == 0, r.output
    assert json.loads(r.stdout) == FOLDER_SET
    before = (tmp_path / "sets" / a / "set.yaml").read_bytes()
    write_set(tmp_path, a, dump_set(tmp_path, a))
    assert (tmp_path / "sets" / a / "set.yaml").read_bytes() == before


OLD_ONE_PAGE = """settings: {name: Old}
controls:
- {name: knob_ccw, command: omarchy-audio-output-volume down}
pages:
- name: main
  keys:
  - {position: 0, label: Hi, icon: play, color: blue, command: echo hi}
  - {position: 1, label: Next, action: 'page:next'}
"""


def test_old_one_page_set_round_trips_byte_identical(tmp_path):
    a = create_set(tmp_path, "Old", None)
    path = tmp_path / "sets" / a / "set.yaml"
    path.write_text(OLD_ONE_PAGE)
    write_set(tmp_path, a, dump_set(tmp_path, a))
    assert path.read_text() == OLD_ONE_PAGE
    fresh = create_set(tmp_path, "Fresh", None)
    path = tmp_path / "sets" / fresh / "set.yaml"
    before = path.read_bytes()
    write_set(tmp_path, fresh, dump_set(tmp_path, fresh))
    assert path.read_bytes() == before


def test_write_starter_set_makes_default_the_current_set(tmp_path):
    from streamdock.sets import write_starter_set
    folder = write_starter_set(tmp_path)
    assert folder == "default"
    assert read_current(tmp_path) == "default"
    assert [(s.folder, s.name, s.live) for s in list_sets(tmp_path)] == [
        ("default", "Default", True)]
    keys = {k["label"]: k for k in dump_set(tmp_path, "default")["pages"][0]["keys"]}
    assert list(keys) == ["Volume up", "Volume down", "Mute", "Play/pause", "Next",
                          "Clock", "Omarchy menu"]
    assert keys["Volume up"]["command"] == "omarchy-audio-output-volume raise"
    assert keys["Volume down"]["command"] == "omarchy-audio-output-volume lower"
    assert keys["Mute"]["command"] == "omarchy-audio-output-volume mute-toggle"
    assert keys["Play/pause"]["command"] == "omarchy-shell media playPause"
    assert keys["Next"]["command"] == "omarchy-shell media next"
    assert keys["Clock"]["live"] == "clock"
    assert keys["Omarchy menu"]["command"] == "omarchy-menu toggle"
    # drawn faces only: no picture files, positions are distinct
    assert not any("image" in k or "icon_image" in k for k in keys.values())
    assert len({k["position"] for k in keys.values()}) == len(keys)
    assert not (tmp_path / "sets" / "default" / "images").exists()
    resolve_active(tmp_path)          # and it loads


# ---- agent machines ------------------------------------------------------------------
def test_parse_machines_labels_tags_and_junk():
    got = parse_machines(["local", "box-a=a", "box-b", "box-a", "bad label", 7])
    assert got == [MachineRef("local", ""), MachineRef("box-a", "a"), MachineRef("box-b", "box-")]


def test_parse_machines_empty_means_local():
    assert parse_machines([]) == [MachineRef("local", "")]
    assert parse_machines(None) == [MachineRef("local", "")]
    assert parse_machines(["bad label", "=x"]) == [MachineRef("local", "")]


def test_parse_machines_local_never_has_a_tag():
    assert parse_machines(["local=L", "box-a="]) == [MachineRef("local", ""),
                                                     MachineRef("box-a", "box-")]


def test_load_pad_reads_agent_machines(tmp_path):
    (tmp_path / "pad.yaml").write_text("agent_machines: [local, box-a=a]\n")
    assert load_pad(tmp_path).agent_machines == [MachineRef("local", ""), MachineRef("box-a", "a")]


def test_pad_settings_default_machines_is_local_only(tmp_path):
    assert PadSettings().agent_machines == [MachineRef("local", "")]
    assert load_pad(tmp_path).agent_machines == [MachineRef("local", "")]


def test_save_pad_keeps_agent_machines(tmp_path):
    pad = PadSettings(agent_machines=parse_machines(["local", "box-a=a", "box-b"]))
    save_pad(tmp_path, pad)
    text = (tmp_path / "pad.yaml").read_text()
    assert "box-a=a" in text and "- box-b\n" in text
    assert load_pad(tmp_path).agent_machines == pad.agent_machines


def test_save_pad_leaves_default_machines_out(tmp_path):
    save_pad(tmp_path, PadSettings())
    assert "agent_machines" not in (tmp_path / "pad.yaml").read_text()


def test_write_set_prunes_unused_animations_and_keeps_used_ones(tmp_path):
    a = create_set(tmp_path, "A", None)
    anims = tmp_path / "sets" / a / "animations"
    anims.mkdir()
    (anims / "abc123.gif").write_bytes(b"x")
    (anims / "def456.mp4").write_bytes(b"x")
    (anims / "0a0a0a.webm").write_bytes(b"x")
    hour_ago = time.time() - 3700
    for f in anims.iterdir():
        os.utime(f, (hour_ago, hour_ago))       # older than the import grace
    write_set(tmp_path, a, {"settings": {"name": "A"},
                            "pages": [{"name": "main", "keys": [
                                {"position": 0, "animation": "animations/abc123.gif"}]},
                                      {"name": "f", "keys": [
                                {"position": 2, "animation": "animations/0a0a0a.webm"}]}]})
    assert (anims / "abc123.gif").exists() and (anims / "0a0a0a.webm").exists()
    assert not (anims / "def456.mp4").exists()


def test_write_set_leaves_a_fresh_import_in_flight_alone(tmp_path):
    """Berth copies into animations/.import-XXXXXX and renames it when done; a
    save in between must not delete it. A leftover older than an hour goes."""
    import os
    import time
    a = create_set(tmp_path, "A", None)
    anims = tmp_path / "sets" / a / "animations"
    anims.mkdir()
    (anims / ".import-new123").write_bytes(b"x")
    old = anims / ".import-old456"
    old.write_bytes(b"x")
    hour_ago = time.time() - 3700
    os.utime(old, (hour_ago, hour_ago))
    write_set(tmp_path, a, {"settings": {"name": "A"}, "pages": [{"name": "main", "keys": []}]})
    assert (anims / ".import-new123").exists()
    assert not old.exists()


def test_write_set_leaves_a_fresh_unused_animation_alone(tmp_path):
    """Any file in animations/ younger than the import grace stays, hidden or
    not: a save racing a just-finished import must not delete it. Older unused
    ones go; images/ keep pruning at once."""
    a = create_set(tmp_path, "A", None)
    d = tmp_path / "sets" / a
    (d / "animations").mkdir()
    (d / "images").mkdir()
    fresh = d / "animations" / "fresh01.gif"
    fresh.write_bytes(b"x")
    stale = d / "animations" / "stale02.gif"
    stale.write_bytes(b"x")
    hour_ago = time.time() - 3700
    os.utime(stale, (hour_ago, hour_ago))
    picture = d / "images" / "fresh03.png"
    picture.write_bytes(b"x")
    write_set(tmp_path, a, {"settings": {"name": "A"}, "pages": [{"name": "main", "keys": []}]})
    assert fresh.exists()
    assert not stale.exists()
    assert not picture.exists()


def test_save_pad_leaves_the_default_animation_fps_out(tmp_path):
    save_pad(tmp_path, PadSettings())
    assert "animation_fps" not in (tmp_path / "pad.yaml").read_text()
    save_pad(tmp_path, PadSettings(animation_fps=12))
    assert "animation_fps: 12" in (tmp_path / "pad.yaml").read_text()
    assert load_pad(tmp_path).animation_fps == 12


def test_a_machine_label_starting_with_a_dash_is_skipped_with_a_warning(tmp_path, caplog):
    caplog.set_level(logging.WARNING, logger="streamdock.sets")
    assert parse_machines(["local", "-x", "box-a"]) == [MachineRef("local", ""),
                                                        MachineRef("box-a", "box-")]
    assert parse_machines(["-oProxyCommand=a"]) == [MachineRef("local", "")]
    warned = [r.getMessage() for r in caplog.records if r.levelno == logging.WARNING]
    assert any("'-x'" in m and "may not start with '-'" in m for m in warned)
    assert any("'-oProxyCommand'" in m for m in warned)
    # the rest of pad.yaml still counts
    (tmp_path / "pad.yaml").write_text("brightness: 40\naway_off: true\n"
                                       "agent_machines: [local, -x]\n")
    pad = load_pad(tmp_path)
    assert pad.brightness == 40 and pad.away_off is True
    assert pad.agent_machines == [MachineRef("local", "")]
