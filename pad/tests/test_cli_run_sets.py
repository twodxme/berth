"""`streamdock run --sets` startup must never leave the pad blank because of a bad edit.
Runner.run is replaced so nothing reaches the HID layer."""
import json
import signal
from pathlib import Path

import pytest
from typer.testing import CliRunner

from streamdock.cli import app
from streamdock.control import Runner
from streamdock.mirror import default_live_dir
from streamdock.sets import create_set, migrate_toml, write_current

FIXTURES = Path(__file__).parent / "fixtures"
cli = CliRunner()


@pytest.fixture
def started(monkeypatch):
    """Records the Runner built by `run`; run() itself is a no-op."""
    box = {}

    def fake_run(self):
        box["runner"] = self
        box["sigterm"] = signal.getsignal(signal.SIGTERM)
        self._write_state(connected=False)

    old = signal.getsignal(signal.SIGTERM)
    monkeypatch.setattr(Runner, "run", fake_run)
    # never enumerate real HID devices from a test
    monkeypatch.setattr("streamdock.cli.find_device", lambda: (0x5548, 0x1002))
    yield box
    signal.signal(signal.SIGTERM, old)


def _state(r):
    return json.loads((r.mirror.dir / "state.json").read_text())


def _invoke(root):
    return cli.invoke(app, ["run", "--sets", str(root)])


def test_run_sets_healthy_root(tmp_path, started):
    folder = migrate_toml(FIXTURES / "n1.toml", tmp_path)
    assert _invoke(tmp_path).exit_code == 0
    r = started["runner"]
    assert r.active_folder == folder and len(r.cfg.pages[0].keys) == 18
    assert _state(r)["error"] is None
    assert started["sigterm"] not in (signal.SIG_DFL, signal.SIG_IGN)


def test_run_sets_broken_live_set_falls_back(tmp_path, started):
    migrate_toml(FIXTURES / "n1.toml", tmp_path)
    other = create_set(tmp_path, "Other", None)
    (tmp_path / "sets" / "default" / "set.yaml").write_text("pages: [unclosed")
    assert _invoke(tmp_path).exit_code == 0
    r = started["runner"]
    assert r.active_folder == other
    assert "default" in r.last_warning and other in r.last_warning
    assert "default" in _state(r)["warning"]


def test_run_sets_no_set_loads_starts_empty_and_recovers(tmp_path, started):
    migrate_toml(FIXTURES / "n1.toml", tmp_path)
    path = tmp_path / "sets" / "default" / "set.yaml"
    good = path.read_text()
    path.write_text("pages: [unclosed")
    assert _invoke(tmp_path).exit_code == 0
    r = started["runner"]
    assert r.active_folder is None and r.cfg.pages == []
    assert "default" in _state(r)["error"]

    class Dock:
        profile = type("P", (), {"key_px": 128})
        def set_brightness(self, v): pass  # noqa: E704
        def clear_all(self): pass  # noqa: E704
        def set_position_image(self, *a): pass  # noqa: E704
        def has_screen(self, pos): return True  # noqa: E704

    path.write_text(good)
    r._maybe_reload_config(Dock(), now=1e9, asleep=True)
    assert r.active_folder == "default" and r.last_error is None


def test_run_sets_bad_pad_yaml_uses_defaults_and_records_error(tmp_path, started):
    migrate_toml(FIXTURES / "n1.toml", tmp_path)
    (tmp_path / "pad.yaml").write_text("brightness: [oops")
    assert _invoke(tmp_path).exit_code == 0
    r = started["runner"]
    assert r.cfg.brightness == 80 and r.active_folder == "default"
    assert "pad.yaml" in _state(r)["error"]


def test_run_sets_with_an_unusable_root_exits_1(tmp_path, started):
    blocker = tmp_path / "file"
    blocker.write_text("not a folder")
    res = _invoke(blocker)
    assert res.exit_code == 1 and "runner" not in started


def test_run_sets_without_a_value_uses_the_config_folder(tmp_path, started, monkeypatch):
    monkeypatch.setenv("HOME", str(tmp_path))
    res = cli.invoke(app, ["run", "--sets"])
    assert res.exit_code == 0
    assert started["runner"].active_folder == "default"
    assert (tmp_path / ".config" / "streamdock" / "sets" / "default" / "set.yaml").exists()


def test_run_sets_valid_current_untouched(tmp_path, started):
    a = create_set(tmp_path, "A", None)
    create_set(tmp_path, "B", None)
    write_current(tmp_path, a)
    _invoke(tmp_path)
    assert started["runner"].active_folder == a and started["runner"].last_warning is None


# ---- no wrapper: find the pad, start with a set ----

def _folders(root):
    return sorted(p.name for p in (root / "sets").iterdir()) if (root / "sets").exists() else []


def test_run_sets_on_empty_root_writes_the_starter_set(tmp_path, started, monkeypatch):
    monkeypatch.setattr("streamdock.cli.find_device", lambda: (0x5548, 0x1002))
    assert _invoke(tmp_path).exit_code == 0
    out = cli.invoke(app, ["sets", "list", "--root", str(tmp_path), "--json"])
    assert json.loads(out.output) == [{"folder": "default", "name": "Default", "live": True}]
    assert started["runner"].active_folder == "default"


def test_run_sets_first_run_migrates_a_legacy_config_toml(tmp_path, started):
    legacy = tmp_path / "config.toml"
    legacy.write_text((FIXTURES / "n1.toml").read_text())
    before = legacy.read_bytes()
    res = _invoke(tmp_path)
    assert res.exit_code == 0, res.output
    assert _folders(tmp_path) == ["default"]
    r = started["runner"]
    assert r.active_folder == "default" and len(r.cfg.pages[0].keys) == 18   # the old keys
    assert legacy.read_bytes() == before                                    # left untouched
    assert "config.toml" in res.output


def test_run_sets_first_run_migrates_a_legacy_config_yaml(tmp_path, started):
    (tmp_path / "config.yaml").write_text(
        "pages:\n- name: main\n  keys:\n  - {position: 2, label: Old, command: echo hi}\n")
    assert _invoke(tmp_path).exit_code == 0
    keys = started["runner"].cfg.pages[0].keys
    assert [(k.position, k.label) for k in keys] == [(2, "Old")]


def test_run_sets_first_run_with_a_broken_legacy_config_writes_the_starter(tmp_path, started):
    (tmp_path / "config.yaml").write_text("pages: [unclosed")
    assert _invoke(tmp_path).exit_code == 0
    labels = [k.label for k in started["runner"].cfg.pages[0].keys]
    assert "Omarchy menu" in labels


def test_run_sets_never_touches_a_root_with_sets(tmp_path, started, monkeypatch):
    monkeypatch.setattr("streamdock.cli.find_device", lambda: (0x5548, 0x1002))
    folder = migrate_toml(FIXTURES / "n1.toml", tmp_path)
    before = (tmp_path / "sets" / folder / "set.yaml").read_bytes()
    assert _invoke(tmp_path).exit_code == 0
    assert _folders(tmp_path) == [folder]
    assert (tmp_path / "sets" / folder / "set.yaml").read_bytes() == before


def test_run_without_ids_lets_the_runner_search(tmp_path, started, monkeypatch):
    def nope():
        raise AssertionError("run must not search before the Runner exists")
    monkeypatch.setattr("streamdock.cli.find_device", nope)
    assert _invoke(tmp_path).exit_code == 0
    assert started["runner"]._search is True


def test_run_explicit_pid_wins_and_skips_the_search(tmp_path, started, monkeypatch):
    def nope():
        raise AssertionError("must not search when --pid is given")
    monkeypatch.setattr("streamdock.cli.find_device", nope)
    monkeypatch.setattr("streamdock.control.find_device", nope)
    res = cli.invoke(app, ["run", "--sets", str(tmp_path), "--pid", "4096"])
    assert res.exit_code == 0
    r = started["runner"]
    assert (r.vid, r.pid) == (0x5548, 0x1000) and r._search is False
    r._find_pad()                                   # a no-op: never searches


@pytest.fixture
def waiting(monkeypatch):
    """The real Runner.run, with no HID: find_device and the retry sleep are
    fakes and a session is only recorded."""
    box = {"sessions": [], "sleeps": [], "states": []}
    old = signal.getsignal(signal.SIGTERM)

    def session(self):
        box["sessions"].append((self.vid, self.pid))
        box["runner"] = self

    monkeypatch.setattr(Runner, "_run_session", session)
    monkeypatch.setattr("streamdock.cli.find_device",
                        lambda: (_ for _ in ()).throw(AssertionError("cli searched")))
    yield box
    signal.signal(signal.SIGTERM, old)


def _sleeper(box, monkeypatch, then=None):
    def sleep(secs):
        box["sleeps"].append(secs)
        state = json.loads((default_live_dir() / "state.json").read_text())
        box["states"].append(state)
        if then is not None and len(box["sleeps"]) >= then:
            raise KeyboardInterrupt                 # SIGTERM while waiting
    monkeypatch.setattr("streamdock.control._sleep", sleep)


def test_run_without_a_pad_logs_once_and_keeps_polling(tmp_path, waiting, monkeypatch, caplog):
    # Empty config folder, no pad yet: the starter set is written, the service
    # keeps waiting (no crash), says so once, and state.json says connected=false.
    answers = iter([None, None, None, None, (0x5548, 0x1002)])
    monkeypatch.setattr("streamdock.control.find_device", lambda: next(answers))
    _sleeper(waiting, monkeypatch)
    with caplog.at_level("INFO", logger="streamdock"):
        res = _invoke(tmp_path)
    assert res.exit_code == 0, res.output
    assert sum("no pad found" in r.getMessage() for r in caplog.records) == 1
    assert waiting["sleeps"] == [2.0] * 4           # modest interval, not a hot loop
    assert waiting["sessions"] == [(0x5548, 0x1002)]  # opened the pad it found
    assert _folders(tmp_path) == ["default"]        # the set exists even before the pad
    assert all(s["connected"] is False for s in waiting["states"])
    assert all(s["set"] == "default" for s in waiting["states"])


def test_run_keeps_searching_after_the_pad_goes_away(tmp_path, waiting, monkeypatch):
    # A pad seen once is not the only one tried: each attempt searches again.
    answers = iter([(0x5548, 0x1002), None, (0x5548, 0x1000)])
    monkeypatch.setattr("streamdock.control.find_device", lambda: next(answers))
    _sleeper(waiting, monkeypatch)
    calls = []

    def session(self):
        calls.append((self.vid, self.pid))
        if len(calls) == 1:
            raise OSError("unplugged")
    monkeypatch.setattr(Runner, "_run_session", session)
    assert _invoke(tmp_path).exit_code == 0
    assert calls == [(0x5548, 0x1002), (0x5548, 0x1000)]


def test_run_waiting_for_a_pad_stops_on_sigterm(tmp_path, waiting, monkeypatch):
    monkeypatch.setattr("streamdock.control.find_device", lambda: None)
    _sleeper(waiting, monkeypatch, then=3)
    res = _invoke(tmp_path)
    assert res.exit_code == 0, res.output
    assert waiting["sessions"] == [] and len(waiting["sleeps"]) == 3
    assert waiting["states"][-1]["connected"] is False


def test_version_is_0_4_0():
    from streamdock import __version__
    assert __version__ == "0.7.0"


def test_version_flag_matches_the_package_version():
    import re
    res = cli.invoke(app, ["--version"])
    assert res.exit_code == 0
    assert res.output.strip() == "0.7.0"
    pyproject = (Path(__file__).parent.parent / "pyproject.toml").read_text()
    assert re.search(r'^version = "0\.4\.0"$', pyproject, re.M) or \
        'dynamic = ["version"]' in pyproject


def test_unit_file_runs_the_service_without_arguments():
    unit = (Path(__file__).parent.parent / "packaging" / "streamdock.service").read_text()
    lines = [ln.strip() for ln in unit.splitlines()]
    assert "ExecStart=/usr/bin/streamdock run --sets" in lines
    for want in ("Restart=always", "RestartSec=3", "StartLimitBurst=0",
                 "SuccessExitStatus=130 143", "KillMode=mixed",
                 "After=graphical-session.target", "PartOf=graphical-session.target",
                 "WantedBy=graphical-session.target"):
        assert want in lines
    assert not any("uv run" in ln for ln in lines if ln.startswith("ExecStart"))
    assert not any("--pid" in ln for ln in lines)


def test_udev_rule_grants_every_known_pad_access():
    from streamdock.profile import PROFILES
    rules = (Path(__file__).parent.parent / "packaging" / "70-streamdock.rules").read_text()
    for vid, pid in PROFILES:
        for want in (f'ATTRS{{idVendor}}=="{vid:04x}"', f'ATTRS{{idProduct}}=="{pid:04x}"',
                     f'ATTR{{idVendor}}=="{vid:04x}"', f'ATTR{{idProduct}}=="{pid:04x}"'):
            assert want in rules
    assert rules.count('TAG+="uaccess"') >= 2 * len(PROFILES)
    assert 'KERNEL=="hidraw*"' in rules and 'SUBSYSTEM=="usb"' in rules


def test_run_exits_0_after_a_sigterm_stop(tmp_path, started, monkeypatch, caplog):
    """An interrupt that escapes Runner.run after SIGTERM is a stop, not a failure."""
    import logging
    import os

    def fake_run(self):
        os.kill(os.getpid(), signal.SIGTERM)       # the handler raises KeyboardInterrupt
        os.kill(os.getpid(), signal.SIGTERM)       # a second one is ignored
        raise KeyboardInterrupt
    monkeypatch.setattr(Runner, "run", fake_run)
    root = tmp_path / "streamdock"
    create_set(root, "A", None)
    write_current(root, "A")
    with caplog.at_level(logging.INFO, logger="streamdock"):
        result = _invoke(root)
    assert result.exit_code == 0
    assert any("stopping" in r.getMessage() for r in caplog.records)


def test_run_still_exits_130_on_ctrl_c(tmp_path, started, monkeypatch):
    def fake_run(self):
        raise KeyboardInterrupt
    monkeypatch.setattr(Runner, "run", fake_run)
    root = tmp_path / "streamdock"
    create_set(root, "A", None)
    write_current(root, "A")
    assert _invoke(root).exit_code == 130


def test_run_configures_logging_at_info(tmp_path, started, monkeypatch):
    import logging
    calls = []
    monkeypatch.setattr(logging, "basicConfig", lambda **kw: calls.append(kw))
    root = tmp_path / "streamdock"
    create_set(root, "A", None)
    write_current(root, "A")
    _invoke(root)
    assert calls and calls[0]["level"] == logging.INFO
    assert calls[0]["format"] == "%(levelname)s %(name)s: %(message)s"
