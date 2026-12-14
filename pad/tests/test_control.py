"""Tests for the control-loop event state machine (sleep / wake / press).

`plan_event` is pure, so the whole sleep-key behavior is verified here without
any hardware.
"""
import json

from streamdock.control import Config, KeyConfig, Page, Runner, plan_event
from streamdock.layout import VSD_N1_5548_1002
from streamdock.mirror import LiveMirror
from streamdock.sets import create_set, read_current, resolve_active, write_current


def key(**kw):
    return KeyConfig(position=0, **kw)


# ---- sleep / wake ----------------------------------------------------------
def test_press_while_asleep_wakes_and_is_consumed():
    # any key press while asleep -> wake, and it does NOT dispatch that key
    assert plan_event(True, key(command="open x"), down=True, has_render=True) == (False, ["wake"])


def test_release_while_asleep_does_nothing():
    assert plan_event(True, key(), down=False, has_render=True) == (True, [])


def test_sleep_key_puts_display_to_sleep():
    assert plan_event(False, key(action="sleep"), down=True, has_render=True) == (True, ["sleep"])


def test_sleep_key_runs_its_command_first():
    plan = plan_event(False, key(action="sleep", command="hass off"), down=True, has_render=True)
    assert plan == (True, ["dispatch", "sleep"])


def test_full_sleep_then_wake_cycle():
    asleep, eff = plan_event(False, key(action="sleep"), down=True, has_render=True)
    assert asleep and eff == ["sleep"]
    # the sleep key's own release while asleep is ignored
    asleep, eff = plan_event(asleep, key(action="sleep"), down=False, has_render=True)
    assert asleep and eff == []
    # next press wakes it
    asleep, eff = plan_event(asleep, key(command="x"), down=True, has_render=True)
    assert asleep is False and eff == ["wake"]


# ---- normal presses --------------------------------------------------------
def test_normal_press_flashes_then_dispatches():
    assert plan_event(False, key(command="open x"), down=True, has_render=True) \
        == (False, ["flash", "dispatch"])


def test_press_without_screen_only_dispatches():
    # a screenless button (has_render False) still runs its command, no flash
    assert plan_event(False, key(command="say hi"), down=True, has_render=False) \
        == (False, ["dispatch"])


def test_press_without_command_only_flashes():
    assert plan_event(False, key(), down=True, has_render=True) == (False, ["flash"])


def test_release_restores_rendered_image():
    assert plan_event(False, key(command="x"), down=False, has_render=True) == (False, ["restore"])


def test_release_without_render_is_noop():
    assert plan_event(False, key(), down=False, has_render=False) == (False, [])


def test_unconfigured_position_is_ignored():
    assert plan_event(False, None, down=True, has_render=False) == (False, [])


# ---- sets mode ---------------------------------------------------------------
class FakeDock:
    """Records the drawing calls a Runner makes; no hardware involved."""

    class profile:
        key_px = 128

    layout = VSD_N1_5548_1002

    def __init__(self):
        self.calls = []

    def set_brightness(self, level):
        self.calls.append(("set_brightness", level))

    def clear_all(self):
        self.calls.append(("clear_all",))

    def set_position_image(self, pos, img):
        self.calls.append(("set_position_image", pos))

    def set_position_color(self, pos, color):
        self.calls.append(("set_position_color", pos, color))

    def clear_position(self, pos):
        self.calls.append(("clear_position", pos))
        return True

    def has_screen(self, pos):
        return 0 <= pos <= 17


def _sets_runner(tmp_path):
    a = create_set(tmp_path, "A", None)
    write_current(tmp_path, a)
    return a, Runner(resolve_active(tmp_path).config, sets_root=tmp_path,
                     mirror=LiveMirror(tmp_path / "live"))


def test_plan_event_set_action():
    k = KeyConfig(position=3, action="set:streaming")
    assert plan_event(False, k, True, True) == (False, ["set"])
    k.command = "notify-send hi"
    assert plan_event(False, k, True, True) == (False, ["dispatch", "set"])


def test_reload_from_sets_keeps_old_config_on_bad_yaml(tmp_path):
    a, r = _sets_runner(tmp_path)
    old = r.cfg
    (tmp_path / "sets" / a / "set.yaml").write_text("pages: [unclosed")
    r._maybe_reload_config(FakeDock(), now=1e9, asleep=True)
    assert r.cfg is old and "set.yaml" in r.last_error


def test_reload_from_sets_recovers_and_clears_error(tmp_path):
    a, r = _sets_runner(tmp_path)
    path = tmp_path / "sets" / a / "set.yaml"
    good = path.read_text()
    path.write_text("pages: [unclosed")
    r._maybe_reload_config(FakeDock(), now=1e9, asleep=True)
    assert r.last_error
    path.write_text(good.replace("A", "Renamed", 1))
    r._maybe_reload_config(FakeDock(), now=2e9, asleep=True)
    assert r.last_error is None


def test_set_effect_switches_live_set_and_reloads_immediately(tmp_path):
    a, r = _sets_runner(tmp_path)
    b = create_set(tmp_path, "B", None)
    dock = FakeDock()
    r._maybe_reload_config(dock, now=1e9, asleep=False)    # settle on current state
    dock.calls.clear()
    r._switch_set(f"set:{b}")
    r._maybe_reload_config(dock, now=1e9 + 0.1, asleep=False)   # inside the poll window
    assert r.active_folder == b and read_current(tmp_path) == b
    assert ("clear_all",) not in dock.calls and r.cfg.base_dir == tmp_path / "sets" / b


def _runner_with(tmp_path, labels):
    """A bare Runner whose active page holds one labelled key per position."""
    cfg = Config(pages=[Page(keys=[KeyConfig(position=i, label=lab)
                                   for i, lab in enumerate(labels) if lab])])
    return Runner(cfg, mirror=LiveMirror(tmp_path / "live"))


def _drawn(dock):
    return sorted(c[1] for c in dock.calls if c[0] == "set_position_image")


def _swap_keys(r, labels):
    r.cfg.pages[0].keys = [KeyConfig(position=i, label=lab)
                           for i, lab in enumerate(labels) if lab]
    r.by_pos = r._active_by_pos()


def test_render_all_diff_sends_only_changed_and_clears_blanked(tmp_path):
    same = [f"K{i}" for i in range(10)]
    r = _runner_with(tmp_path, same + ["old1", "old2", "gone"])
    dock = FakeDock()
    r.render_all(dock, full=True)
    assert ("clear_all",) in dock.calls
    dock.calls.clear()
    _swap_keys(r, same + ["new1", "old2"])        # 10 shared, 1 changed, 1 same, 1 blank
    r.render_all(dock)
    assert ("clear_all",) not in dock.calls
    assert _drawn(dock) == [10]
    assert [c for c in dock.calls if c[0] == "clear_position"] == [("clear_position", 12)]
    assert sorted(r._rendered) == list(range(12))


def test_render_all_diff_mirror_follows(tmp_path):
    r = _runner_with(tmp_path, ["a", "b"])
    dock = FakeDock()
    r.render_all(dock, full=True)
    slot_of = lambda pos: r.mirror.slot_path(dock.layout.slot(pos))   # noqa: E731
    assert slot_of(0).exists() and slot_of(1).exists()
    _swap_keys(r, ["a", None])
    r.render_all(dock)
    assert slot_of(0).exists() and not slot_of(1).exists()


def test_render_all_full_clears_and_redraws_everything(tmp_path):
    r = _runner_with(tmp_path, ["a", "b"])
    dock = FakeDock()
    r.render_all(dock, full=True)
    dock.calls.clear()
    r.render_all(dock, full=True)                  # wake: everything drawn again
    assert ("clear_all",) in dock.calls and _drawn(dock) == [0, 1]


def test_page_change_draws_the_diff_only(tmp_path):
    cfg = Config(pages=[
        Page(name="one", keys=[KeyConfig(position=0, label="x"), KeyConfig(position=1, label="a")]),
        Page(name="two", keys=[KeyConfig(position=0, label="x"), KeyConfig(position=1, label="b")]),
    ])
    r = Runner(cfg, mirror=LiveMirror(tmp_path / "live"))
    dock = FakeDock()
    r.render_all(dock, full=True)
    dock.calls.clear()
    r._switch_page(dock, "page:next")
    assert r.page_index == 1
    assert ("clear_all",) not in dock.calls and _drawn(dock) == [1]


def test_set_change_clears_only_keys_the_new_set_leaves_blank(tmp_path):
    a, r = _sets_runner(tmp_path)
    b = create_set(tmp_path, "B", None)
    (tmp_path / "sets" / a / "set.yaml").write_text(yaml.safe_dump(
        {"settings": {"name": "A"}, "pages": [{"name": "main", "keys": [
            {"position": i, "label": f"A{i}"} for i in (0, 1, 2)]}]}))
    dock = FakeDock()
    r._maybe_reload_config(dock, now=1e9, asleep=False)
    shown = sorted(r._rendered)
    assert shown == [0, 1, 2]
    (tmp_path / "sets" / b / "set.yaml").write_text(yaml.safe_dump(
        {"settings": {"name": "B"}, "pages": [{"name": "main", "keys": [
            {"position": shown[0], "label": "Different"}]}]}))
    dock.calls.clear()
    r._switch_set(f"set:{b}")
    r._maybe_reload_config(dock, now=1e9 + 0.1, asleep=False)
    assert ("clear_all",) not in dock.calls
    assert sorted(r._rendered) == [shown[0]]
    assert [c[1] for c in dock.calls if c[0] == "clear_position"] == shown[1:]


def test_dangling_current_sets_warning_on_reload(tmp_path):
    a, r = _sets_runner(tmp_path)
    write_current(tmp_path, "gone")
    r._maybe_reload_config(FakeDock(), now=1e9, asleep=True)
    assert "gone" in r.last_warning and r.active_folder == a


def test_set_effect_without_sets_mode_is_ignored(tmp_path):
    r = Runner(Config(pages=[Page()]), config_path=tmp_path / "x.yaml")
    r._switch_set("set:a")        # logs only; must not create files
    assert list(tmp_path.iterdir()) == []


def test_control_with_set_action_switches_live_set(tmp_path):
    a, r = _sets_runner(tmp_path)
    b = create_set(tmp_path, "B", None)
    dock = FakeDock()
    r._maybe_reload_config(dock, now=1e9, asleep=False)
    r._handle_control(KeyConfig(position=-1, action=f"set:{b}"))
    r._maybe_reload_config(dock, now=1e9 + 0.1, asleep=False)
    assert read_current(tmp_path) == b and r.active_folder == b


def test_fixing_broken_target_set_is_picked_up(tmp_path):
    a, r = _sets_runner(tmp_path)
    b = create_set(tmp_path, "B", None)
    path = tmp_path / "sets" / b / "set.yaml"
    good = path.read_text()
    path.write_text("pages: [unclosed")
    dock = FakeDock()
    old = r.cfg
    r._switch_set(f"set:{b}")
    r._maybe_reload_config(dock, now=1e9, asleep=False)
    assert r.cfg is old and r.active_folder == a and "set.yaml" in r.last_error
    path.write_text(good)
    r._maybe_reload_config(dock, now=2e9, asleep=False)
    assert r.active_folder == b and r.last_error is None


def test_dangling_current_target_created_later_is_picked_up(tmp_path):
    a, r = _sets_runner(tmp_path)
    write_current(tmp_path, "later")
    r._maybe_reload_config(FakeDock(), now=1e9, asleep=True)
    assert "later" in r.last_warning
    create_set(tmp_path, "Later", None)
    r._maybe_reload_config(FakeDock(), now=2e9, asleep=True)
    assert r.active_folder == "later" and r.last_warning is None


# ---- final review fixes ------------------------------------------------------
import signal  # noqa: E402

import pytest  # noqa: E402

from streamdock.control import key_from_dict, key_image  # noqa: E402


def _state(r):
    return json.loads((r.mirror.dir / "state.json").read_text())


@pytest.mark.parametrize("target", ["zulu-typo", "../../etc", "", "  ", "Zulu\n"])
def test_set_action_to_unknown_folder_keeps_current(tmp_path, target):
    z = create_set(tmp_path, "Zulu", None)
    write_current(tmp_path, z)
    r = Runner(resolve_active(tmp_path).config, sets_root=tmp_path,
               mirror=LiveMirror(tmp_path / "live"))
    r._switch_set(f"set:{target}")
    assert read_current(tmp_path) == z
    assert _state(r)["error"] == f"no such set: {target.strip()}"
    r._maybe_reload_config(FakeDock(), now=1e9, asleep=True)
    assert r.active_folder == z


def test_set_name_survives_oserror(tmp_path, monkeypatch):
    a, r = _sets_runner(tmp_path)
    import streamdock.sets as sets_mod

    def boom(*a, **k):
        raise OSError("EIO")
    monkeypatch.setattr(sets_mod, "_read_name", boom)
    monkeypatch.setattr(sets_mod, "list_sets", boom)
    assert r._set_name() == a
    r._write_state()          # must not raise


def test_key_from_dict_coerces_label_and_icon_to_str(tmp_path):
    k = key_from_dict({"position": 0, "label": 1, "icon": 2, "image": 3})
    assert (k.label, k.icon, k.image) == ("1", "2", "3")
    assert key_image(key_from_dict({"position": 0, "label": 1}), tmp_path, "vivid") is not None


def test_install_sigterm_handler_raises_keyboardinterrupt():
    from streamdock.control import install_sigterm_handler
    old = signal.getsignal(signal.SIGTERM)
    try:
        install_sigterm_handler()
        handler = signal.getsignal(signal.SIGTERM)
        assert handler not in (signal.SIG_DFL, signal.SIG_IGN, old)
        with pytest.raises(KeyboardInterrupt):
            handler(signal.SIGTERM, None)
    finally:
        signal.signal(signal.SIGTERM, old)


def test_run_exits_cleanly_on_keyboardinterrupt_outside_session(tmp_path, monkeypatch):
    a, r = _sets_runner(tmp_path)
    r.mirror = LiveMirror(tmp_path / "live")

    def interrupted():
        raise KeyboardInterrupt
    monkeypatch.setattr(r, "_run_session", interrupted)
    r.run()
    assert _state(r)["connected"] is False


def test_run_exit_clears_started_and_connection(tmp_path, monkeypatch):
    a, r = _sets_runner(tmp_path)
    r.mirror = LiveMirror(tmp_path / "live")

    def session_then_stop():
        r._write_state(connected=True)
        assert _state(r)["service_started"] is not None
        raise KeyboardInterrupt
    monkeypatch.setattr(r, "_run_session", session_then_stop)
    r.run()
    st = _state(r)
    assert st["service_started"] is None
    assert st["connected"] is False and st["connected_since"] is None


def test_run_crash_clears_started_and_connection(tmp_path, monkeypatch):
    a, r = _sets_runner(tmp_path)
    r.mirror = LiveMirror(tmp_path / "live")

    def session_then_crash():
        r._write_state(connected=True)
        raise RuntimeError("boom")
    monkeypatch.setattr(r, "_run_session", session_then_crash)
    with pytest.raises(RuntimeError):
        r.run()
    st = _state(r)
    assert st["service_started"] is None
    assert st["connected"] is False and st["connected_since"] is None


def test_control_input_is_published(tmp_path):
    a, r = _sets_runner(tmp_path)
    r._note_input("knob_ccw", now=100.0)
    state = json.loads((r.mirror.dir / "state.json").read_text())
    assert state["input"]["id"] == "knob_ccw" and state["input"]["at"] > 0


def test_control_input_is_rate_limited(tmp_path):
    a, r = _sets_runner(tmp_path)
    r._note_input("knob_ccw", now=100.0)
    first = json.loads((r.mirror.dir / "state.json").read_text())["input"]["at"]
    r._note_input("knob_cw", now=100.03)      # within 0.05 s: dropped
    assert json.loads((r.mirror.dir / "state.json").read_text())["input"]["id"] == "knob_ccw"
    r._note_input("knob_cw", now=100.06)      # past 0.05 s: written
    after = json.loads((r.mirror.dir / "state.json").read_text())["input"]
    assert after["id"] == "knob_cw" and after["at"] >= first


def test_write_state_keeps_input(tmp_path):
    a, r = _sets_runner(tmp_path)
    r._note_input("circle_1", now=100.0)
    r._write_state(asleep=False)
    state = json.loads((r.mirror.dir / "state.json").read_text())
    assert state["input"]["id"] == "circle_1"


# ---- desktop: away, night and app rules in the run loop -------------------------
import dataclasses  # noqa: E402
import shutil  # noqa: E402
import time as _time  # noqa: E402
import types  # noqa: E402

import yaml  # noqa: E402

import streamdock.control as control_mod  # noqa: E402
from streamdock.desktop import DesktopState  # noqa: E402
from streamdock.sets import PadSettings, save_pad  # noqa: E402

TICK = 0.125            # fake seconds per loop pass (exact in binary)


class FakeWatcher:
    def __init__(self):
        self.state = DesktopState(available=True, locked=False, screens_off=False,
                                  night=False, app=None)
        self.running = False

    def start(self):
        self.running = True

    def stop(self):
        self.running = False

    def set_quiet(self, quiet):
        self.quiet = quiet

    def poke(self):
        self.pokes = getattr(self, "pokes", 0) + 1

    def snapshot(self):
        return dataclasses.replace(self.state)


class SessionDock(FakeDock):
    """A whole fake device for _run_session: read_key plays a script. A callable
    step runs (then reads as a timeout); the end of the script stops the loop."""

    def __init__(self, script, clock):
        super().__init__()
        self.script = list(script)
        self.clock = clock

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        return False

    def initialize(self):
        self.calls.append(("initialize",))

    def firmware_version(self):
        return "fw"

    def keep_alive(self):
        pass

    def wake(self):
        self.calls.append(("wake",))

    def sleep_display(self):
        self.calls.append(("sleep_display",))

    tick = TICK         # the longest a read waits (the loop asks for at most 200 ms)

    def read_key(self, timeout_ms=None):
        """Advance the clock by the wait asked for, at most ``tick``."""
        wait = self.tick if timeout_ms is None else min(self.tick, timeout_ms / 1000)
        self.clock[0] += wait
        if not self.script:
            raise KeyboardInterrupt
        if isinstance(self.script[0], Wait):
            self.script[0].left -= wait
            if self.script[0].left <= 1e-9:
                self.script.pop(0)
            return None
        step = self.script.pop(0)
        if callable(step):
            step()
            return None
        return step


class Wait:
    """A script step: no input for ``seconds`` of clock time, however the
    loop splits its waits."""

    def __init__(self, seconds):
        self.left = seconds


def idle(seconds):
    return [None] * int(seconds / TICK)


def _write_set(root, folder, keys, controls=None):
    d = root / "sets" / folder
    d.mkdir(parents=True, exist_ok=True)
    data = {"settings": {"name": folder.title()}, "pages": [{"name": "main", "keys": keys}]}
    if controls:
        data["controls"] = controls
    (d / "set.yaml").write_text(yaml.safe_dump(data))


def _desktop_runner(tmp_path, monkeypatch, **pad):
    _write_set(tmp_path, "default", [{"position": 0, "label": "D", "command": "echo d"}])
    _write_set(tmp_path, "work", [{"position": 0, "label": "W"}, {"position": 1, "label": "W2"}])
    write_current(tmp_path, "default")
    save_pad(tmp_path, PadSettings(**{"brightness": 80, "night_brightness": 25, **pad}))
    w = FakeWatcher()
    r = Runner(resolve_active(tmp_path).config, sets_root=tmp_path,
               mirror=LiveMirror(tmp_path / "live"), watcher=w, verbose=False)
    ran = []
    monkeypatch.setattr(r, "_dispatch", lambda key: ran.append(key.command))
    clock = [1000.0]
    monkeypatch.setattr(control_mod, "time", types.SimpleNamespace(
        monotonic=lambda: clock[0], time=_time.time, sleep=lambda s: None))
    return r, w, ran, clock


def _play(r, monkeypatch, clock, script):
    dock = SessionDock(script, clock)
    monkeypatch.setattr(control_mod, "StreamDock", lambda vid, pid: dock)
    r._run_session()
    return dock


def _brightness(calls):
    return [c[1] for c in calls if c[0] == "set_brightness"]


def _after(calls, name):
    return calls[max(i for i, c in enumerate(calls) if c[0] == name):]


PRESS = [(1, True), (1, False)]          # key id 1 = position 0 on the N1


def test_lock_sleeps_pad_and_unlock_restores_new_set(tmp_path, monkeypatch):
    r, w, ran, clock = _desktop_runner(tmp_path, monkeypatch, away_off=True)
    dock = _play(r, monkeypatch, clock, [
        *idle(0.5), *PRESS,                                      # unlocked: runs
        lambda: setattr(w.state, "locked", True), *idle(0.5),
        *PRESS, (0x25, True),                                    # locked: nothing runs
        lambda: write_current(tmp_path, "work"), *idle(2.5),     # set changes meanwhile
        lambda: setattr(w.state, "locked", False), *idle(0.5),
    ])
    assert ran == ["echo d"]
    calls = dock.calls
    asleep_part = calls[calls.index(("sleep_display",)):calls.index(("wake",))]
    assert not [c for c in asleep_part if c[0] in ("set_position_image", "set_brightness")]
    woke = _after(calls, "wake")
    assert ("set_brightness", 80) in woke and ("clear_all",) in woke
    assert [c[1] for c in woke if c[0] == "set_position_image"] == [0, 1]   # the work set
    assert r.active_folder == "work" and r.away is False
    state = _state(r)
    assert state["set"] == "work" and state["away"] is False and state["desktop"] == "ok"
    assert w.running is False                                    # stopped with the session


def test_screens_off_counts_as_away_only_with_away_off(tmp_path, monkeypatch):
    r, w, ran, clock = _desktop_runner(tmp_path, monkeypatch)    # away_off false
    dock = _play(r, monkeypatch, clock, [
        lambda: setattr(w.state, "screens_off", True), *idle(0.5), *PRESS])
    # unlocked with the screens off: the panel stays on, so presses still run
    assert ("sleep_display",) not in dock.calls and ran == ["echo d"]


def test_night_dims_and_brightness_edit_waits_for_day(tmp_path, monkeypatch):
    r, w, ran, clock = _desktop_runner(tmp_path, monkeypatch, night_dim=True)
    checks = {}

    def edit_brightness():
        save_pad(tmp_path, PadSettings(brightness=60, night_brightness=25, night_dim=True))

    def note(name):
        return lambda: checks.__setitem__(name, list(dock.calls))

    dock = SessionDock([
        *idle(0.5),
        lambda: setattr(w.state, "night", True), *idle(0.5), note("night"),
        edit_brightness, *idle(2.5), note("edited"),
        lambda: setattr(w.state, "night", False), *idle(0.5),
    ], clock)
    monkeypatch.setattr(control_mod, "StreamDock", lambda vid, pid: dock)
    r._run_session()
    assert _brightness(checks["night"])[-1] == 25
    assert _brightness(checks["edited"])[-1] == 25 and 60 not in _brightness(checks["edited"])
    assert r.cfg.brightness == 60
    assert _brightness(dock.calls)[-1] == 60
    assert _state(r)["night"] is False


def test_app_rule_switches_set_without_touching_current(tmp_path, monkeypatch):
    r, w, ran, clock = _desktop_runner(
        tmp_path, monkeypatch, app_rules=[{"app": "code", "set": "work"}])
    seen = {}
    _play(r, monkeypatch, clock, [
        lambda: setattr(w.state, "app", "code"), *idle(0.5),
        lambda: seen.update(_state(r)),
        lambda: setattr(w.state, "app", "firefox"), *idle(0.5),
    ])
    assert seen["set"] == "work" and seen["by_app"] == "code" and seen["picked"] == "default"
    assert read_current(tmp_path) == "default"
    state = _state(r)
    assert state["set"] == "default" and state["by_app"] is None


def test_app_held_under_300ms_does_not_switch(tmp_path, monkeypatch):
    r, w, ran, clock = _desktop_runner(
        tmp_path, monkeypatch, app_rules=[{"app": "code", "set": "work"}])
    dock = _play(r, monkeypatch, clock, [
        lambda: setattr(w.state, "app", "code"), None,           # seen for 0.25 s only
        lambda: setattr(w.state, "app", "firefox"), *idle(1.0),
    ])
    assert r.active_folder == "default"
    assert [c for c in dock.calls if c[0] == "set_position_image"] \
        == [("set_position_image", 0)]                               # only the start-up draw


def test_app_switch_waits_while_away(tmp_path, monkeypatch):
    r, w, ran, clock = _desktop_runner(
        tmp_path, monkeypatch, away_off=True, app_rules=[{"app": "code", "set": "work"}])
    seen = {}
    dock = _play(r, monkeypatch, clock, [
        lambda: setattr(w.state, "locked", True), *idle(0.25),
        lambda: setattr(w.state, "app", "code"), *idle(1.0),
        lambda: seen.update(folder=r.active_folder),
        lambda: setattr(w.state, "locked", False), *idle(0.5),
    ])
    assert seen["folder"] == "default"
    woke = _after(dock.calls, "wake")
    assert r.active_folder == "work" and r.by_app == "code"
    assert [c[1] for c in woke if c[0] == "set_position_image"] == [0, 1]   # drawn once


def test_rule_to_missing_set_is_ignored(tmp_path, monkeypatch):
    r, w, ran, clock = _desktop_runner(
        tmp_path, monkeypatch, app_rules=[{"app": "code", "set": "gone"}])
    _play(r, monkeypatch, clock, [lambda: setattr(w.state, "app", "code"), *idle(0.5)])
    assert r.active_folder == "default" and _state(r)["by_app"] is None


def test_rule_set_deleted_falls_back_to_picked(tmp_path, monkeypatch):
    r, w, ran, clock = _desktop_runner(
        tmp_path, monkeypatch, app_rules=[{"app": "code", "set": "work"}])
    seen = {}
    _play(r, monkeypatch, clock, [
        lambda: setattr(w.state, "app", "code"), *idle(0.5),
        lambda: seen.update(folder=r.active_folder),
        lambda: shutil.rmtree(tmp_path / "sets" / "work"), *idle(2.5),
    ])
    assert seen["folder"] == "work"
    assert r.active_folder == "default" and _state(r)["by_app"] is None


def test_state_has_desktop_fields_without_watcher(tmp_path):
    r = Runner(Config(pages=[Page()]), config_path=tmp_path / "x.yaml",
               mirror=LiveMirror(tmp_path / "live"))
    r._write_state()
    state = _state(r)
    assert state["picked"] is None and state["by_app"] is None
    assert state["away"] is False and state["night"] is False
    assert state["desktop"] == "unavailable"


def test_locked_blocks_presses_even_without_away_off(tmp_path, monkeypatch):
    r, w, ran, clock = _desktop_runner(tmp_path, monkeypatch)    # away_off false
    controls = []
    monkeypatch.setattr(r, "_handle_control", lambda ctl: controls.append(ctl))
    r.cfg.controls["circle_1"] = KeyConfig(position=-1, command="echo c")
    dock = _play(r, monkeypatch, clock, [
        lambda: setattr(w.state, "locked", True), *idle(0.5), *PRESS, (0x25, True),
        lambda: setattr(w.state, "locked", False), *idle(0.5), *PRESS])
    assert ran == ["echo d"] and controls == []                  # only the unlocked press
    assert ("sleep_display",) not in dock.calls                  # panel stays on
    assert r.away is False


def test_reconnect_while_locked_draws_nothing_before_sleep(tmp_path, monkeypatch):
    r, w, ran, clock = _desktop_runner(tmp_path, monkeypatch, away_off=True)
    w.state.locked = True
    r.away = True                          # as left by a session that lost the device
    dock = _play(r, monkeypatch, clock, [
        *idle(0.5), lambda: setattr(w.state, "locked", False), *idle(0.5)])
    first_sleep = dock.calls.index(("sleep_display",))
    assert not [c for c in dock.calls[:first_sleep]
                if c[0] in ("set_position_image", "set_brightness")]
    woke = _after(dock.calls, "wake")
    assert ("set_brightness", 80) in woke and ("set_position_image", 0) in woke


def test_watcher_stops_when_session_start_fails(tmp_path, monkeypatch):
    r, w, ran, clock = _desktop_runner(tmp_path, monkeypatch)

    def broken(sd, full=False):
        raise RuntimeError("draw failed")
    monkeypatch.setattr(r, "render_all", broken)
    with pytest.raises(RuntimeError):
        _play(r, monkeypatch, clock, [*idle(0.5)])
    assert w.running is False


def test_app_round_trip_keeps_the_picked_sets_page(tmp_path, monkeypatch):
    r, w, ran, clock = _desktop_runner(
        tmp_path, monkeypatch, app_rules=[{"app": "code", "set": "work"}])
    (tmp_path / "sets" / "default" / "set.yaml").write_text(yaml.safe_dump(
        {"settings": {"name": "Daily"},
         "pages": [{"name": "main", "keys": [{"position": 0, "label": "D"}]},
                   {"name": "two", "keys": [{"position": 0, "label": "D2"}]}]}))
    seen = {}
    _play(r, monkeypatch, clock, [
        *idle(2.5),                                             # the two-page set loads
        lambda: setattr(r, "page_index", 1),                    # Daily on page 2
        lambda: setattr(w.state, "app", "code"), *idle(0.5),
        lambda: seen.update(folder=r.active_folder, page=r.page_index),
        lambda: setattr(w.state, "app", "firefox"), *idle(0.5),
    ])
    assert seen == {"folder": "work", "page": 0}
    assert r.active_folder == "default" and r.page_index == 1


# ---- live screens in the run loop ------------------------------------------------
import threading  # noqa: E402

from streamdock.control import key_to_dict  # noqa: E402
from streamdock.live import LiveSources, LiveValues, render_live  # noqa: E402
from streamdock.toggles import TOGGLE_KINDS  # noqa: E402


class FakeLive:
    """A LiveSources stand-in: the test sets ``values``; ``want`` is recorded."""

    def __init__(self):
        self.values = LiveValues(volume=(40, False), clock="14:05", weekday="Thu")
        self.wanted = None
        self.running = False

    def start(self):
        self.running = True

    def stop(self):
        self.running = False

    def want(self, kinds):
        self.wanted = set(kinds)

    def set_machines(self, machines):
        self.machines = list(machines)

    def set_ignore(self, patterns):
        self.ignore = list(patterns)

    def snapshot(self):
        return dataclasses.replace(self.values)


class PictureDock(SessionDock):
    """Also keeps every picture sent, so tests can compare them."""

    def __init__(self, script, clock):
        super().__init__(script, clock)
        self.pictures = []
        self.times = []

    def set_position_image(self, pos, img):
        super().set_position_image(pos, img)
        self.pictures.append((pos, img.tobytes()))
        self.times.append((pos, self.clock[0]))


class FakeToggles:
    """A ToggleSources stand-in: the test sets ``states``; ``want`` and
    ``refresh`` are recorded, the feeds are kept."""

    def __init__(self):
        self.states = {k: None for k in TOGGLE_KINDS}
        self.wanted = None
        self.refreshed = []
        self.fed = {}
        self.running = False

    def start(self):
        self.running = True

    def stop(self):
        self.running = False

    def want(self, kinds):
        self.wanted = set(kinds)

    def refresh(self, kind):
        self.refreshed.append(kind)

    def refresh_all(self):
        self.refreshed.append("*")

    def set_mute(self, muted):
        self.fed["mute"] = muted

    def set_night(self, on):
        self.fed["night"] = on

    def snapshot(self):
        return dict(self.states)


def _live_runner(tmp_path, monkeypatch, keys, live=None, other=None, toggles=None,
                 controls=None):
    _write_set(tmp_path, "default", keys, controls)
    _write_set(tmp_path, "work", other or [{"position": 0, "label": "W"}])
    write_current(tmp_path, "default")
    save_pad(tmp_path, PadSettings(brightness=80, night_brightness=25))
    live = live if live is not None else FakeLive()
    r = Runner(resolve_active(tmp_path).config, sets_root=tmp_path,
               mirror=LiveMirror(tmp_path / "live"), watcher=FakeWatcher(),
               live=live, toggles=toggles if toggles is not None else FakeToggles(),
               verbose=False)
    ran = []
    monkeypatch.setattr(r, "_dispatch", lambda key: ran.append(key.command))
    clock = [1000.0]
    monkeypatch.setattr(control_mod, "time", types.SimpleNamespace(
        monotonic=lambda: clock[0], time=_time.time, sleep=lambda s: None))
    return r, live, ran, clock


def _play_pictures(r, monkeypatch, dock, script):
    """Run a session on ``dock`` (made first, so script steps can look at it)."""
    dock.script = list(script)
    monkeypatch.setattr(control_mod, "StreamDock", lambda vid, pid: dock)
    r._run_session()
    return dock


def _volume_face(r, volume):
    return render_live("volume", LiveValues(volume=volume), color=None, style=r.cfg.style,
                       key_px=128, nudge_x=control_mod.DISPLAY_CAL[0],
                       nudge_y=control_mod.DISPLAY_CAL[1]).tobytes()


def test_live_key_round_trips_and_wins_over_label():
    k = key_from_dict({"position": 3, "live": "volume", "label": "x", "command": "pavucontrol"})
    assert k.live == "volume"
    assert key_to_dict(k) == {"position": 3, "label": "x", "live": "volume",
                              "command": "pavucontrol"}
    assert "live" not in key_to_dict(key_from_dict({"position": 3, "label": "x"}))


def test_live_volume_change_sends_one_image_for_that_position(tmp_path, monkeypatch):
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "live": "volume"}, {"position": 1, "live": "clock"},
        {"position": 2, "live": "system"}, {"position": 3, "label": "Plain"}])
    mark = {}
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), lambda: mark.setdefault("i", len(dock.pictures)),
        lambda: setattr(live, "values", dataclasses.replace(live.values, volume=(60, False))),
        *idle(0.5)])
    assert sorted(p for p, _ in dock.pictures[:mark["i"]]) == [0, 1, 2, 3]   # first draw
    assert [p for p, _ in dock.pictures[mark["i"]:]] == [0]
    assert dock.pictures[-1][1] == _volume_face(r, (60, False))
    assert live.wanted == {"volume", "clock", "system"} and live.running is False


def test_live_clock_redraws_when_the_minute_changes(tmp_path, monkeypatch):
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "live": "volume"}, {"position": 1, "live": "clock"}])
    mark = {}
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), lambda: mark.setdefault("i", len(dock.pictures)),
        lambda: setattr(live, "values", dataclasses.replace(live.values, clock="14:06")),
        *idle(0.5)])
    assert [p for p, _ in dock.pictures[mark["i"]:]] == [1]


def test_nothing_live_is_sent_while_asleep(tmp_path, monkeypatch):
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "live": "volume"}, {"position": 1, "label": "Zz", "action": "sleep"}])
    mark = {}
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), (2, True), (2, False),                      # sleep key (position 1)
        lambda: setattr(live, "values", dataclasses.replace(live.values, volume=(90, False))),
        *idle(1.0), lambda: mark.setdefault("asleep", set(live.wanted)),
        (1, True), (1, False), *idle(0.5)])                     # wake
    assert mark["asleep"] == set() and live.wanted == {"volume"}  # no polling while asleep
    calls = dock.calls
    asleep = calls[calls.index(("sleep_display",)):calls.index(("wake",))]
    assert not [c for c in asleep if c[0] in ("set_position_image", "set_position_color")]
    assert dock.pictures[-2:] and (0, _volume_face(r, (90, False))) in dock.pictures[-2:]


def test_flash_restores_the_latest_live_picture(tmp_path, monkeypatch):
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "live": "volume", "command": "pavucontrol"}])
    mark = {}
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), (1, True), lambda: mark.setdefault("down", len(dock.pictures)),
        lambda: setattr(live, "values", dataclasses.replace(live.values, volume=(75, False))),
        *idle(0.5), lambda: mark.setdefault("i", len(dock.pictures)),
        (1, False), *idle(0.25)])
    assert ran == ["pavucontrol"]
    assert ("set_position_color", 0, (255, 255, 255)) in dock.calls
    assert dock.pictures[mark["down"]:mark["i"]] == []            # white stays while held
    assert dock.pictures[mark["i"]:] == [(0, _volume_face(r, (75, False)))]


def test_set_without_live_keys_stops_live_updates(tmp_path, monkeypatch):
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "live": "volume"}, {"position": 1, "live": "volume"}],
        other=[{"position": 0, "label": "W"}])
    mark = {}

    def bump(v):
        return lambda: setattr(live, "values", dataclasses.replace(live.values, volume=(v, False)))
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), lambda: write_current(tmp_path, "work"), *idle(2.5),
        lambda: mark.setdefault("work", (len(dock.pictures), set(live.wanted))),
        bump(10), *idle(1.0),
        lambda: mark.setdefault("after", len(dock.pictures)),
        lambda: write_current(tmp_path, "default"), *idle(2.5)])
    i, wanted = mark["work"]
    assert wanted == set()
    assert dock.pictures[i:mark["after"]] == []                  # no stale live picture
    clears = [i for i, c in enumerate(dock.calls) if c == ("clear_all",)]
    assert clears == [2, len(dock.calls) - 1]               # first start and exit only
    assert ("clear_position", 1) in dock.calls
    back = dock.pictures[mark["after"]:]
    assert sorted(p for p, _ in back) == [0, 1]
    assert back[0][1] == _volume_face(r, (10, False))           # current value, not stale
    assert live.wanted == {"volume"}


def test_hanging_live_source_does_not_delay_key_handling(tmp_path, monkeypatch):
    release = threading.Event()
    calls = []

    def hang(argv):
        calls.append(argv[0])
        release.wait(5)                     # a source that hangs
        return None

    def slow_read(path):
        release.wait(5)
        return None
    live = LiveSources(run=hang, read=slow_read)
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "live": "volume", "command": "pavucontrol"},
        {"position": 1, "live": "media"}, {"position": 2, "live": "system"}], live=live)
    times = {}
    monkeypatch.setattr(r, "_dispatch", lambda key: times.setdefault("ran", _time.perf_counter()))
    try:
        _play_pictures(r, monkeypatch, PictureDock([], clock), [
            *idle(0.5), lambda: times.setdefault("press", _time.perf_counter()),
            (1, True), (1, False), *idle(0.25)])
    finally:
        release.set()
    assert calls                                        # the source really was hanging
    assert times["ran"] - times["press"] < 0.3


def test_set_change_does_not_draw_over_a_held_key(tmp_path, monkeypatch):
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "label": "D", "command": "echo d"}, {"position": 1, "label": "D2"}],
        other=[{"position": 0, "label": "W"}, {"position": 1, "label": "W2"}])
    mark = {}
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), (1, True), lambda: mark.setdefault("down", len(dock.pictures)),
        lambda: write_current(tmp_path, "work"), *idle(2.5),          # set changes while held
        lambda: mark.setdefault("up", len(dock.pictures)), (1, False), *idle(0.25)])
    assert r.active_folder == "work"
    assert [p for p, _ in dock.pictures[mark["down"]:mark["up"]]] == [1]   # not the held key
    assert [p for p, _ in dock.pictures[mark["up"]:]] == [0]               # new picture on release
    assert dock.pictures[-1][1] == r._rendered[0].tobytes()


# ---- pad: actions (pad brightness from a key or the knob) ---------------------
import streamdock.sets as sets_mod  # noqa: E402

KNOB_CW = (0x32, False)                  # a rotation detent: one report, state byte 0


def _pad_runner(tmp_path, monkeypatch, keys=(), **pad):
    """A sets-mode runner whose knob turns are pad:brighter (cw) / pad:dimmer
    (ccw); records every pad.yaml save (fake time) and every set install."""
    d = tmp_path / "sets" / "default"
    d.mkdir(parents=True)
    (d / "set.yaml").write_text(yaml.safe_dump({
        "settings": {"name": "Default"},
        "controls": [{"name": "knob_cw", "action": "pad:brighter"},
                     {"name": "knob_ccw", "action": "pad:dimmer"}],
        "pages": [{"name": "main", "keys": list(keys)}]}))
    write_current(tmp_path, "default")
    save_pad(tmp_path, PadSettings(**{"brightness": 50, "night_brightness": 25, **pad}))
    w = FakeWatcher()
    r = Runner(resolve_active(tmp_path).config, sets_root=tmp_path,
               mirror=LiveMirror(tmp_path / "live"), watcher=w, verbose=False)
    clock = [1000.0]
    monkeypatch.setattr(control_mod, "time", types.SimpleNamespace(
        monotonic=lambda: clock[0], time=_time.time, sleep=lambda s: None))
    saves, installs = [], []
    real_save = sets_mod.save_pad

    def save(root, p):
        saves.append((clock[0], p.brightness))
        real_save(root, p)
    monkeypatch.setattr(sets_mod, "save_pad", save)
    real_install = r._install_set
    monkeypatch.setattr(r, "_install_set", lambda *a: (installs.append(a[1]), real_install(*a)))
    return r, w, clock, saves, installs


def _pad_yaml(tmp_path):
    return yaml.safe_load((tmp_path / "pad.yaml").read_text())


def _track_steps(r, monkeypatch, clock):
    """Fake times at which a pad: step changed the saved brightness."""
    changed = []
    real = r._pad_step

    def step(delta):
        old = r.pad.brightness
        real(delta)
        if r.pad.brightness != old:
            changed.append(clock[0])
    monkeypatch.setattr(r, "_pad_step", step)
    return changed


def test_fast_knob_follows_every_step_and_saves_once_without_reload(tmp_path, monkeypatch):
    r, w, clock, saves, installs = _pad_runner(tmp_path, monkeypatch)
    changed = _track_steps(r, monkeypatch, clock)
    before = (tmp_path / "pad.yaml").read_text()
    seen = {}
    dock = _play(r, monkeypatch, clock, [
        *idle(0.5), *[KNOB_CW] * 6,                       # 50 -> 100, the 6th clamps
        lambda: seen.update(turned=(tmp_path / "pad.yaml").read_text()),
        *idle(0.5),                                       # 0.875 s after the last step
        lambda: seen.update(quiet=(tmp_path / "pad.yaml").read_text()),
        *idle(4.0)])                                      # two reload polls go by
    assert _brightness(dock.calls) == [50, 60, 70, 80, 90, 100]    # each step at once
    assert seen["turned"] == before and seen["quiet"] == before   # nothing saved yet
    assert len(changed) == 5 and len(saves) == 1 and saves[0][1] == 100
    assert 1.0 <= saves[0][0] - changed[-1] < 1.0 + 2 * TICK      # after 1 s of quiet
    assert _pad_yaml(tmp_path)["brightness"] == 100
    assert _pad_yaml(tmp_path)["night_brightness"] == 25           # the rest is kept
    assert installs == []                                          # own write: no reload
    assert r.pad.brightness == 100


def test_pad_dimmer_key_at_zero_stays_zero(tmp_path, monkeypatch):
    r, w, clock, saves, installs = _pad_runner(
        tmp_path, monkeypatch, keys=[{"position": 0, "label": "-", "action": "pad:dimmer"}],
        brightness=0)
    dock = _play(r, monkeypatch, clock, [*idle(0.5), *PRESS, *PRESS, *idle(2.0)])
    assert _brightness(dock.calls) == [0]
    assert saves == [] and r.pad.brightness == 0


def test_pad_brighter_key_while_night_dimmed_changes_only_the_day_level(tmp_path, monkeypatch):
    r, w, clock, saves, installs = _pad_runner(
        tmp_path, monkeypatch, keys=[{"position": 0, "label": "+", "action": "pad:brighter"}],
        night_dim=True)
    w.state.night = True
    seen = {}
    dock = SessionDock([
        *idle(0.5), *PRESS, *PRESS, *idle(1.5),
        lambda: seen.update(night=_brightness(dock.calls)),
        lambda: setattr(w.state, "night", False), *idle(0.5)], clock)
    monkeypatch.setattr(control_mod, "StreamDock", lambda vid, pid: dock)
    r._run_session()
    assert seen["night"] == [25]                                   # the night level holds
    assert saves == [(saves[0][0], 70)] and _pad_yaml(tmp_path)["brightness"] == 70
    assert _brightness(dock.calls)[-1] == 70                       # day: the new level
    assert installs == []


def test_pending_pad_step_survives_a_set_reload(tmp_path, monkeypatch):
    r, w, clock, saves, installs = _pad_runner(tmp_path, monkeypatch)
    path = tmp_path / "sets" / "default" / "set.yaml"

    def edit_set():                                   # e.g. Berth saves the set meanwhile
        data = yaml.safe_load(path.read_text())
        data["pages"][0]["keys"] = [{"position": 0, "label": "New"}]
        path.write_text(yaml.safe_dump(data))
    dock = _play(r, monkeypatch, clock, [
        *idle(1.75), KNOB_CW, edit_set, *idle(3.0)])
    assert installs == ["default"]                                 # the set edit reloads
    assert r.by_pos[0].label == "New"
    levels = _brightness(dock.calls)
    assert levels[:2] == [50, 60] and 50 not in levels[2:]         # never jumps back
    assert r.pad.brightness == 60 and levels[-1] == 60
    assert [b for _, b in saves] == [60] and _pad_yaml(tmp_path)["brightness"] == 60


def test_outside_pad_edit_after_own_save_still_reloads(tmp_path, monkeypatch):
    r, w, clock, saves, installs = _pad_runner(tmp_path, monkeypatch)
    dock = _play(r, monkeypatch, clock, [
        *idle(0.5), KNOB_CW, *idle(3.0),
        lambda: save_pad(tmp_path, PadSettings(brightness=30, night_brightness=25)),
        *idle(2.5)])
    assert [b for _, b in saves] == [60]
    assert installs == ["default"] and _brightness(dock.calls)[-1] == 30
    assert r.pad.brightness == 30


# ---- toggle keys (dimmed while their feature is off) ------------------------------
from PIL import Image  # noqa: E402

from streamdock.render import dim  # noqa: E402
from streamdock.toggles import ToggleSources  # noqa: E402

NIGHT_CMD = "omarchy toggle nightlight"
DND_CMD = "omarchy toggle notification silencing"
MIC_CMD = "omarchy-audio-input-mute"


def _face(r, **kw):
    """A key's normal face as the run loop draws it."""
    return key_image(KeyConfig(position=0, **kw), r.cfg.base_dir, r.cfg.style, key_px=128,
                     nudge_x=control_mod.DISPLAY_CAL[0], nudge_y=control_mod.DISPLAY_CAL[1])


def _pics(dock, pos, start=0, end=None):
    return [b for p, b in dock.pictures[start:end] if p == pos]


class RecordingRun:
    """A status-command stub for ToggleSources: records each call."""

    def __init__(self, answer=(0, "off\n"), hang=None):
        self.calls = []
        self.answer = answer
        self.hang = hang

    def __call__(self, argv):
        self.calls.append(argv[0])
        if self.hang is not None:
            self.hang.wait(5)
            return None
        return self.answer


def test_night_key_dims_while_off_and_is_normal_when_on_or_unknown(tmp_path, monkeypatch):
    run = RecordingRun()
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "label": "Night", "icon": "moon", "command": NIGHT_CMD},
        {"position": 1, "label": "Plain"}], toggles=ToggleSources(run=run))
    w = r.watcher
    mark = {}
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), lambda: mark.setdefault("on", len(dock.pictures)),
        lambda: setattr(w.state, "night", True), *idle(0.5),
        lambda: mark.setdefault("unknown", len(dock.pictures)),
        lambda: setattr(w, "state", dataclasses.replace(w.state, night=False,
                                                        available=False)), *idle(0.5),
        lambda: mark.setdefault("off", len(dock.pictures)),
        lambda: setattr(w.state, "available", True), *idle(0.5)])
    normal = _face(r, label="Night", icon="moon", command=NIGHT_CMD).tobytes()
    dimmed = dim(_face(r, label="Night", icon="moon", command=NIGHT_CMD)).tobytes()
    assert normal != dimmed
    assert _pics(dock, 0, 0, mark["on"]) == [dimmed]               # night light off
    assert _pics(dock, 0, mark["on"], mark["unknown"]) == [normal]  # on
    assert _pics(dock, 0, mark["unknown"], mark["off"]) == []       # unknown: still normal
    assert _pics(dock, 0, mark["off"]) == [dimmed]                  # off again
    assert len(_pics(dock, 1)) == 1                                 # the plain key: once
    assert run.calls == []                  # night comes from the desktop watcher


def test_image_and_face_keys_dim_but_live_keys_never(tmp_path, monkeypatch):
    toggles = FakeToggles()
    toggles.states["dnd"] = False
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "label": "DnD", "command": DND_CMD},
        {"position": 1, "image": "pic.png", "command": DND_CMD},
        {"position": 2, "live": "clock", "command": DND_CMD},
        {"position": 3, "label": "Plain", "command": "firefox"}], toggles=toggles)
    Image.new("RGB", (64, 64), (200, 120, 40)).save(r.cfg.base_dir / "pic.png")
    dock = PictureDock([], clock)
    r.render_all(dock, full=True)
    assert r._rendered[0].tobytes() == dim(_face(r, label="DnD")).tobytes()
    assert r._rendered[1].tobytes() == dim(_face(r, image="pic.png")).tobytes()
    assert r._rendered[2].tobytes() == render_live(
        "clock", live.values, style=r.cfg.style, key_px=128,
        nudge_x=control_mod.DISPLAY_CAL[0], nudge_y=control_mod.DISPLAY_CAL[1]).tobytes()
    assert r._rendered[3].tobytes() == _face(r, label="Plain").tobytes()
    assert toggles.wanted == {"dnd"}


def test_only_toggles_of_shown_keys_are_polled(tmp_path, monkeypatch):
    run = RecordingRun()
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "label": "Plain", "command": "firefox"},
        {"position": 1, "command": DND_CMD}],            # no picture: nothing to dim
        other=[{"position": 0, "label": "DnD", "command": DND_CMD}],
        toggles=ToggleSources(run=run))
    mark = {}
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), lambda: _time.sleep(0.2), lambda: mark.setdefault("before", list(run.calls)),
        lambda: write_current(tmp_path, "work"), *idle(2.5),
        lambda: _until(lambda: "omarchy-shell" in run.calls),
        lambda: mark.setdefault("after", list(run.calls))])
    assert mark["before"] == []
    assert set(mark["after"]) == {"omarchy-shell"}


def _until(cond, timeout=1.0):
    end = _time.monotonic() + timeout
    while _time.monotonic() < end and not cond():
        _time.sleep(0.01)


def test_pressing_a_toggle_key_or_control_re_reads_that_toggle(tmp_path, monkeypatch):
    toggles = FakeToggles()
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "label": "DnD", "command": DND_CMD},
        {"position": 1, "label": "Plain", "command": "firefox"}], toggles=toggles,
        controls=[{"name": "circle_2", "command": MIC_CMD}])
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), (1, True), (1, False), (2, True), (2, False),
        (0x1F, True), (0x1F, False), *idle(0.25)])
    assert ran == [DND_CMD, "firefox", MIC_CMD]
    assert toggles.refreshed == ["dnd", "mic"]


def test_hanging_toggle_source_does_not_delay_key_handling(tmp_path, monkeypatch):
    release = threading.Event()
    run = RecordingRun(hang=release)
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "label": "DnD", "command": DND_CMD},
        {"position": 1, "label": "Rec", "command": "omarchy-capture-screenrecording"}],
        toggles=ToggleSources(run=run))
    times = {}
    monkeypatch.setattr(r, "_dispatch", lambda key: times.setdefault("ran", _time.perf_counter()))
    try:
        _play_pictures(r, monkeypatch, PictureDock([], clock), [
            *idle(0.5), lambda: _until(lambda: len(run.calls) >= 2),
            lambda: times.setdefault("press", _time.perf_counter()),
            (1, True), (1, False), *idle(0.25)])
    finally:
        release.set()
    assert run.calls                                    # the sources really were hanging
    assert times["ran"] - times["press"] < 0.3


def test_toggle_change_does_not_draw_over_a_held_key(tmp_path, monkeypatch):
    toggles = FakeToggles()
    toggles.states["dnd"] = False
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "label": "DnD", "command": DND_CMD}], toggles=toggles)
    mark = {}
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), (1, True), lambda: mark.setdefault("down", len(dock.pictures)),
        lambda: toggles.states.update(dnd=True), *idle(0.5),
        lambda: mark.setdefault("up", len(dock.pictures)), (1, False), *idle(0.25)])
    assert ("set_position_color", 0, (255, 255, 255)) in dock.calls
    assert dock.pictures[mark["down"]:mark["up"]] == []            # white stays while held
    assert _pics(dock, 0, mark["up"]) == [_face(r, label="DnD").tobytes()]


def test_strip_screen_dims_by_the_control_above_it(tmp_path, monkeypatch):
    toggles = FakeToggles()
    toggles.states["mic"] = False                          # mic muted
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 15, "label": "One"}, {"position": 16, "label": "Mic"},
        {"position": 17, "label": "Knob", "command": "firefox"}], toggles=toggles,
        controls=[{"name": "circle_1", "command": "firefox"},
                  {"name": "circle_2", "command": MIC_CMD},
                  {"name": "knob_press", "command": MIC_CMD}])
    r.render_all(PictureDock([], clock), full=True)
    assert r._rendered[16].tobytes() == dim(_face(r, label="Mic")).tobytes()
    assert r._rendered[15].tobytes() == _face(r, label="One").tobytes()
    # a strip screen with its own command goes by that command
    assert r._rendered[17].tobytes() == _face(r, label="Knob").tobytes()
    assert toggles.wanted == {"mic"}


def test_mute_key_follows_the_volume_listener(tmp_path, monkeypatch):
    run = RecordingRun()
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "label": "Mute", "command": "omarchy-audio-output-volume mute-toggle"}],
        toggles=ToggleSources(run=run))
    live.values = dataclasses.replace(live.values, volume=(40, True))
    mark = {}
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), lambda: mark.setdefault("i", len(dock.pictures)),
        lambda: setattr(live, "values", dataclasses.replace(live.values, volume=(40, False))),
        *idle(0.5)])
    assert _pics(dock, 0, 0, mark["i"]) == [dim(_face(r, label="Mute")).tobytes()]
    assert _pics(dock, 0, mark["i"]) == [_face(r, label="Mute").tobytes()]
    assert live.wanted == {"volume"} and run.calls == []


# ---- folders -------------------------------------------------------------------
FOLDER_PAGES = [
    {"name": "main", "keys": [{"position": 0, "label": "Home"},
                              {"position": 1, "label": "Apps", "action": "folder:apps"},
                              {"position": 2, "label": "Nope", "action": "folder:missing"},
                              {"position": 3, "label": "Next", "action": "page:next"},
                              {"position": 4, "label": "Main", "action": "folder:main"},
                              {"position": 15, "label": "Strip"}]},
    {"name": "apps", "keys": [{"position": 0, "label": "Hidden"},
                              {"position": 1, "label": "Term"},
                              {"position": 2, "label": "Games", "action": "folder:games"}]},
    {"name": "games", "keys": [{"position": 1, "label": "Steam"},
                               {"position": 15, "label": "Own strip"}]},
]


def _folder_runner(tmp_path, monkeypatch, pages=FOLDER_PAGES):
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [])
    path = tmp_path / "sets" / "default" / "set.yaml"
    path.write_text(yaml.safe_dump({"settings": {"name": "Default"}, "pages": pages}))
    r.cfg = resolve_active(tmp_path).config
    r._cfg_mtime = r._watch_signature()
    r.by_pos = r._active_by_pos()
    return r, clock, path


def _tap(pos):
    kid = VSD_N1_5548_1002.position_to_key_id(pos)
    return [(kid, True), (kid, False)]


def _page(r):
    return r.cfg.pages[r.page_index].name


def _is_back(key):
    return (key.position, key.label, key.icon, key.color_name) == (0, "Back", "prev", "muted")


def test_folder_key_opens_the_folder_with_a_back_key(tmp_path, monkeypatch):
    r, clock, _ = _folder_runner(tmp_path, monkeypatch)
    seen = {}
    dock = _play(r, monkeypatch, clock, [
        *_tap(1),
        lambda: seen.update(page=_page(r), back=_is_back(r.by_pos[0]),
                            drawn=sorted(r._rendered)),
    ])
    assert seen == {"page": "apps", "back": True, "drawn": [0, 1, 2, 15]}
    assert ("set_position_color", 0, (255, 255, 255)) not in dock.calls    # no flash
    assert json.loads((tmp_path / "live" / "state.json").read_text())["page"] == "apps"


def test_back_key_returns_and_nested_back_goes_one_level_up(tmp_path, monkeypatch):
    r, clock, _ = _folder_runner(tmp_path, monkeypatch)
    pages = []
    note = lambda: pages.append(_page(r))       # noqa: E731
    _play(r, monkeypatch, clock, [*_tap(1), *_tap(2), note, *_tap(0), note, *_tap(0), note])
    assert pages == ["games", "apps", "main"]


def test_folder_to_a_missing_page_or_main_does_nothing(tmp_path, monkeypatch):
    r, clock, _ = _folder_runner(tmp_path, monkeypatch)
    _play(r, monkeypatch, clock, [*_tap(2), *_tap(4)])
    assert _page(r) == "main" and r.by_pos[0].label == "Home"


def test_page_next_on_main_stays_on_main_in_a_set_with_folders(tmp_path, monkeypatch):
    r, clock, _ = _folder_runner(tmp_path, monkeypatch)
    _play(r, monkeypatch, clock, [*_tap(3)])
    assert _page(r) == "main"


def test_folder_page_shows_the_main_strip_screens_it_has_none_for(tmp_path, monkeypatch):
    r, clock, _ = _folder_runner(tmp_path, monkeypatch)
    seen = []
    note = lambda: seen.append((_page(r), r.by_pos[15].label, 15 in r._rendered))  # noqa: E731
    _play(r, monkeypatch, clock, [*_tap(1), note, *_tap(2), note])
    assert seen == [("apps", "Strip", True), ("games", "Own strip", True)]


def test_reload_inside_a_folder_keeps_it_and_its_back_key(tmp_path, monkeypatch):
    r, clock, path = _folder_runner(tmp_path, monkeypatch)
    edited = [dict(p) for p in FOLDER_PAGES]
    edited[1] = {"name": "apps", "keys": [{"position": 1, "label": "Edited"}]}
    seen = {}
    _play(r, monkeypatch, clock, [
        *_tap(1),
        lambda: path.write_text(yaml.safe_dump({"settings": {"name": "Default"},
                                                "pages": edited})),
        *idle(2.5),
        lambda: seen.update(page=_page(r), back=_is_back(r.by_pos[0]),
                            label=r.by_pos[1].label),
    ])
    assert seen == {"page": "apps", "back": True, "label": "Edited"}


def test_remembered_folder_page_still_has_its_back_key(tmp_path, monkeypatch):
    r, clock, _ = _folder_runner(tmp_path, monkeypatch)
    seen = []
    note = lambda: seen.append((r.active_folder, _page(r), _is_back(r.by_pos[0])))  # noqa: E731
    _play(r, monkeypatch, clock, [
        *_tap(1),
        lambda: r._switch_set("set:work"), *idle(0.5), note,
        lambda: r._switch_set("set:default"), *idle(0.5), note,
        *_tap(0), note,
    ])
    assert seen == [("work", "main", False), ("default", "apps", True),
                    ("default", "main", False)]


def test_back_goes_to_main_once_the_holder_key_is_deleted(tmp_path, monkeypatch):
    r, clock, path = _folder_runner(tmp_path, monkeypatch)
    edited = [dict(p) for p in FOLDER_PAGES]
    edited[1] = {"name": "apps", "keys": [{"position": 1, "label": "Term"}]}   # no folder:games
    seen = []
    note = lambda: seen.append((_page(r), _is_back(r.by_pos[0])))   # noqa: E731
    _play(r, monkeypatch, clock, [
        *_tap(1), *_tap(2), note,
        lambda: path.write_text(yaml.safe_dump({"settings": {"name": "Default"},
                                                "pages": edited})),
        *idle(2.5), note,
        *_tap(0), note,
    ])
    assert seen == [("games", True), ("games", True), ("main", False)]


def test_runner_open_folder_and_back_directly(tmp_path, monkeypatch):
    r, clock, _ = _folder_runner(tmp_path, monkeypatch)
    assert r._open_folder("apps") is True and _page(r) == "apps"
    assert r._open_folder("missing") is False and _page(r) == "apps"
    assert r._back() is True and _page(r) == "main"
    assert r._back() is False and _page(r) == "main"     # main has no back


# ---- timer keys ----------------------------------------------------------------
from streamdock.timers import TimerState  # noqa: E402

TIMER_PAGES = [
    {"name": "main", "keys": [{"position": 0, "live": "timer", "timer_seconds": 300,
                               "label": "Tea", "command": "echo never"},
                              {"position": 1, "label": "Apps", "action": "folder:apps"},
                              {"position": 3, "label": "Sleep", "action": "sleep"},
                              {"position": 4, "live": "timer", "timer_seconds": 60,
                               "label": "Egg"}]},
    {"name": "apps", "keys": [{"position": 2, "live": "timer", "timer_seconds": 60,
                               "label": "Pasta"}]},
]


def _timer_runner(tmp_path, monkeypatch, pages=TIMER_PAGES):
    r, clock, path = _folder_runner(tmp_path, monkeypatch, pages)
    r._sync_timers()            # _folder_runner swaps the config in after __init__
    notified = []
    monkeypatch.setattr(control_mod, "notify_done",
                        lambda label: notified.append((label, clock[0])))
    return r, clock, path, notified


def _tstate(r, clock, page, pos):
    """The timer state of the key at ``pos`` on ``page`` (idle if never used)."""
    key = next(k for p in r.cfg.pages if p.name == page for k in p.keys if k.position == pos)
    kid = (r.active_folder, page, pos)
    return r.timers.state(kid, clock[0]) or TimerState.idle(control_mod.timer_length(key))


def _hold(pos):
    kid = VSD_N1_5548_1002.position_to_key_id(pos)
    return [(kid, True), *idle(1.0), (kid, False)]


def _alternating(pics):
    return len(pics) >= 3 and all(a != b for a, b in zip(pics, pics[1:])) \
        and all(a == c for a, c in zip(pics, pics[2:]))


def test_timer_tap_starts_pauses_and_resumes_and_never_runs_its_command(tmp_path, monkeypatch):
    r, clock, _, _ = _timer_runner(tmp_path, monkeypatch)
    ran = []
    monkeypatch.setattr(r, "_dispatch", lambda key: ran.append(key.command))
    seen = {}
    st = lambda: _tstate(r, clock, "main", 0)   # noqa: E731
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *_tap(0), *idle(10),
        lambda: seen.update(running=st()),
        *_tap(0),
        lambda: seen.update(paused=st()), *idle(10),
        lambda: seen.update(still=st()),
        *_tap(0), *idle(5),
        lambda: seen.update(resumed=st()),
    ])
    assert seen["running"].running and 289 < seen["running"].remaining < 291
    assert not seen["paused"].running
    assert seen["still"].remaining == seen["paused"].remaining      # frozen over 10 s
    assert seen["resumed"].running
    assert abs(seen["paused"].remaining - 5 - seen["resumed"].remaining) < 0.3
    assert ran == []


def test_timer_hold_resets_to_full_length_without_starting(tmp_path, monkeypatch):
    r, clock, _, _ = _timer_runner(tmp_path, monkeypatch)
    seen = {}
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *_tap(0), *idle(5), *_hold(0),
        lambda: seen.update(state=_tstate(r, clock, "main", 0)),
    ])
    assert seen["state"] == TimerState.idle(300)


def test_timer_done_notifies_once_and_flashes_until_pressed(tmp_path, monkeypatch):
    r, clock, _, notified = _timer_runner(tmp_path, monkeypatch)
    dock = PictureDock([], clock)
    mark = {}
    _play_pictures(r, monkeypatch, dock, [
        *_tap(4), lambda: mark.update(start=clock[0] - TICK),   # released one read ago
        *idle(61),
        lambda: mark.update(a=len(dock.pictures)), *idle(2),
        lambda: mark.update(b=len(dock.pictures)), *_tap(4),
        lambda: mark.update(c=len(dock.pictures), acked=_tstate(r, clock, "main", 4)),
        *idle(3), lambda: mark.update(d=len(dock.pictures)),
    ])
    assert [n[0] for n in notified] == ["Egg"]
    assert 60 <= notified[0][1] - mark["start"] <= 60.25
    assert _alternating(_pics(dock, 4, mark["a"], mark["b"]))
    assert mark["acked"] == TimerState.idle(60)
    assert _pics(dock, 4, mark["c"], mark["d"]) == []                  # flash stopped


def test_timer_in_a_folder_counts_while_main_is_shown(tmp_path, monkeypatch):
    r, clock, _, notified = _timer_runner(tmp_path, monkeypatch)
    dock = PictureDock([], clock)
    mark = {}
    _play_pictures(r, monkeypatch, dock, [
        *_tap(1), *_tap(2), lambda: mark.update(start=clock[0] - TICK),   # released one read ago
        *_tap(0),                                   # back to main
        lambda: mark.update(main=_page(r), a=len(dock.pictures)), *idle(61),
        lambda: mark.update(b=len(dock.pictures)),
        *_tap(1), *idle(2), lambda: mark.update(c=len(dock.pictures)),
    ])
    assert mark["main"] == "main"
    assert [n[0] for n in notified] == ["Pasta"]
    assert 60 <= notified[0][1] - mark["start"] <= 60.25
    assert _pics(dock, 2, mark["a"], mark["b"]) == []                  # off screen: not drawn
    assert _alternating(_pics(dock, 2, mark["b"], mark["c"]))         # flashing once shown


def test_two_timers_run_independently_in_the_loop(tmp_path, monkeypatch):
    r, clock, _, notified = _timer_runner(tmp_path, monkeypatch)
    seen = {}
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *_tap(0), *idle(2), *_tap(4), *idle(3), *_tap(0),
        lambda: seen.update(tea=_tstate(r, clock, "main", 0),
                            egg=_tstate(r, clock, "main", 4)),
    ])
    assert not seen["tea"].running and seen["egg"].running
    assert seen["tea"].remaining < 300 - 5 and 56 < seen["egg"].remaining < 58


def test_timer_keeps_counting_asleep_and_flashes_on_wake(tmp_path, monkeypatch):
    r, clock, _, notified = _timer_runner(tmp_path, monkeypatch)
    dock = PictureDock([], clock)
    mark = {}
    _play_pictures(r, monkeypatch, dock, [
        *_tap(4), *_tap(3),                          # start, then sleep
        lambda: mark.update(a=len(dock.pictures)), *idle(62),
        lambda: mark.update(b=len(dock.pictures), notified=list(notified)),
        *_tap(7),                                    # any press wakes
        *idle(2), lambda: mark.update(c=len(dock.pictures)),
    ])
    assert [n[0] for n in mark["notified"]] == ["Egg"]
    assert mark["b"] == mark["a"]                                      # nothing sent asleep
    assert _alternating(_pics(dock, 4, mark["b"], mark["c"]))


def test_timer_animation_is_at_most_4_fps_running_and_still_when_idle(tmp_path, monkeypatch):
    r, clock, _, _ = _timer_runner(tmp_path, monkeypatch)
    dock = PictureDock([], clock)
    mark = {}
    _play_pictures(r, monkeypatch, dock, [
        lambda: mark.update(a=len(dock.pictures)), *idle(10),
        lambda: mark.update(b=len(dock.pictures)), *_tap(0),
        lambda: mark.update(c=len(dock.pictures)), *idle(10),
        lambda: mark.update(d=len(dock.pictures)), *_tap(0),
        lambda: mark.update(e=len(dock.pictures)), *idle(10),
        lambda: mark.update(f=len(dock.pictures)),
    ])
    assert mark["b"] == mark["a"]                                      # idle: no frames
    running = _pics(dock, 0, mark["c"], mark["d"])
    assert 8 <= len(running) <= 11 and len(set(running)) == len(running)   # ~1 frame/s
    assert _max_per_second(dock, 0) <= 4
    assert mark["f"] == mark["e"]                                      # paused: no frames


def _max_per_second(dock, pos, start=0, end=None):
    """The most pictures sent to ``pos`` within any 1 s."""
    times = [t for p, t in dock.times[start:end] if p == pos]
    return max((sum(1 for u in times if t <= u < t + 1.0) for t in times), default=0)


def test_done_flash_is_at_most_2_frames_per_second(tmp_path, monkeypatch):
    r, clock, _, _ = _timer_runner(tmp_path, monkeypatch)
    dock = PictureDock([], clock)
    mark = {}
    _play_pictures(r, monkeypatch, dock, [
        *_tap(4), *idle(61), lambda: mark.update(a=len(dock.pictures)), *idle(4),
        lambda: mark.update(b=len(dock.pictures)),
    ])
    flash = _pics(dock, 4, mark["a"], mark["b"])
    assert 7 <= len(flash) <= 9 and _alternating(flash)                # 2/s over 4 s
    assert _max_per_second(dock, 4, mark["a"], mark["b"]) <= 2
    assert _max_per_second(dock, 4) <= 4


def test_timers_count_through_suspend(tmp_path, monkeypatch):
    r, clock, _, notified = _timer_runner(tmp_path, monkeypatch)
    slept = [0.0]               # suspend time: the timer clock moves, the loop's does not
    monkeypatch.setattr(control_mod, "timer_clock", lambda: clock[0] + slept[0])
    mark = {}
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *_tap(4), *idle(2),
        lambda: slept.__setitem__(0, 120.0),
        lambda: mark.update(notified=list(notified)),
    ])
    assert [n[0] for n in mark["notified"]] == ["Egg"]                 # on the next pass


def test_timer_clock_is_boottime_when_the_system_has_it():
    import time as real_time
    if not hasattr(real_time, "CLOCK_BOOTTIME"):
        pytest.skip("no CLOCK_BOOTTIME here")
    before = real_time.clock_gettime(real_time.CLOCK_BOOTTIME)
    now = control_mod.timer_clock()
    assert before <= now <= real_time.clock_gettime(real_time.CLOCK_BOOTTIME)


def test_tap_just_after_zero_finishes_and_notifies_the_timer(tmp_path, monkeypatch):
    r, clock, _, notified = _timer_runner(tmp_path, monkeypatch)
    tnow = [0.0]
    monkeypatch.setattr(control_mod, "timer_clock", lambda: tnow[0])
    key = r.by_pos[4]
    kid = r._timer_id(4, key)
    r.timers.press(kid, 60, 0.0)
    tnow[0] = 60.1                                  # ended; no loop pass has run due()
    r._timer_down[4] = 60.0
    r._timer_release(FakeDock(), 4, key)
    assert [n[0] for n in notified] == ["Egg"]
    assert r.timers.state(kid, 61.0) == TimerState.idle(60)            # the tap acknowledged it


def test_set_switch_or_reload_forgets_a_held_timer_press(tmp_path, monkeypatch):
    r, clock, _, _ = _timer_runner(tmp_path, monkeypatch)
    key = r.by_pos[4]
    kid = r._timer_id(4, key)
    r._timer_down[4] = 0.0                          # held when the app switched the set
    r._install_set(FakeDock(), r.active_folder, r.cfg, None, True)
    assert r._timer_down == {}
    monkeypatch.setattr(control_mod, "timer_clock", lambda: 100.0)
    r._timer_release(FakeDock(), 4, key)            # the release must not reset/start it
    assert r.timers.state(kid, 100.0) in (None, TimerState.idle(key.timer_seconds))


def test_timer_on_a_strip_screen_is_drawn_as_a_plain_face(tmp_path, monkeypatch):
    pages = [{"name": "main", "keys": [{"position": 15, "live": "timer", "label": "T"}]}]
    r, clock, _, _ = _timer_runner(tmp_path, monkeypatch, pages)
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [*idle(2)])
    assert _pics(dock, 15) == [_face(r, label="T").tobytes()]
    assert r._strip_timer_logged == {("default", 15)}                  # logged once
    assert r._timer_keys(dock) == {}


def test_changing_a_timers_length_resets_it_and_other_edits_keep_it(tmp_path, monkeypatch):
    r, clock, path, _ = _timer_runner(tmp_path, monkeypatch)
    seen = {}

    def edit(**changes):
        pages = yaml.safe_load(path.read_text())["pages"]
        pages[0]["keys"][0].update(changes)
        path.write_text(yaml.safe_dump({"settings": {"name": "Default"}, "pages": pages}))

    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *_tap(0), *idle(3),
        lambda: edit(label="Green tea"), *idle(3),
        lambda: seen.update(kept=_tstate(r, clock, "main", 0)),
        lambda: edit(timer_seconds=1200), *idle(3),
        lambda: seen.update(reset=_tstate(r, clock, "main", 0)),
    ])
    assert r.by_pos[0].label == "Green tea" and seen["kept"].running
    assert seen["reset"] == TimerState.idle(1200)


def test_timer_survives_a_device_reconnect(tmp_path, monkeypatch):
    r, clock, _, _ = _timer_runner(tmp_path, monkeypatch)
    _play_pictures(r, monkeypatch, PictureDock([], clock), [*_tap(0), *idle(2)])
    _play_pictures(r, monkeypatch, PictureDock([], clock), [*idle(2)])
    st = _tstate(r, clock, "main", 0)
    assert st.running and 295 < st.remaining < 297


def test_plan_event_timer_key_flashes_on_press_and_acts_on_release():
    k = KeyConfig(position=0, live="timer", command="echo never", action="page:next")
    assert plan_event(False, k, True, True) == (False, ["timer_down", "flash"])
    assert plan_event(False, k, False, True) == (False, ["timer", "restore"])


# ---- agents screen ---------------------------------------------------------------
from streamdock.live import AgentCounts  # noqa: E402

HERDR = json.dumps({"result": {"snapshot": {"focused_pane_id": "w1:p9", "agents": [
    {"agent_status": "working", "pane_id": "w1:p9", "focused": True},
    {"agent_status": "idle", "pane_id": "w1:p1", "focused": False},
    {"agent_status": "done", "pane_id": "w2:p1", "focused": False},
    {"agent_status": "blocked", "pane_id": "w2:p2", "focused": False}]}}})
NO_AGENTS = json.dumps({"result": {"snapshot": {"agents": []}}})
TERMINAL = ["omarchy-launch-or-focus", "ghostty", "omarchy-launch-terminal-herdr"]


def test_plan_event_agents_next_and_a_plain_agents_key_jump():
    nxt = key(action="agents:next")
    assert plan_event(False, nxt, True, True) == (False, ["flash", "agents"])
    assert plan_event(False, key(action="agents:next", command="x"), True, True) \
        == (False, ["flash", "dispatch", "agents"])
    assert plan_event(False, nxt, False, True) == (False, ["restore"])
    plain = key(live="agents")
    assert plan_event(False, plain, True, True) == (False, ["flash", "agents"])
    assert plan_event(False, plain, True, False) == (False, ["agents"])
    # an agents screen with its own command or action keeps it
    assert plan_event(False, key(live="agents", command="x"), True, True) \
        == (False, ["flash", "dispatch"])
    assert plan_event(False, key(live="agents", action="page:next"), True, True) \
        == (False, ["page"])


def test_agent_jump_focuses_the_pane_then_the_terminal():
    argv = control_mod.agent_jump_argv("w2:p2")
    assert argv[:2] == ["sh", "-c"]
    script = argv[2]
    assert script.startswith("timeout 1 herdr agent focus w2:p2 ")      # at most 1 s
    assert script.index("herdr agent focus w2:p2") < script.index(" ".join(TERMINAL))
    assert control_mod.agent_jump_argv(None)[2] == "exec " + " ".join(TERMINAL)
    assert "'w 1;x'" in control_mod.agent_jump_argv("w 1;x")[2]       # quoted


class AgentsLive(FakeLive):
    def __init__(self, text=HERDR, fetched=None):
        super().__init__()
        self.text, self.fetched, self.reads = text, fetched, 0

    def agents_text(self):
        return self.text

    def read_agents(self):
        self.reads += 1
        return self.fetched


def _agents_runner(tmp_path, monkeypatch, keys, live):
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, keys, live=live)
    launched = []
    monkeypatch.setattr(control_mod, "_launch_detached", lambda argv: launched.append(argv))
    return r, ran, clock, launched


def _scripts(launched):
    return [argv[2] for argv in launched]


def test_agents_key_without_command_jumps_and_presses_cycle(tmp_path, monkeypatch):
    live = AgentsLive()
    r, ran, clock, launched = _agents_runner(
        tmp_path, monkeypatch, [{"position": 0, "live": "agents"}], live)
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(0), lambda: _until(lambda: not r._agent_thread.is_alive()),
        *_tap(0), lambda: _until(lambda: not r._agent_thread.is_alive()), *idle(0.25)])
    assert ran == [] and live.reads == 0                 # the latest snapshot, no extra call
    first, second = _scripts(launched)
    assert "agent focus w2:p2" in first and first.endswith(" ".join(TERMINAL))
    assert "agent focus w2:p1" in second           # the pane just focused is skipped


def test_agents_next_with_no_agents_still_focuses_the_terminal(tmp_path, monkeypatch):
    live = AgentsLive(text=NO_AGENTS)
    r, ran, clock, launched = _agents_runner(tmp_path, monkeypatch, [
        {"position": 0, "label": "Next", "action": "agents:next"}], live)
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(0), lambda: _until(lambda: launched), *idle(0.25)])
    assert _scripts(launched) == ["exec " + " ".join(TERMINAL)]


def test_agents_next_without_a_fresh_snapshot_reads_herdr_off_the_loop(tmp_path, monkeypatch):
    live = AgentsLive(text=None, fetched=HERDR)
    r, ran, clock, launched = _agents_runner(tmp_path, monkeypatch, [
        {"position": 0, "label": "Next", "action": "agents:next"}], live)
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(0), lambda: _until(lambda: launched), *idle(0.25)])
    assert live.reads == 1 and "agent focus w2:p2" in _scripts(launched)[0]
    live.fetched = None                                  # herdr missing: terminal only
    launched.clear()
    r._agents_next().join(1)
    assert _scripts(launched) == ["exec " + " ".join(TERMINAL)]


def test_control_with_agents_next_jumps(tmp_path, monkeypatch):
    live = AgentsLive()
    r, ran, clock, launched = _agents_runner(tmp_path, monkeypatch, [], live)
    r._handle_control(KeyConfig(position=-1, action="agents:next"))
    r._agent_thread.join(1)
    assert "agent focus w2:p2" in _scripts(launched)[0]


def _agents_values(live, working, waiting):
    return lambda: setattr(live, "values", dataclasses.replace(
        live.values, agents=AgentCounts(working=working, waiting=waiting, ready=[])))


def test_agents_screen_animates_only_while_working_or_waiting(tmp_path, monkeypatch):
    live = AgentsLive()
    live.values = dataclasses.replace(live.values, agents=AgentCounts(0, 0, []))
    r, ran, clock, launched = _agents_runner(
        tmp_path, monkeypatch, [{"position": 0, "live": "agents"},
                                {"position": 1, "label": "Plain"}], live)
    dock = PictureDock([], clock)
    mark = {}
    m = lambda name: lambda: mark.update({name: len(dock.pictures)})   # noqa: E731
    _play_pictures(r, monkeypatch, dock, [
        m("a"), *idle(3), m("b"),                        # all quiet: still
        _agents_values(live, 2, 0), *idle(4), m("c"),    # working: spinner
        _agents_values(live, 2, 1), *idle(4), m("d"),    # waiting too: pulse
        _agents_values(live, 0, 0), *idle(0.5), m("e"), *idle(3), m("f")])
    assert _pics(dock, 0, mark["a"], mark["b"]) == []
    spin = _pics(dock, 0, mark["b"], mark["c"])
    assert 12 <= len(spin) <= 17 and len(set(spin)) == 8       # 8 arc positions, ~4/s
    pulse = _pics(dock, 0, mark["c"], mark["d"])
    assert len(pulse) >= 8 and not set(pulse) & set(spin)
    assert _max_per_second(dock, 0) <= 4
    assert _pics(dock, 0, mark["e"], mark["f"]) == []           # quiet again: still
    assert _pics(dock, 1, mark["a"]) == []                      # nothing else moves
    assert live.wanted == {"agents"}


def test_agents_screen_is_still_while_asleep_and_never_drawn_over_a_held_press(
        tmp_path, monkeypatch):
    live = AgentsLive()
    live.values = dataclasses.replace(live.values, agents=AgentCounts(1, 1, []))
    r, ran, clock, launched = _agents_runner(tmp_path, monkeypatch, [
        {"position": 0, "live": "agents", "command": "echo held"},
        {"position": 1, "label": "Zz", "action": "sleep"}], live)
    dock = PictureDock([], clock)
    mark = {}
    m = lambda name: lambda: mark.update({name: len(dock.pictures)})   # noqa: E731
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), (1, True), m("down"), *idle(2), m("up"), (1, False), *idle(0.5),
        *_tap(1), m("asleep"), *idle(3), m("woken")])
    assert _pics(dock, 0, mark["down"], mark["up"]) == []      # the flash stays
    assert mark["woken"] == mark["asleep"]                      # nothing while asleep
    assert ran == ["echo held"] and launched == []


def test_hanging_herdr_does_not_delay_key_handling(tmp_path, monkeypatch):
    release = threading.Event()
    calls = []

    def hang(argv):
        calls.append(argv[0])
        release.wait(5)
        return None
    live = LiveSources(run=hang)
    r, ran, clock, launched = _agents_runner(tmp_path, monkeypatch, [
        {"position": 0, "live": "agents"},
        {"position": 1, "label": "Go", "command": "echo go"}], live)
    times = {}
    monkeypatch.setattr(r, "_dispatch", lambda key: times.setdefault("ran", _time.perf_counter()))
    try:
        _play_pictures(r, monkeypatch, PictureDock([], clock), [
            *idle(0.5), lambda: times.setdefault("press", _time.perf_counter()),
            *_tap(0), *_tap(1), *idle(0.25)])
    finally:
        release.set()
        r._agent_thread.join(2)          # its launch is still the fake one
    assert "herdr" in calls                              # herdr really was hanging
    assert times["ran"] - times["press"] < 0.3


def test_a_press_during_a_running_jump_is_dropped(tmp_path, monkeypatch):
    release = threading.Event()

    class SlowLive(AgentsLive):
        def read_agents(self):
            self.reads += 1
            release.wait(2)                  # herdr slow to answer
            return HERDR
    live = SlowLive(text=None)
    r, ran, clock, launched = _agents_runner(tmp_path, monkeypatch, [
        {"position": 0, "label": "Next", "action": "agents:next"}], live)
    try:
        first = r._agents_next()
        second = r._agents_next()
        assert second is first and live.reads <= 1
    finally:
        release.set()
        first.join(2)
    assert len(launched) == 1 and live.reads == 1


# ---- About this pad: connected_since / service_started ------------------------

def test_service_started_is_set_once_at_start(tmp_path, monkeypatch):
    before = _time.time()
    r, w, ran, clock = _desktop_runner(tmp_path, monkeypatch)
    started = r.service_started
    assert before <= started <= _time.time()
    r._write_state()
    assert _state(r)["service_started"] == started
    _play(r, monkeypatch, clock, idle(1))
    assert _state(r)["service_started"] == started


def test_connected_since_set_on_connect_and_cleared_on_disconnect(tmp_path, monkeypatch):
    r, w, ran, clock = _desktop_runner(tmp_path, monkeypatch)
    wall = [1700000000.0]
    monkeypatch.setattr(control_mod, "time", types.SimpleNamespace(
        monotonic=lambda: clock[0], time=lambda: wall[0], sleep=lambda s: None))
    r._write_state(connected=False)
    assert _state(r)["connected_since"] is None
    seen = []

    def later():                       # a state write mid-session keeps the start
        wall[0] += 60
        r._write_state(asleep=False)
        seen.append(_state(r))
    _play(r, monkeypatch, clock, idle(0.5) + [later] + idle(0.5))
    assert seen[0]["connected"] is True and seen[0]["connected_since"] == 1700000000.0
    after = _state(r)
    assert after["connected"] is False and after["connected_since"] is None
    wall[0] = 1700000500.0             # reconnect: a fresh start time
    _play(r, monkeypatch, clock, [lambda: seen.append(_state(r))])
    assert seen[1]["connected_since"] == 1700000500.0


# ---- press and hold ---------------------------------------------------------------
HOLD_PAGES = [
    {"name": "main", "keys": [
        {"position": 0, "label": "A", "command": "tap-a", "hold_command": "hold-a"},
        {"position": 1, "label": "B", "hold_command": "hold-b"},
        {"position": 2, "label": "C", "command": "tap-c", "hold_action": "page:two"},
        {"position": 3, "live": "timer", "timer_seconds": 60, "label": "T",
         "hold_command": "hold-t"},
        {"position": 4, "label": "Plain", "command": "plain"},
        {"position": 5, "label": "S", "action": "sleep", "hold_command": "hold-s"},
        {"position": 6, "label": "HS", "command": "tap-6", "hold_action": "sleep"},
    ]},
    {"name": "two", "keys": [{"position": 0, "label": "Z"}]},
]


def _hold_runner(tmp_path, monkeypatch, controls=None):
    r, clock, path = _folder_runner(tmp_path, monkeypatch, HOLD_PAGES)
    ran = []
    monkeypatch.setattr(r, "_dispatch", lambda key: ran.append(key.command))
    if controls:
        r.cfg.controls = {n: key_from_dict({"position": -1, **c}) for n, c in controls.items()}
    return r, clock, ran


def _press(pos):
    return [(VSD_N1_5548_1002.position_to_key_id(pos), True)]


def _release(pos):
    return [(VSD_N1_5548_1002.position_to_key_id(pos), False)]


def test_plan_event_hold_key_presses_and_releases():
    k = KeyConfig(position=3, command="tap", hold_command="long")
    assert plan_event(False, k, True, True) == (False, ["hold_down", "flash"])
    assert plan_event(False, k, False, True) == (False, ["tap", "restore"])
    k = KeyConfig(position=3, hold_action="page:next")
    assert plan_event(False, k, True, True) == (False, ["hold_down", "flash"])
    plain = KeyConfig(position=3, command="tap")
    assert plan_event(False, plain, True, True) == (False, ["flash", "dispatch"])
    assert plan_event(False, plain, False, True) == (False, ["restore"])
    timer = KeyConfig(position=3, live="timer", hold_command="x")
    assert plan_event(False, timer, True, True) == (False, ["timer_down", "flash"])
    strip = KeyConfig(position=15, command="tap", hold_command="x")
    assert plan_event(False, strip, True, True) == (False, ["flash", "dispatch"])


def test_short_press_runs_only_the_tap_command(tmp_path, monkeypatch):
    r, clock, ran = _hold_runner(tmp_path, monkeypatch)
    _play(r, monkeypatch, clock, [*_press(0), *idle(0.25), *_release(0), *idle(1.0)])
    assert ran == ["tap-a"]


def test_held_key_runs_the_hold_once_and_the_release_nothing(tmp_path, monkeypatch):
    r, clock, ran = _hold_runner(tmp_path, monkeypatch)
    seen = []
    dock = _play(r, monkeypatch, clock, [
        *_press(0), *idle(0.25), lambda: seen.append(list(ran)),
        *idle(0.5), lambda: seen.append(list(ran)),
        *idle(1.0), lambda: seen.append(list(ran)),
        *_release(0), *idle(0.5)])
    assert seen == [[], ["hold-a"], ["hold-a"]]
    assert ran == ["hold-a"]
    # the face is back after the release
    # white once (the press); the hold brings the face back before the release
    i = dock.calls.index(("set_position_color", 0, (255, 255, 255)))
    assert dock.calls.count(("set_position_color", 0, (255, 255, 255))) == 1
    assert ("set_position_image", 0) in dock.calls[i:]
    assert [c for c in dock.calls if c[0] != "clear_all"][-1] == ("set_position_image", 0)  # restored


def test_hold_only_key_does_nothing_on_a_short_press(tmp_path, monkeypatch):
    r, clock, ran = _hold_runner(tmp_path, monkeypatch)
    dock = _play(r, monkeypatch, clock, [*_tap(1), *idle(1.0)])
    assert ran == []
    assert [c for c in dock.calls if c[0] != "clear_all"][-1] == ("set_position_image", 1)  # restored


def test_hold_only_key_fires_when_held(tmp_path, monkeypatch):
    r, clock, ran = _hold_runner(tmp_path, monkeypatch)
    _play(r, monkeypatch, clock, [*_press(1), *idle(0.75), *_release(1)])
    assert ran == ["hold-b"]


def test_hold_action_changes_the_page_at_half_a_second(tmp_path, monkeypatch):
    r, clock, ran = _hold_runner(tmp_path, monkeypatch)
    seen = []
    _play(r, monkeypatch, clock, [
        *_press(2), *idle(0.25), lambda: seen.append(_page(r)),
        *idle(0.5), lambda: seen.append(_page(r)),
        *_release(2), *idle(0.25), lambda: seen.append(_page(r))])
    assert seen == ["main", "two", "two"]
    assert ran == []            # no tap command either


def test_timer_key_ignores_hold_fields(tmp_path, monkeypatch):
    r, clock, ran = _hold_runner(tmp_path, monkeypatch)
    _play(r, monkeypatch, clock, [*_press(3), *idle(0.75), *_release(3)])
    assert ran == []


def test_key_without_hold_fires_on_press_as_before(tmp_path, monkeypatch):
    r, clock, ran = _hold_runner(tmp_path, monkeypatch)
    seen = []
    _play(r, monkeypatch, clock, [*_press(4), lambda: seen.append(list(ran))])
    assert seen == [["plain"]]


def test_set_switch_while_held_clears_the_pending_hold(tmp_path, monkeypatch):
    r, clock, ran = _hold_runner(tmp_path, monkeypatch)
    _play(r, monkeypatch, clock, [
        *_press(0), *idle(0.25),
        lambda: r._install_set(FakeDock(), r.active_folder, r.cfg, None, False),
        *idle(1.0), *_release(0), *idle(0.25)])
    assert ran == []


def test_page_change_and_sleep_while_held_clear_the_pending_hold(tmp_path, monkeypatch):
    r, clock, ran = _hold_runner(tmp_path, monkeypatch)
    _play(r, monkeypatch, clock, [
        *_press(0), *idle(0.25), lambda: r._show_page(1),
        *idle(1.0), *_release(0), *idle(0.25)])
    assert ran == []
    r, clock, ran = _hold_runner(tmp_path, monkeypatch)
    _play(r, monkeypatch, clock, [
        *_press(0), *idle(0.25), lambda: setattr(r, "asleep", True),
        *idle(1.0), *_release(0), *idle(0.25)])
    assert ran == []


def _nothing_drawn_after_sleep(dock):
    names = [c[0] for c in dock.calls]
    assert "sleep_display" in names
    after = dock.calls[len(names) - names[::-1].index("sleep_display"):]
    assert not [c for c in after if c[0].startswith("set_position")]


def test_sleep_key_with_hold_taps_to_sleep_and_holds_for_its_hold(tmp_path, monkeypatch):
    r, clock, ran = _hold_runner(tmp_path, monkeypatch)
    dock = _play(r, monkeypatch, clock, [*_tap(5), *idle(0.25)])
    assert r.asleep is True and ran == []
    _nothing_drawn_after_sleep(dock)
    r, clock, ran = _hold_runner(tmp_path, monkeypatch)
    _play(r, monkeypatch, clock, [*_press(5), *idle(0.75), *_release(5)])
    assert r.asleep is False and ran == ["hold-s"]


def test_hold_action_sleep_sleeps_without_drawing_after(tmp_path, monkeypatch):
    r, clock, ran = _hold_runner(tmp_path, monkeypatch)
    dock = _play(r, monkeypatch, clock, [*_press(6), *idle(0.75), *_release(6), *idle(0.25)])
    assert r.asleep is True and ran == []
    _nothing_drawn_after_sleep(dock)


def test_controls_with_hold_still_work_while_the_pad_sleeps(tmp_path, monkeypatch):
    ctl = {"circle_1": {"command": "c1", "hold_command": "c1-hold"}}
    r, clock, ran = _hold_runner(tmp_path, monkeypatch, ctl)
    r.asleep = True
    _play(r, monkeypatch, clock, [
        *_ctl("circle_1", True), *idle(0.25), *_ctl("circle_1", False), *idle(0.25),
        *_ctl("circle_1", True), *idle(0.75), *_ctl("circle_1", False), *idle(0.25)])
    assert ran == ["c1", "c1-hold"]


def _ctl(name, down):
    from streamdock.device import CONTROL_IDS
    kid = next(k for k, v in CONTROL_IDS.items() if v == name)
    return [(kid, down)]


def test_circle_and_knob_press_hold(tmp_path, monkeypatch):
    ctl = {"circle_1": {"command": "c1", "hold_command": "c1-hold"},
           "knob_press": {"hold_command": "kp-hold"},
           "knob_cw": {"command": "up", "hold_command": "never"}}
    r, clock, ran = _hold_runner(tmp_path, monkeypatch, ctl)
    seen = []
    _play(r, monkeypatch, clock, [
        *_ctl("circle_1", True), *idle(0.25), *_ctl("circle_1", False), *idle(0.25),
        lambda: seen.append(list(ran)),
        *_ctl("circle_1", True), *idle(0.75), *_ctl("circle_1", False), *idle(0.25),
        lambda: seen.append(list(ran)),
        *_ctl("knob_press", True), *idle(0.75), lambda: seen.append(list(ran)),
        *_ctl("knob_press", False), *idle(0.25),
        *_ctl("knob_cw", False), lambda: seen.append(list(ran))])
    assert seen == [["c1"], ["c1", "c1-hold"], ["c1", "c1-hold", "kp-hold"],
                    ["c1", "c1-hold", "kp-hold", "up"]]


# ---- one agent per key (live: agent) -----------------------------------------------
from streamdock.live import AgentInfo, parse_agent_slots  # noqa: E402


def _slots_text(*agents):
    """A herdr snapshot with (pane, status) agents (made-up values)."""
    return json.dumps({"result": {"snapshot": {"agents": [
        {"agent": "claude", "agent_status": s, "pane_id": p, "focused": False,
         "terminal_title_stripped": f"Task {p}"} for p, s in agents]}}})


SLOTS_A = _slots_text(("w1:p1", "blocked"), ("w1:p2", "working"), ("w1:p3", "idle"))


def test_agent_slot_round_trips_and_defaults_to_1():
    k = key_from_dict({"position": 2, "live": "agent", "agent_slot": 3})
    assert k.agent_slot == 3
    assert key_to_dict(k) == {"position": 2, "live": "agent", "agent_slot": 3}
    assert key_from_dict(key_to_dict(k)) == k
    for bad in (None, 0, 16, -1, "x"):
        entry = {"position": 2, "live": "agent"}
        if bad is not None:
            entry["agent_slot"] = bad
        assert key_from_dict(entry).agent_slot == 1
    assert key_from_dict({"position": 2, "agent_slot": "x"}).agent_slot is None
    assert "agent_slot" not in key_to_dict(key_from_dict({"position": 2, "label": "a"}))
    held = key_from_dict({"position": 2, "live": "agent", "agent_slot": 2,
                          "hold_command": "h"})
    assert key_to_dict(held)["hold_command"] == "h" and held.agent_slot == 2


def test_plan_event_plain_agent_key_jumps_one_with_a_command_runs_it():
    assert plan_event(False, key(live="agent"), True, True) == (False, ["flash", "agent"])
    assert plan_event(False, key(live="agent", command="x"), True, True) \
        == (False, ["flash", "dispatch"])
    assert plan_event(False, key(live="agent", action="page:next"), True, True) \
        == (False, ["page"])


class SlotsLive(AgentsLive):
    def __init__(self, text=SLOTS_A):
        super().__init__(text=text)
        self.values = dataclasses.replace(self.values, agent_list=parse_agent_slots(text))


def _slot_keys(*slots, **extra):
    return [{"position": i, "live": "agent", "agent_slot": s, **extra}
            for i, s in enumerate(slots)]


def test_agent_press_focuses_the_shown_pane_even_if_it_moved(tmp_path, monkeypatch):
    live = SlotsLive()
    r, ran, clock, launched = _agents_runner(tmp_path, monkeypatch, _slot_keys(1, 2), live)
    # drawn: slot 1 = w1:p1 (blocked), slot 2 = w1:p2 (working). Then w1:p1 is
    # answered and works, so a fresh snapshot moves it to slot 2.
    moved = _slots_text(("w1:p2", "working"), ("w1:p1", "working"), ("w1:p3", "idle"))
    wait = lambda: _until(lambda: not r._agent_thread.is_alive())   # noqa: E731
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), lambda: (setattr(live, "text", moved)), *_tap(0), wait, *idle(0.1)])
    assert r._agent_shown == {0: "w1:p1", 1: "w1:p2"}
    assert len(launched) == 1 and "agent focus w1:p1 " in _scripts(launched)[0]
    assert ran == [] and live.reads == 0


def test_agent_press_with_the_shown_pane_gone_focuses_the_slots_agent(tmp_path, monkeypatch):
    live = SlotsLive()
    r, ran, clock, launched = _agents_runner(tmp_path, monkeypatch, _slot_keys(1), live)
    gone = _slots_text(("w2:p1", "done"), ("w1:p3", "idle"))
    wait = lambda: _until(lambda: not r._agent_thread.is_alive())   # noqa: E731
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), lambda: (setattr(live, "text", gone)), *_tap(0), wait, *idle(0.1)])
    assert "agent focus w2:p1 " in _scripts(launched)[0]


def test_agent_press_without_a_fresh_snapshot_asks_herdr_off_the_loop(tmp_path, monkeypatch):
    live = SlotsLive()
    r, ran, clock, launched = _agents_runner(tmp_path, monkeypatch, _slot_keys(2), live)
    live.text, live.fetched = None, SLOTS_A
    wait = lambda: _until(lambda: not r._agent_thread.is_alive())   # noqa: E731
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(0), wait, *idle(0.1)])
    assert live.reads == 1 and "agent focus w1:p2 " in _scripts(launched)[0]


def test_agent_press_on_an_empty_slot_focuses_nothing(tmp_path, monkeypatch):
    live = SlotsLive()
    r, ran, clock, launched = _agents_runner(tmp_path, monkeypatch, _slot_keys(5), live)
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(0), lambda: _until(lambda: r._agent_thread is None
                                              or not r._agent_thread.is_alive()),
        *idle(0.1)])
    assert r._agent_shown == {0: None}
    assert launched == []


def test_agent_key_with_its_own_command_runs_it(tmp_path, monkeypatch):
    live = SlotsLive()
    r, ran, clock, launched = _agents_runner(
        tmp_path, monkeypatch, _slot_keys(1, command="echo mine"), live)
    _play_pictures(r, monkeypatch, PictureDock([], clock), [*idle(0.25), *_tap(0), *idle(0.25)])
    assert ran == ["echo mine"] and launched == [] and r._agent_thread is None


def test_agent_screen_animates_by_its_slot_and_rests_asleep(tmp_path, monkeypatch):
    live = SlotsLive()          # slot 1 blocked (pulse), 2 working (spin), 3 idle (still)
    r, ran, clock, launched = _agents_runner(tmp_path, monkeypatch, [
        *_slot_keys(1, 2, 3), {"position": 4, "label": "Zz", "action": "sleep"}], live)
    dock = PictureDock([], clock)
    mark = {}
    m = lambda name: lambda: mark.update({name: len(dock.pictures)})   # noqa: E731
    _play_pictures(r, monkeypatch, dock, [
        m("a"), *idle(3), m("b"), lambda: mark.update(wanted=live.wanted),
        *_tap(4), m("asleep"), *idle(3), m("woken")])
    assert len(set(_pics(dock, 0, mark["a"], mark["b"]))) > 1      # pulse
    assert len(set(_pics(dock, 1, mark["a"], mark["b"]))) == 8     # spinner
    assert len(_pics(dock, 2, mark["a"], mark["b"])) <= 1          # idle: drawn once
    for pos in (0, 1):
        assert _max_per_second(dock, pos) <= 4
    assert mark["woken"] == mark["asleep"]                          # nothing while asleep
    assert mark["wanted"] == {"agent"}


def test_agent_key_with_a_hold_command_taps_to_jump_and_holds_to_run(tmp_path, monkeypatch):
    live = SlotsLive()
    r, ran, clock, launched = _agents_runner(
        tmp_path, monkeypatch, _slot_keys(1, hold_command="echo held"), live)
    wait = lambda: _until(lambda: r._agent_thread is not None   # noqa: E731
                          and not r._agent_thread.is_alive())
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(0), wait, *_press(0), *idle(1), *_release(0), *idle(0.25)])
    assert ran == ["echo held"]
    assert len(launched) == 1 and "agent focus w1:p1 " in _scripts(launched)[0]


def test_agent_empty_slot_redraws_when_herdr_comes_and_goes(tmp_path, monkeypatch):
    live = SlotsLive()
    live.values = dataclasses.replace(live.values, agent_list=None)     # herdr down: "--"
    r, ran, clock, launched = _agents_runner(tmp_path, monkeypatch, _slot_keys(5), live)
    two = parse_agent_slots(_slots_text(("w1:p1", "idle"), ("w1:p2", "idle")))
    dock = PictureDock([], clock)
    mark = {}
    m = lambda name: lambda: mark.update({name: len(dock.pictures)})   # noqa: E731
    setv = lambda v: lambda: setattr(live, "values", dataclasses.replace(  # noqa: E731
        live.values, agent_list=v))
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), m("a"), setv(two), *idle(0.5), m("b"),
        setv(None), *idle(0.5), m("c")])
    down = _pics(dock, 0, 0, mark["a"])
    up = _pics(dock, 0, mark["a"], mark["b"])
    again = _pics(dock, 0, mark["b"], mark["c"])
    assert len(down) == 1 and len(up) == 1 and len(again) == 1   # "--" -> "—" -> "--"
    assert up[0] != down[0] and again[0] == down[0]


# ---- agents from several machines --------------------------------------------------
from streamdock.live import merge_snapshots  # noqa: E402
from streamdock.sets import MachineRef  # noqa: E402


def test_jump_argv_remote_uses_machine():
    argv = control_mod.agent_jump_argv("box-a/w2:p3")
    assert "timeout --kill-after=1 4 herdr --machine box-a agent focus w2:p3 " in argv[2]
    # Another machine's pane shows in a window attached to that machine's herdr
    # (one per machine, focused again on the next press), not in the local one.
    assert argv[2].endswith(control_mod.remote_terminal_cmd("box-a"))
    assert " ".join(TERMINAL) not in argv[2]
    local = control_mod.agent_jump_argv("w2:p3")[2]
    assert local.endswith(" ".join(TERMINAL))
    assert "timeout 1 herdr agent focus w2:p3 " in control_mod.agent_jump_argv("w2:p3")[2]


def test_remote_terminal_opens_that_machines_herdr(tmp_path, monkeypatch):
    """The window for box-a is found by its app id, else launched attached to
    the ssh target herdr saved for box-a (the label when herdr has none)."""
    import os
    import subprocess as sp
    bindir = tmp_path / "bin"
    bindir.mkdir()
    log = tmp_path / "log"
    (bindir / "herdr").write_text(
        "#!/bin/sh\nprintf 'id1\\tbox-a\\tuser@host-a\\tdefault\\tenabled\\n'\n")
    (bindir / "omarchy-launch-or-focus").write_text(
        f"#!/bin/sh\nprintf '%s\\n' \"$1\" \"$2\" > {log}\n")
    for f in bindir.iterdir():
        f.chmod(0o755)
    env = {"PATH": f"{bindir}{os.pathsep}/usr/bin:/bin"}
    sp.run(["sh", "-c", control_mod.remote_terminal_cmd("box-a")], env=env, check=True)
    assert log.read_text().splitlines() == [
        "herdr-box-a",
        "uwsm-app -- xdg-terminal-exec --app-id=herdr-box-a herdr --remote user@host-a"]
    sp.run(["sh", "-c", control_mod.remote_terminal_cmd("box-b")], env=env, check=True)
    assert log.read_text().splitlines()[1].endswith("herdr --remote box-b")


def test_same_pane_id_on_two_machines_are_two_slots_and_jump_apart(tmp_path, monkeypatch):
    two = merge_snapshots({"local": _slots_text(("w1:p1", "blocked")),
                           "box-a": _slots_text(("w1:p1", "blocked"))},
                          {"local": "", "box-a": "a"})
    live = SlotsLive(text=two)
    assert [(a.pane, a.machine) for a in live.values.agent_list] \
        == [("w1:p1", ""), ("box-a/w1:p1", "a")]
    r, ran, clock, launched = _agents_runner(tmp_path, monkeypatch, _slot_keys(1, 2), live)
    wait = lambda: _until(lambda: not r._agent_thread.is_alive())   # noqa: E731
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(0), wait, *_tap(1), wait, *idle(0.1)])
    local, remote = _scripts(launched)
    assert "timeout 1 herdr agent focus w1:p1 " in local
    assert "herdr --machine box-a agent focus w1:p1 " in remote


def test_runner_hands_pad_machines_to_live_sources_and_follows_changes(tmp_path):
    a = create_set(tmp_path, "A", None)
    write_current(tmp_path, a)
    (tmp_path / "pad.yaml").write_text("agent_machines: [local, box-a=a]\n")
    live = FakeLive()
    r = Runner(resolve_active(tmp_path).config, sets_root=tmp_path,
               mirror=LiveMirror(tmp_path / "live"), live=live, verbose=False)
    assert live.machines == [MachineRef("local", ""), MachineRef("box-a", "a")]
    (tmp_path / "pad.yaml").write_text("agent_machines: [local, box-a=a, box-b=b]\n")
    r._maybe_reload_config(FakeDock(), now=1e9, asleep=True)
    assert live.machines[-1] == MachineRef("box-b", "b") and len(live.machines) == 3


# ---- warnings screen -------------------------------------------------------------
def test_plan_event_warnings_key_jumps_one_with_a_command_runs_it():
    assert plan_event(False, key(live="agent_warnings"), True, True) \
        == (False, ["flash", "warnings"])
    assert plan_event(False, key(live="agent_warnings", command="x"), True, True) \
        == (False, ["flash", "dispatch"])
    assert plan_event(False, key(live="agent_warnings", action="page:next"), True, True) \
        == (False, ["page"])


def test_warnings_press_jumps_to_first_and_empty_does_nothing(tmp_path, monkeypatch):
    live = FakeLive()
    live.values = dataclasses.replace(live.values, warnings=["box-a/w1:p2", "w1:p1"],
                                      agent_list=_at_rest("box-a/w1:p2", "w1:p1"))
    r, ran, clock, launched = _agents_runner(
        tmp_path, monkeypatch, [{"position": 0, "live": "agent_warnings"}], live)
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(0), *idle(0.1),
        lambda: setattr(live, "values", dataclasses.replace(live.values, warnings=[])),
        *idle(0.1), *_tap(0), *idle(0.1),
        lambda: setattr(live, "values", dataclasses.replace(live.values, warnings=None)),
        *idle(0.1), *_tap(0), *idle(0.1)])
    assert launched == [control_mod.agent_jump_argv("box-a/w1:p2")]
    assert "--machine box-a agent focus w1:p2 " in _scripts(launched)[0]
    assert ran == [] and live.wanted == {"agent_warnings"}


def _at_rest(*panes, status="idle"):
    return [AgentInfo(p, "claude", "t", status) for p in panes]


class FilteringLive(FakeLive):
    """Filters its warnings in snapshot(), as LiveSources does."""

    def snapshot(self):
        from streamdock.live import current_warnings
        values = super().snapshot()
        values.warnings = current_warnings(values)
        return values


def test_warnings_press_skips_a_warning_whose_agent_moved_on(tmp_path, monkeypatch):
    live = FilteringLive()               # the press trusts the snapshot's filtering
    live.values = dataclasses.replace(
        live.values, warnings=["w1:p9", "w1:p5", "w1:p1"],
        agent_list=_at_rest("w1:p5", status="working") + _at_rest("w1:p1"))
    r, ran, clock, launched = _agents_runner(
        tmp_path, monkeypatch, [{"position": 0, "live": "agent_warnings"}], live)
    _play_pictures(r, monkeypatch, PictureDock([], clock), [*idle(0.25), *_tap(0), *idle(0.1)])
    assert launched == [control_mod.agent_jump_argv("w1:p1")]


def test_warnings_key_with_its_own_command_runs_it(tmp_path, monkeypatch):
    live = FakeLive()
    live.values = dataclasses.replace(live.values, warnings=["w1:p1"])
    r, ran, clock, launched = _agents_runner(
        tmp_path, monkeypatch,
        [{"position": 0, "live": "agent_warnings", "command": "echo hi"}], live)
    _play_pictures(r, monkeypatch, PictureDock([], clock), [*idle(0.25), *_tap(0), *idle(0.1)])
    assert ran == ["echo hi"] and launched == []


def test_warnings_screen_redraws_when_the_count_changes(tmp_path, monkeypatch):
    live = FakeLive()
    live.values = dataclasses.replace(live.values, warnings=[])
    r, ran, clock, launched = _agents_runner(
        tmp_path, monkeypatch, [{"position": 0, "live": "agent_warnings"}], live)
    dock = _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.5),
        lambda: setattr(live, "values", dataclasses.replace(live.values, warnings=["w1:p1"])),
        *idle(0.5)])
    assert len({p for pos, p in dock.pictures if pos == 0}) == 2


# ---- toggle_file ---------------------------------------------------------------------
def test_toggle_file_round_trips_in_set_yaml():
    raw = {"position": 2, "label": "Rec", "command": "omarchy-capture-screenrecording",
           "toggle_file": "~/.cache/$USER/rec.flag"}
    key = control_mod.key_from_dict(raw)
    assert key.toggle_file == "~/.cache/$USER/rec.flag"      # kept raw, not expanded
    assert control_mod.key_to_dict(key) == raw
    assert "toggle_file" not in control_mod.key_to_dict(KeyConfig(position=1))


def test_toggle_file_wins_over_a_builtin_toggle_command():
    r = control_mod.Runner.__new__(control_mod.Runner)
    r.cfg = type("C", (), {"controls": {}})()
    key = KeyConfig(position=0, command="omarchy-capture-screenrecording", toggle_file="~/f")
    assert r._toggle_kind(0, key) == "file:~/f"
    assert r._toggle_kind(0, KeyConfig(position=0, command="omarchy-capture-screenrecording")) == "recording"


def test_remote_jump_timeout_kills_herdr_and_its_child(tmp_path, monkeypatch):
    """The remote focus is killed with its whole process group when it takes
    too long (a stand-in herdr that starts a child, as herdr starts ssh, and
    ignores SIGTERM), and the terminal step still runs after it."""
    import os
    import subprocess as sp
    import time as t
    bindir = tmp_path / "bin"
    bindir.mkdir()
    pids, done = tmp_path / "pids", tmp_path / "terminal-ran"
    herdr = bindir / "herdr"
    herdr.write_text("#!/bin/sh\ntrap '' TERM\nsleep 30 &\n"
                     f"echo $$ $! > {pids}\nwait\n")
    herdr.chmod(0o755)
    monkeypatch.setenv("PATH", f"{bindir}{os.pathsep}{os.environ['PATH']}")
    monkeypatch.setattr(control_mod, "REMOTE_TIMEOUT", 0.5)
    monkeypatch.setattr(control_mod, "remote_terminal_cmd", lambda label: f"touch {done}")
    argv = control_mod.agent_jump_argv("box-a/w2:p3")
    assert argv[2].startswith("timeout --kill-after=1 0.5 herdr --machine box-a ")
    t0 = t.monotonic()
    sp.run(argv, timeout=10, check=False)
    assert t.monotonic() - t0 < 5 and done.exists()

    def gone(pid):
        try:
            with open(f"/proc/{pid}/stat") as f:
                return f.read().rsplit(")", 1)[1].split()[0] == "Z"
        except FileNotFoundError:
            return True
    parent, child = (int(p) for p in pids.read_text().split())
    _until(lambda: gone(parent) and gone(child), timeout=3)
    assert gone(parent) and gone(child)


def test_sleep_stops_polling_and_wake_wants_again(tmp_path, monkeypatch):
    """The sleep key stops every poll at once (no remote herdr call after it,
    no toggle read); waking draws the page, which wants its kinds again."""
    from streamdock.live import LiveSources as RealLive
    calls = []

    def run(argv, timeout=None):
        calls.append(argv[argv.index("--machine") + 1] if "--machine" in argv else "local")
        return None

    live = RealLive(run=run, read=lambda p: None, spawn=lambda argv: None,
                    agents_seconds=0.02, remote_seconds=0.02)
    toggles = FakeToggles()
    r, live, ran, clock = _live_runner(
        tmp_path, monkeypatch,
        [{"position": 0, "live": "agents"}, {"position": 1, "action": "sleep"},
         {"position": 2, "label": "Rec", "toggle_file": str(tmp_path / "flag")}],
        live=live, toggles=toggles)
    live.set_machines([MachineRef("local", ""), MachineRef("box-a", "a")])
    dock = SessionDock([], clock)
    flag = {f"file:{tmp_path / 'flag'}"}
    live.start()
    try:
        r.render_all(dock, full=True)
        assert "agents" in live._wanted and toggles.wanted == flag
        _until(lambda: "box-a" in calls)
        assert "box-a" in calls
        r.asleep, effects = control_mod.plan_event(False, r.by_pos[1], True, True)
        r._apply_effects(dock, 1, r.by_pos[1], effects)
        assert effects == ["sleep"] and r.asleep
        assert live._wanted == frozenset() and toggles.wanted == set()
        _time.sleep(0.05)                           # a round under way may finish
        n = len(calls)
        _time.sleep(0.15)
        assert len(calls) == n                      # no poll, remote or local
        r.asleep, effects = control_mod.plan_event(True, r.by_pos[1], True, True)
        r._apply_effects(dock, 1, r.by_pos[1], effects)
        assert effects == ["wake"]
        assert "agents" in live._wanted and toggles.wanted == flag
    finally:
        live.stop()


# ---- animation keys --------------------------------------------------------------
from pathlib import Path  # noqa: E402

from typer.testing import CliRunner  # noqa: E402

from streamdock.animation import Clip, ClipCache  # noqa: E402
from streamdock.sets import load_pad  # noqa: E402

COLORS = [(250, 0, 0), (0, 250, 0), (0, 0, 250), (250, 250, 0),
          (0, 250, 250), (250, 0, 250), (120, 120, 120), (250, 250, 250)]


def _test_clip(n=8, seconds=0.05, px=128):
    return Clip(frames=tuple(Image.new("RGB", (px, px), COLORS[i % 8]) for i in range(n)),
                durations=(seconds,) * n)


class FakeClips:
    """A ClipCache stand-in: ``ready`` decides whether get returns the clip."""

    def __init__(self, clip=None):
        self.clip = clip or _test_clip()
        self.ready = False
        self.asked = []
        self.dropped = []

    def get(self, path, key_px):
        self.asked.append(Path(path).name)
        return self.clip if self.ready else None

    def drop_pending(self, keep=()):
        self.dropped.append({Path(p).name for p, _ in keep})

    def pin(self, keep=()):
        self.pinned = {Path(p).name for p, _ in keep}


def test_animation_round_trips_and_counts_as_content():
    k = key_from_dict({"position": 2, "animation": "animations/spin.gif"})
    assert k.animation == "animations/spin.gif"
    assert key_to_dict(k) == {"position": 2, "animation": "animations/spin.gif"}
    assert key_from_dict({"position": 2}).animation is None


def test_key_image_animation_frame_wins_else_the_still_face(tmp_path):
    Image.new("RGB", (8, 8), (0, 0, 250)).save(tmp_path / "still.png")
    frame = Image.new("RGB", (128, 128), (250, 0, 0))
    k = KeyConfig(position=0, animation="a.gif", image="still.png", live="volume", label="X")
    assert key_image(k, tmp_path, "slate", 128, clip_frame=frame).getpixel((64, 64)) == (250, 0, 0)
    assert key_image(k, tmp_path, "slate", 128).getpixel((64, 64)) == (0, 0, 250)   # image next
    no_image = replace_key(k, image=None)
    assert key_image(no_image, tmp_path, "slate").tobytes() == \
        key_image(replace_key(no_image, animation=None), tmp_path, "slate").tobytes()
    only = KeyConfig(position=0, animation="a.gif")
    assert key_image(only, tmp_path, "slate") is None                       # blank until ready
    assert key_image(only, tmp_path, "slate", 96, clip_frame=frame).size == (96, 96)


def replace_key(k, **kw):
    return dataclasses.replace(k, **kw)


def test_pad_animation_fps_parse_clamp_and_save(tmp_path):
    assert load_pad(tmp_path).animation_fps == 8
    for raw, want in ((12, 12), (30, 15), (0, 1), (-3, 1), ("fast", 8), (True, 8), (None, 8)):
        (tmp_path / "pad.yaml").write_text(yaml.safe_dump({"animation_fps": raw}))
        assert load_pad(tmp_path).animation_fps == want, raw
    save_pad(tmp_path, PadSettings(animation_fps=5))
    assert yaml.safe_load((tmp_path / "pad.yaml").read_text())["animation_fps"] == 5
    assert load_pad(tmp_path).animation_fps == 5


def _anim_runner(tmp_path, monkeypatch, keys, fps=8, pages=None, live=None, toggles=None):
    """A sets-mode Runner with a FakeClips (clip not ready yet)."""
    d = tmp_path / "sets" / "default"
    d.mkdir(parents=True, exist_ok=True)
    (d / "set.yaml").write_text(yaml.safe_dump(
        {"settings": {"name": "Default"},
         "pages": pages or [{"name": "main", "keys": keys}]}))
    write_current(tmp_path, "default")
    save_pad(tmp_path, PadSettings(brightness=80, night_brightness=25, animation_fps=fps))
    clips = FakeClips()
    r = Runner(resolve_active(tmp_path).config, sets_root=tmp_path,
               mirror=LiveMirror(tmp_path / "live"), watcher=FakeWatcher(),
               live=live or FakeLive(), toggles=toggles or FakeToggles(), clips=clips,
               verbose=False)
    monkeypatch.setattr(r, "_dispatch", lambda key: None)
    clock = [1000.0]
    monkeypatch.setattr(control_mod, "time", types.SimpleNamespace(
        monotonic=lambda: clock[0], time=_time.time, sleep=lambda s: None))
    return r, clips, clock


def _frame_bytes(clips, i):
    return clips.clip.frames[i].tobytes()


def test_animated_key_shows_its_still_face_until_the_clip_is_ready(tmp_path, monkeypatch):
    (tmp_path / "sets" / "default").mkdir(parents=True)
    Image.new("RGB", (8, 8), (10, 20, 30)).save(tmp_path / "sets" / "default" / "still.png")
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [
        {"position": 0, "animation": "spin.gif", "image": "still.png"}])
    dock = PictureDock([], clock)
    mark = {}
    m = lambda name: lambda: mark.update({name: len(dock.pictures)})   # noqa: E731
    _play_pictures(r, monkeypatch, dock, [
        Wait(1), m("a"), lambda: setattr(clips, "ready", True), Wait(1), m("b")])
    still = _pics(dock, 0, 0, mark["a"])
    assert len(still) == 1 and Image.frombytes("RGB", (128, 128), still[0]).getpixel(
        (64, 64)) == (10, 20, 30)
    moving = _pics(dock, 0, mark["a"], mark["b"])
    assert len(moving) >= 6 and set(moving) <= {_frame_bytes(clips, i) for i in range(8)}
    assert "spin.gif" in clips.asked


def test_animation_frames_follow_the_clip_at_most_animation_fps(tmp_path, monkeypatch):
    for fps, low, high in ((4, 14, 17), (8, 28, 33)):
        root = tmp_path / str(fps)
        r, clips, clock = _anim_runner(root, monkeypatch, [
            {"position": 0, "animation": "spin.gif"}], fps=fps)
        clips.clip = _test_clip(n=8, seconds=0.5)            # a new frame every 0.5 s
        clips.ready = True
        dock = PictureDock([], clock)
        _play_pictures(r, monkeypatch, dock, [Wait(4)])
        pics = _pics(dock, 0)
        assert len(pics) <= 9 and _max_per_second(dock, 0) <= 2     # the clip's own pace
        clips2 = FakeClips(_test_clip(n=8, seconds=0.01))          # always a new frame
        r2, _, clock2 = _anim_runner(root / "b", monkeypatch, [
            {"position": 0, "animation": "spin.gif"}], fps=fps)
        r2.clips = clips2
        clips2.ready = True
        dock2 = PictureDock([], clock2)
        _play_pictures(r2, monkeypatch, dock2, [Wait(4)])
        assert low <= len(_pics(dock2, 0)) <= high, fps
        assert _max_per_second(dock2, 0) <= fps


def test_frames_follow_the_clip_from_when_the_key_was_first_drawn(tmp_path, monkeypatch):
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [
        {"position": 0, "animation": "spin.gif"}], fps=8)
    clips.clip = _test_clip(n=4, seconds=0.25)
    clips.ready = True
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [Wait(1)])
    first = _pics(dock, 0)
    assert first[:4] == [_frame_bytes(clips, i) for i in range(4)]


def test_animation_budget_leaves_agents_and_timer_on_time(tmp_path, monkeypatch):
    live = FakeLive()
    live.values = dataclasses.replace(live.values, agents=AgentCounts(2, 0, []))
    keys = [{"position": p, "animation": f"a{p}.gif"} for p in range(1, 7)]
    keys += [{"position": 7, "live": "agents"},
             {"position": 0, "live": "timer", "timer_seconds": 300}]
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, keys, fps=8, live=live)
    clips.clip = _test_clip(n=8, seconds=0.01)
    clips.ready = True
    dock = PictureDock([], clock)
    mark = {}
    m = lambda name: lambda: mark.update({name: len(dock.pictures)})   # noqa: E731
    _play_pictures(r, monkeypatch, dock, [*_tap(0), Wait(1), m("a"), Wait(4), m("b")])
    window = [(p, t) for p, t in dock.times[mark["a"]:mark["b"]]]
    anim_times = sorted(t for p, t in window if 1 <= p <= 6)
    assert max(sum(1 for u in anim_times if t <= u < t + 1.0) for t in anim_times) <= 24
    assert len(anim_times) >= 4 * 20                          # the budget is used
    per_key = [sum(1 for p, _ in window if p == pos) for pos in range(1, 7)]
    assert max(per_key) - min(per_key) <= 2                   # longest waiting go first
    spin = _pics(dock, 7, mark["a"], mark["b"])
    assert 14 <= len(spin) <= 17                              # agents still ~4/s
    assert 3 <= len(_pics(dock, 0, mark["a"], mark["b"])) <= 5  # timer still 1/s


def test_no_animation_work_asleep_or_for_another_page(tmp_path, monkeypatch):
    pages = [{"name": "main", "keys": [{"position": 0, "animation": "main.gif"},
                                       {"position": 1, "label": "Zz", "action": "sleep"},
                                       {"position": 2, "label": "F", "action": "folder:f"}]},
             {"name": "f", "keys": [{"position": 3, "animation": "inner.gif"}]}]
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [], pages=pages)
    clips.ready = True
    dock = PictureDock([], clock)
    mark = {}
    m = lambda name: lambda: mark.update({name: (len(dock.pictures), len(clips.asked))})  # noqa: E731,E501
    _play_pictures(r, monkeypatch, dock, [
        Wait(1), m("a"), *_tap(1), m("asleep"), Wait(2), m("still_asleep"),
        *_tap(0), Wait(0.5), m("woken")])
    assert "inner.gif" not in clips.asked                     # never for another page
    assert mark["still_asleep"] == mark["asleep"]             # nothing sent or asked asleep
    assert clips.dropped and set() in clips.dropped           # queued loads dropped on sleep
    assert mark["woken"][0] > mark["still_asleep"][0]         # moving again once awake


def test_only_the_active_pages_clips_stay_queued(tmp_path, monkeypatch):
    pages = [{"name": "main", "keys": [{"position": 0, "animation": "main.gif"}]},
             {"name": "f", "keys": [{"position": 3, "animation": "inner.gif"}]}]
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [], pages=pages)
    dock = SessionDock([], clock)
    r.render_all(dock, full=True)
    assert clips.dropped[-1] == {"main.gif"} and clips.asked == ["main.gif"]


def test_animated_slot_mirror_is_written_at_most_twice_a_second(tmp_path, monkeypatch):
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [
        {"position": 0, "animation": "spin.gif"}, {"position": 1, "label": "Plain"}], fps=8)
    clips.clip = _test_clip(n=8, seconds=0.01)
    clips.ready = True
    written = []
    real_show = r.mirror.show
    monkeypatch.setattr(r.mirror, "show",
                        lambda slot, img: (written.append((slot, clock[0])), real_show(slot, img)))
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [Wait(4)])
    slot = VSD_N1_5548_1002.slot(0)
    times = [t for s, t in written if s == slot]
    assert len(_pics(dock, 0)) >= 28                          # the pad gets every frame
    assert 7 <= len(times) <= 10
    assert max(sum(1 for u in times if t <= u < t + 1.0) for t in times) <= 2


def test_toggled_off_animation_is_dimmed(tmp_path, monkeypatch):
    toggles = FakeToggles()
    flag = tmp_path / "flag"
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [
        {"position": 0, "animation": "spin.gif", "toggle_file": str(flag)}],
        fps=8, toggles=toggles)
    toggles.states[f"file:{flag}"] = False
    clips.clip = _test_clip(n=8, seconds=0.01)
    clips.ready = True
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [Wait(1)])
    dimmed = {dim(f).tobytes() for f in clips.clip.frames}
    pics = _pics(dock, 0)
    assert len(pics) >= 4 and set(pics) <= dimmed


def test_render_key_draws_the_first_frame_and_features_list_animation(tmp_path):
    from streamdock.cli import app
    d = tmp_path / "sets" / "daily"
    d.mkdir(parents=True)
    frames = [Image.new("RGB", (40, 40), c) for c in COLORS[:3]]
    frames[0].save(d / "spin.gif", save_all=True, append_images=frames[1:], duration=100)
    out = tmp_path / "k.png"
    runner = CliRunner()
    r = runner.invoke(app, ["render-key", "--json", '{"position":0,"animation":"spin.gif"}',
                            "--out", str(out), "--sets", str(tmp_path), "--set", "daily"])
    assert r.exit_code == 0, r.output
    px = Image.open(out).convert("RGB").getpixel((64, 64))
    assert px[0] > 200 and px[1] < 50 and px[2] < 50
    r = runner.invoke(app, ["features", "--json"])
    assert "animation" in json.loads(r.stdout)["features"]


# ---- fix round 1: real loop waits, still face when a clip goes, mirror catch-up --------
def test_animation_reaches_its_fps_with_the_real_200ms_read_wait(tmp_path, monkeypatch):
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [
        {"position": 0, "animation": "spin.gif"}])            # default 8 fps
    clips.clip = _test_clip(n=8, seconds=0.01)
    clips.ready = True
    dock = PictureDock([], clock)
    dock.tick = 0.2                                           # what the loop asks for idle
    _play_pictures(r, monkeypatch, dock, [Wait(4)])
    assert 30 <= len(_pics(dock, 0)) <= 34                    # ~8/s
    assert _max_per_second(dock, 0) <= 8


def test_budget_holds_with_the_real_read_wait(tmp_path, monkeypatch):
    keys = [{"position": p, "animation": f"a{p}.gif"} for p in range(1, 7)]
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, keys)
    clips.clip = _test_clip(n=8, seconds=0.01)
    clips.ready = True
    dock = PictureDock([], clock)
    dock.tick = 0.2
    _play_pictures(r, monkeypatch, dock, [Wait(1), lambda: None, Wait(4)])
    times = sorted(t for p, t in dock.times if 1 <= p <= 6 and t > 1001.0)
    assert max(sum(1 for u in times if t <= u < t + 1.0) for t in times) <= 24
    assert len(times) >= 80


def _settled(r, now):
    """Every periodic check just ran: nothing is due before its period."""
    r._last_ka = r._last_reload_check = r._last_theme_check = now
    r._last_event_at = float("-inf")


def test_no_read_wait_cut_without_animation_keys(tmp_path, monkeypatch):
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [{"position": 0, "label": "A"}])
    _settled(r, clock[0])
    assert r._loop_wait_ms(SessionDock([], clock), clock[0]) == 1000      # capped at 1 s


def test_loop_waits_until_the_next_real_deadline(tmp_path, monkeypatch):
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [{"position": 0, "label": "A"}])
    dock = SessionDock([], clock)
    now = clock[0]
    _settled(r, now)
    r._last_ka = now - r.cfg.keepalive_seconds + 0.3                 # keep-alive in 0.3 s
    assert r._loop_wait_ms(dock, now) == 300
    _settled(r, now)
    r._last_reload_check = now - r.RELOAD_CHECK_SECONDS + 0.45       # reload check in 0.45 s
    assert r._loop_wait_ms(dock, now) == 450
    _settled(r, now)
    r._pad_step_at = now - r.PAD_SAVE_QUIET_SECONDS + 0.6            # pad.yaml save in 0.6 s
    assert r._loop_wait_ms(dock, now) == 600
    r._pad_step_at = None
    r._seen_app, r._seen_since = "kitty", now - 0.1                  # app settles in 0.2 s
    assert r._loop_wait_ms(dock, now) == 200
    r._seen_app = r._app
    r._last_event_at = now - 0.5                                     # a key was just pressed
    assert r._loop_wait_ms(dock, now) <= 200
    r.asleep = True
    _settled(r, now)
    assert r._loop_wait_ms(dock, now) == 1000                        # dark: still 1 s at most


def test_a_running_timer_wakes_the_loop_on_its_next_second(tmp_path, monkeypatch):
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [
        {"position": 0, "live": "timer", "timer_seconds": 60}])
    dock = SessionDock([], clock)
    tnow = [500.0]
    monkeypatch.setattr(control_mod, "timer_clock", lambda: tnow[0])
    key = r.by_pos[0]
    r.timers.press(r._timer_id(0, key), 60, 499.7)           # 59.7 s left: next second in 0.7
    _settled(r, clock[0])
    assert 690 <= r._loop_wait_ms(dock, clock[0]) <= 720


def test_an_idle_minute_takes_about_one_loop_pass_a_second(tmp_path, monkeypatch):
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [{"position": 0, "label": "A"}])
    dock = SessionDock([], clock)
    dock.tick = 5.0                                          # the read waits what it is asked
    passes = []
    real = dock.read_key

    def counting(timeout_ms=None):
        passes.append(timeout_ms)
        return real(timeout_ms)
    dock.read_key = counting
    _play_pictures(r, monkeypatch, dock, [Wait(60)])
    assert 55 <= len(passes) <= 75


def test_the_watcher_is_told_when_the_pad_is_dark_and_poked_by_a_press_while_away(
        tmp_path, monkeypatch):
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [{"position": 0, "label": "A"}])
    w = r.watcher
    dock = SessionDock([], clock)
    _play_pictures(r, monkeypatch, dock, [Wait(1)])
    assert w.quiet is False
    r.pad.away_off = True
    w.state.screens_off = True                               # away
    _play_pictures(r, monkeypatch, dock, [Wait(1), (1, True), Wait(1)])
    assert w.quiet is True and getattr(w, "pokes", 0) == 1


def test_a_command_re_reads_every_toggle(tmp_path, monkeypatch):
    toggles = FakeToggles()
    r, clips, clock = _anim_runner(tmp_path, monkeypatch,
                                   [{"position": 0, "label": "A", "command": "true"}],
                                   toggles=toggles)
    monkeypatch.undo()          # the real _dispatch, with spawn faked
    monkeypatch.setattr(control_mod.launch, "spawn", lambda cmd, **kw: None)
    r._dispatch(r.by_pos[0])
    assert "*" in toggles.refreshed


def test_a_clip_that_goes_away_shows_the_still_face(tmp_path, monkeypatch):
    (tmp_path / "sets" / "default").mkdir(parents=True)
    Image.new("RGB", (8, 8), (10, 20, 30)).save(tmp_path / "sets" / "default" / "still.png")
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [
        {"position": 0, "animation": "spin.gif", "image": "still.png"}])
    clips.clip = _test_clip(n=8, seconds=0.01)
    clips.ready = True
    dock = PictureDock([], clock)
    mark = {}
    m = lambda name: lambda: mark.update({name: len(dock.pictures)})   # noqa: E731
    _play_pictures(r, monkeypatch, dock, [
        Wait(1), m("gone"), lambda: setattr(clips, "ready", False), Wait(1), m("end")])
    after = _pics(dock, 0, mark["gone"], mark["end"])
    still = [b for b in after
             if Image.frombytes("RGB", (128, 128), b).getpixel((64, 64)) == (10, 20, 30)]
    assert len(after) <= 2 and len(still) == 1 and after[-1] == still[0]   # once, then left
    assert r._frame_shown[0] == ("still",)


def test_the_mirror_catches_up_with_a_frame_the_throttle_skipped(tmp_path, monkeypatch):
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [
        {"position": 0, "animation": "spin.gif"}])
    a, b = (Image.new("RGB", (128, 128), c) for c in (COLORS[0], COLORS[1]))
    clips.clip = Clip(frames=(a, b), durations=(0.125, 1000.0))   # A, then B for long
    clips.ready = True
    written = []
    real_show = r.mirror.show
    monkeypatch.setattr(r.mirror, "show", lambda slot, img: (
        written.append((slot, img.tobytes())), real_show(slot, img)))
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [Wait(2)])
    slot = VSD_N1_5548_1002.slot(0)
    mine = [img for s, img in written if s == slot]
    assert _pics(dock, 0)[-1] == b.tobytes()
    assert mine[-1] == b.tobytes() and len(mine) == 2         # A at once, B after 0.5 s


def test_a_full_page_of_animations_loads_each_clip_once(tmp_path, monkeypatch):
    """Every screen animated (more clips than the old cache held): render_all
    pins the page's clips, so none is evicted and decoded again, and every key
    keeps moving."""
    loads = []

    def loader(path, key_px, cache_dir):
        loads.append(Path(path).name)
        return _test_clip(n=4, seconds=0.05, px=key_px)

    probe = PictureDock([], [0.0])
    screens = [p for p in range(32) if probe.has_screen(p)]
    assert len(screens) == 18
    keys = [{"position": p, "animation": f"a{p}.gif"} for p in screens]
    r, _, clock = _anim_runner(tmp_path, monkeypatch, keys, fps=8)
    d = tmp_path / "sets" / "default"
    for p in screens:
        Image.new("RGB", (4, 4)).save(d / f"a{p}.gif")
    cache = ClipCache(tmp_path / "cache", loader=loader)
    r.clips = cache
    dock = PictureDock([], clock)
    mark = {}
    settle = lambda: cache.wait_idle(3)              # noqa: E731
    _play_pictures(r, monkeypatch, dock, [
        Wait(0.5), settle, Wait(0.5), settle, Wait(0.5), settle,
        lambda: mark.setdefault("a", len(dock.pictures)),
        *[step for _ in range(20) for step in (Wait(0.5), settle)]])
    assert sorted(loads) == sorted(f"a{p}.gif" for p in screens)    # each once
    moving = {pos for pos, _ in dock.pictures[mark["a"]:]}
    assert moving == set(screens)


import logging  # noqa: E402
import os  # noqa: E402


# ---- launching and stopping --------------------------------------------------
def test_key_press_command_runs_through_launch_spawn(tmp_path, monkeypatch):
    from streamdock import launch
    spawned = []
    monkeypatch.setattr(launch, "spawn", lambda cmd, **kw: spawned.append(cmd))
    r = _runner_with(tmp_path, ["A"])
    r._dispatch(KeyConfig(position=0, command="echo hi"))
    r._dispatch(KeyConfig(position=1, app="Firefox"))
    assert spawned == ["echo hi", "open -a Firefox"]


def test_agent_jump_runs_through_launch_spawn(monkeypatch):
    from streamdock import launch
    spawned = []
    monkeypatch.setattr(launch, "spawn", lambda cmd, **kw: spawned.append(cmd))
    control_mod._launch_detached(["sh", "-c", "herdr agent focus p1; xterm"])
    assert spawned == ["herdr agent focus p1; xterm"]


def test_key_press_echo_is_debug_not_info(tmp_path, monkeypatch, caplog):
    from streamdock import launch
    monkeypatch.setattr(launch, "spawn", lambda cmd, **kw: None)
    r = _runner_with(tmp_path, ["A"])
    with caplog.at_level(logging.DEBUG, logger="streamdock"):
        r._dispatch(KeyConfig(position=0, command="echo hi"))
    rec = [x for x in caplog.records if "echo hi" in x.getMessage()]
    assert rec and all(x.levelno == logging.DEBUG for x in rec)


def test_runner_log_goes_through_the_streamdock_logger(tmp_path, caplog):
    r = _runner_with(tmp_path, ["A"])
    with caplog.at_level(logging.INFO, logger="streamdock"):
        r._log("hello there")
    assert [x.name for x in caplog.records if "hello there" in x.getMessage()] == ["streamdock"]


def test_double_sigterm_still_finishes_cleanup(tmp_path, monkeypatch):
    """systemd and uv each send SIGTERM; the second must not cut cleanup short."""
    r, w, ran, clock = _desktop_runner(tmp_path, monkeypatch)
    old = signal.getsignal(signal.SIGTERM)
    try:
        control_mod.install_sigterm_handler()

        def two_sigterms():
            os.kill(os.getpid(), signal.SIGTERM)       # the handler raises here
        finished = []
        orig_stop = r.toggles.stop

        def stop_then_hit_again():
            os.kill(os.getpid(), signal.SIGTERM)       # a late one, mid-cleanup
            orig_stop()
            finished.append("toggles")
        monkeypatch.setattr(r.toggles, "stop", stop_then_hit_again)
        dock = SessionDock(idle(0.2) + [two_sigterms, *idle(0.2)], clock)
        monkeypatch.setattr(control_mod, "StreamDock", lambda vid, pid: dock)
        monkeypatch.setattr(r, "_find_pad", lambda: None)
        r.run()
    finally:
        signal.signal(signal.SIGTERM, old)
    assert _state(r)["connected"] is False
    assert finished == ["toggles"]                  # cleanup ran to the end


def test_sigterm_handler_ignores_further_sigterms():
    old = signal.getsignal(signal.SIGTERM)
    try:
        control_mod.install_sigterm_handler()
        with pytest.raises(KeyboardInterrupt):
            signal.getsignal(signal.SIGTERM)(signal.SIGTERM, None)
        assert signal.getsignal(signal.SIGTERM) == signal.SIG_IGN
    finally:
        signal.signal(signal.SIGTERM, old)


def test_stop_with_hung_cleanup_steps_returns_within_a_bound(tmp_path, monkeypatch):
    import threading
    monkeypatch.setattr(control_mod, "STOP_STEP_SECONDS", 0.2)
    r, w, ran, clock = _desktop_runner(tmp_path, monkeypatch)
    gate = threading.Event()
    for obj in (r.live, r.toggles):
        monkeypatch.setattr(obj, "stop", gate.wait)
    monkeypatch.setattr(w, "stop", gate.wait, raising=False)
    old = signal.getsignal(signal.SIGTERM)
    try:
        control_mod.install_sigterm_handler()
        dock = SessionDock(idle(0.2) + [lambda: os.kill(os.getpid(), signal.SIGTERM)], clock)
        monkeypatch.setattr(control_mod, "StreamDock", lambda vid, pid: dock)
        monkeypatch.setattr(r, "_find_pad", lambda: None)
        t0 = _time.perf_counter()
        r.run()
    finally:
        gate.set()
        signal.signal(signal.SIGTERM, old)
    assert _time.perf_counter() - t0 < 3
    assert _state(r)["connected"] is False


def test_double_sigterm_during_a_slow_agent_jump_still_stops(tmp_path, monkeypatch):
    import threading
    live = AgentsLive()
    r, ran, clock, launched = _agents_runner(
        tmp_path, monkeypatch, [{"position": 0, "label": "Next", "action": "agents:next"}], live)
    gate = threading.Event()
    monkeypatch.setattr(control_mod, "_launch_detached", lambda argv: gate.wait(10))
    old = signal.getsignal(signal.SIGTERM)

    def two():
        os.kill(os.getpid(), signal.SIGTERM)
    try:
        control_mod.install_sigterm_handler()
        dock = PictureDock([*idle(0.25), *_tap(0), lambda: _until(lambda: r._agent_thread.is_alive()),
                            two, two], clock)
        monkeypatch.setattr(control_mod, "StreamDock", lambda vid, pid: dock)
        monkeypatch.setattr(r, "_find_pad", lambda: None)
        t0 = _time.perf_counter()
        r.run()
    finally:
        gate.set()
        signal.signal(signal.SIGTERM, old)
    assert _time.perf_counter() - t0 < 5
    assert _state(r)["connected"] is False


# ---- set pictures: decoded once, again only when the file changes -------------------
def test_set_pictures_are_decoded_once_until_the_file_changes(tmp_path, monkeypatch):
    Image.new("RGB", (300, 300), (10, 20, 30)).save(tmp_path / "pic.png")
    Image.new("RGBA", (64, 64), (200, 0, 0, 255)).save(tmp_path / "icon.png")
    control_mod._SET_IMAGES.clear()
    decoded = []
    real = control_mod._decode_set_image

    def counting(path, mode, side):
        decoded.append((Path(path).name, mode, side))
        return real(path, mode, side)
    monkeypatch.setattr(control_mod, "_decode_set_image", counting)
    pic = KeyConfig(position=0, image="pic.png")
    icon = KeyConfig(position=1, label="I", icon_image="icon.png")
    first = key_image(pic, tmp_path, "classic")
    key_image(icon, tmp_path, "classic")
    again = key_image(pic, tmp_path, "classic")
    key_image(icon, tmp_path, "classic")
    assert [d[0] for d in decoded] == ["pic.png", "icon.png"]            # hits the second time
    assert again.tobytes() == first.tobytes()
    key_image(pic, tmp_path, "classic", key_px=300)                      # another size: a miss
    assert len(decoded) == 3 and decoded[-1] == ("pic.png", "RGB", 300)
    st = os.stat(tmp_path / "pic.png")
    Image.new("RGB", (300, 300), (90, 0, 0)).save(tmp_path / "pic.png")
    os.utime(tmp_path / "pic.png", ns=(st.st_atime_ns, st.st_mtime_ns + 1_000_000))
    changed = key_image(pic, tmp_path, "classic")
    assert decoded[-1][0] == "pic.png" and changed.getpixel((10, 10))[0] > 60


def test_set_picture_cache_keeps_at_most_64(tmp_path, monkeypatch):
    control_mod._SET_IMAGES.clear()
    for i in range(70):
        Image.new("RGB", (8, 8), (i, 0, 0)).save(tmp_path / f"p{i}.png")
        key_image(KeyConfig(position=0, image=f"p{i}.png"), tmp_path, "classic")
    assert len(control_mod._SET_IMAGES) == control_mod.SET_IMAGE_CACHE == 64


def test_away_with_an_unsettled_app_does_not_spin_the_loop(tmp_path, monkeypatch):
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [{"position": 0, "label": "A"}])
    now = clock[0]
    _settled(r, now)
    r.away = True
    r._seen_app, r._seen_since = "hyprlock", now - 60          # focus moved as the lock came
    assert r._loop_wait_ms(SessionDock([], clock), now) == 1000


def test_an_unreadable_pad_yaml_is_logged_and_reported(tmp_path, monkeypatch, caplog):
    caplog.set_level(logging.WARNING, logger="streamdock")
    r, clips, clock = _anim_runner(tmp_path, monkeypatch, [{"position": 0, "label": "A"}])
    (tmp_path / "pad.yaml").write_text("brightness: [not, a, number\n")
    assert r._read_pad() is None
    assert "pad.yaml" in (r.last_error or "")
    assert any("pad.yaml" in rec.getMessage() for rec in caplog.records
               if rec.levelno >= logging.WARNING)


# ---- agents:answer: the answer page ----------------------------------------------
from streamdock.layout import HOTSPOTEK_5548_1000  # noqa: E402
from streamdock.live import Ask, AskReadError  # noqa: E402

ASK_A = Ask(kind="claude", question=("Bash command", "npm test", "Do you want to proceed?"),
            fingerprint="f-a", yes="1")
ASK_B = Ask(kind="codex", question=("Would you like to run the following command?",),
            fingerprint="f-b", yes="y")
ASKING = _slots_text(("w1:p1", "blocked"), ("w1:p2", "blocked"), ("w1:p3", "idle"))


class AnswerLive(SlotsLive):
    """Slot 1 (w1:p1) asks ASK_A. ``fresh`` is what a new read of a pane
    shows (an Ask, None, or AskReadError to raise); ``gate``, when set, holds
    every read until it is set; sends are recorded."""

    def __init__(self, text=ASKING, asks=None):
        super().__init__(text=text)
        self.values = dataclasses.replace(
            self.values, asks=dict(asks) if asks is not None else {"w1:p1": ASK_A})
        self.fresh = dict(self.values.asks)
        self.gate: "threading.Event | None" = None
        self.ask_reads = []
        self.sends = []
        self.send_ok = True

    def read_ask(self, target):
        self.ask_reads.append(target)
        if self.gate is not None:
            self.gate.wait(5)
        got = self.fresh.get(target)
        if got is AskReadError:
            raise AskReadError(target)
        return got

    def send_answer(self, target, key):
        self.sends.append((target, key))
        return self.send_ok


ARMED = control_mod.ANSWER_ARM_SECONDS + 0.05   # Yes/No work from then
ANSWER_KEY = {"position": 3, "live": "agent", "agent_slot": 1, "action": "agents:answer"}


def _answer_runner(tmp_path, monkeypatch, live=None, keys=None):
    live = live if live is not None else AnswerLive()
    keys = keys if keys is not None else [
        ANSWER_KEY, {"position": 12, "label": "Under"}, {"position": 15, "label": "Strip"}]
    r, ran, clock, launched = _agents_runner(tmp_path, monkeypatch, keys, live)
    return r, live, ran, clock, launched


def _sent_done(r):
    return lambda: _until(lambda: r._answer is None or r._answer.thread is None
                          or not r._answer.thread.is_alive())


def test_answer_tap_opens_page_when_asking(tmp_path, monkeypatch):
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch)
    dock = PictureDock([], clock)
    seen = {}
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.25), lambda: seen.update(wanted=set(live.wanted)), *_tap(3),
        lambda: seen.update(page=r._answer, n=len(dock.pictures)), *idle(0.5)])
    assert "agent_asks" in seen["wanted"]               # the set has an answer key
    page = seen["page"]
    assert page is not None and page.target == "w1:p1" and page.ask == ASK_A
    assert page.header == "Claude · this computer"
    assert launched == [] and live.sends == [] and ran == []
    drawn = {p for p, _ in dock.pictures}
    assert {11, 12, 13, 14} <= drawn and 0 in drawn


def test_answer_action_is_planned_and_ignored_off_agent_keys(tmp_path, monkeypatch):
    assert plan_event(False, key(live="agent", action="agents:answer"), True, True) \
        == (False, ["flash", "answer"])
    r, live, ran, clock, launched = _answer_runner(
        tmp_path, monkeypatch, keys=[{"position": 3, "label": "X", "action": "agents:answer"}])
    _play_pictures(r, monkeypatch, PictureDock([], clock), [*idle(0.25), *_tap(3), *idle(0.25)])
    assert r._answer is None and launched == [] and live.sends == []
    assert "agent_asks" not in live.wanted


def test_answer_tap_jumps_without_ask(tmp_path, monkeypatch):
    live = AnswerLive(asks={})
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch, live=live)
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(3), lambda: _until(lambda: not r._agent_thread.is_alive()),
        *idle(0.1)])
    assert r._answer is None
    assert len(launched) == 1 and "agent focus w1:p1 " in _scripts(launched)[0]


def test_answer_page_layout_n1():
    spots = control_mod.answer_positions(VSD_N1_5548_1002)
    assert (spots.yes, spots.no, spots.open, spots.back) == (12, 13, 14, 11)
    assert spots.area == tuple(range(11)) and spots.blank == ()


def test_answer_page_layout_5x3():
    spots = control_mod.answer_positions(HOTSPOTEK_5548_1000)
    assert (spots.yes, spots.no, spots.open, spots.back) == (10, 11, 12, 9)
    assert spots.area == tuple(range(9)) and spots.blank == (13, 14)


class HotspotekDock(PictureDock):
    class profile:
        key_px = 64

    layout = HOTSPOTEK_5548_1000

    def has_screen(self, pos):
        return self.layout.has_screen(pos)


def test_answer_page_draws_on_both_layouts_and_keeps_the_strip(tmp_path, monkeypatch):
    keys = [ANSWER_KEY, {"position": 13, "label": "Gone"}, {"position": 15, "label": "Strip"}]
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch, keys=keys)
    dock = PictureDock([], clock)
    mark = {}
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.25), lambda: mark.update(a=len(dock.pictures)), *_tap(3), *idle(0.25)])
    after = {p for p, _ in dock.pictures[mark["a"]:]}
    assert set(range(15)) <= after and 15 not in after          # the strip keeps its face
    r2, live2, _, clock2, _ = _answer_runner(tmp_path / "h", monkeypatch, keys=keys)
    hdock = HotspotekDock([], clock2)
    _play_pictures(r2, monkeypatch, hdock, [*idle(0.25), *_tap(3), *idle(0.25)])
    assert ("clear_position", 13) in hdock.calls                 # blank cells of the last row
    assert {p for p, _ in hdock.pictures} >= set(range(13))
    assert all(img_pos < 15 for img_pos, _ in hdock.pictures)


def _answer_and_press(r, live, clock, monkeypatch, pos, extra=()):
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(3), Wait(ARMED), *_tap(pos), _sent_done(r), *idle(0.5), *extra])


def test_answer_yes_sends_claude_1(tmp_path, monkeypatch):
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch)
    _answer_and_press(r, live, clock, monkeypatch, 12)
    assert live.ask_reads == ["w1:p1"] and live.sends == [("w1:p1", "1")]
    assert r._answer is None and launched == []                 # no one else asks: closed


def test_answer_no_sends_esc(tmp_path, monkeypatch):
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch)
    _answer_and_press(r, live, clock, monkeypatch, 13)
    assert live.sends == [("w1:p1", "esc")] and r._answer is None


def test_answer_codex_yes_is_y(tmp_path, monkeypatch):
    live = AnswerLive(asks={"w1:p1": ASK_B})
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch, live=live)
    _answer_and_press(r, live, clock, monkeypatch, 12)
    assert live.sends == [("w1:p1", "y")]


def test_answer_refuses_changed_menu(tmp_path, monkeypatch):
    for fresh in (None, dataclasses.replace(ASK_A, fingerprint="other")):
        r, live, ran, clock, launched = _answer_runner(tmp_path / str(fresh is None),
                                                       monkeypatch)
        live.fresh = {"w1:p1": fresh}
        seen = {}
        _play_pictures(r, monkeypatch, PictureDock([], clock), [
            *idle(0.25), *_tap(3), Wait(ARMED), *_tap(12), _sent_done(r), *idle(0.5),
            lambda: seen.update(status=r._answer and r._answer.status),
            *_tap(12), *idle(1.25)])
        assert seen["status"] == "answered"                     # "Already answered"
        assert live.sends == [] and live.ask_reads == ["w1:p1"]
        assert r._answer is None                                 # closed after 1.5 s


def test_answer_unreachable_keeps_page(tmp_path, monkeypatch):
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch)
    live.fresh = {"w1:p1": AskReadError}
    live.gate = threading.Event()
    seen = {}
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(3), Wait(ARMED), *_tap(12),
        lambda: seen.update(t0=clock[0]), Wait(1),              # the read hangs ...
        lambda: seen.update(t1=clock[0], status=r._answer.status), live.gate.set,
        _sent_done(r), *idle(0.5)])
    assert seen["t1"] - seen["t0"] >= 0.99 and seen["status"] == "sending"   # loop ran on
    assert live.sends == []
    assert r._answer is not None and r._answer.status == "unreachable"


def test_answer_double_press_sends_once(tmp_path, monkeypatch):
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch)
    live.gate = threading.Event()
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(3), Wait(ARMED), *_tap(12), *_tap(12), *_tap(13),
        live.gate.set, _sent_done(r), *idle(0.5)])
    assert live.ask_reads == ["w1:p1"] and live.sends == [("w1:p1", "1")]


def test_answer_next_waiting_agent_opens(tmp_path, monkeypatch):
    live = AnswerLive(asks={"w1:p1": ASK_A, "w1:p2": ASK_B})
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch, live=live)
    _answer_and_press(r, live, clock, monkeypatch, 12)
    assert live.sends == [("w1:p1", "1")]
    assert r._answer is not None and r._answer.target == "w1:p2" and r._answer.ask == ASK_B
    assert r._answer.header == "Codex · this computer"


def test_answer_open_jumps_and_back_closes(tmp_path, monkeypatch):
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch)
    seen = {}
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(3), Wait(ARMED), *_tap(14), *idle(0.25),
        lambda: seen.update(after_open=r._answer), *_tap(3), Wait(ARMED), *_tap(11),
        *idle(0.25)])
    assert seen["after_open"] is None and r._answer is None
    assert len(launched) == 1 and "agent focus w1:p1 " in _scripts(launched)[0]
    assert live.sends == []


def test_answer_page_ignores_other_keys_and_controls(tmp_path, monkeypatch):
    live = AnswerLive()
    r, live, ran, clock = _live_runner(
        tmp_path, monkeypatch, [ANSWER_KEY, {"position": 0, "command": "echo zero"}],
        live=live, controls=[{"name": "knob_press", "command": "echo knob"},
                             {"name": "knob_cw", "command": "echo up"}])
    launched = []
    monkeypatch.setattr(control_mod, "_launch_detached", lambda argv: launched.append(argv))
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(3), *idle(0.25), *_tap(0), *_tap(5), *_tap(3),
        *_ctl("knob_press", True), *_ctl("knob_press", False), *_ctl("knob_cw", False),
        *idle(0.25)])
    assert r._answer is not None and ran == [] and launched == [] and live.sends == []


def test_answer_page_closes_after_idle(tmp_path, monkeypatch):
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch)
    seen = {}
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(3), Wait(29), lambda: seen.update(open=r._answer is not None),
        Wait(1.5)])
    assert seen["open"] and r._answer is None and live.sends == []


def test_answer_page_closes_on_lock_and_reload(tmp_path, monkeypatch):
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch)
    w = r.watcher
    seen = {}
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(3), *idle(0.25), lambda: seen.update(a=r._answer is not None),
        lambda: setattr(w.state, "locked", True), *idle(0.25),
        lambda: seen.update(locked=r._answer), lambda: setattr(w.state, "locked", False),
        *idle(0.25), *_tap(3), *idle(0.25), lambda: seen.update(b=r._answer is not None),
        lambda: _write_set(tmp_path, "default", [ANSWER_KEY, {"position": 4, "label": "N"}]),
        Wait(2.5), lambda: seen.update(reloaded=r._answer)])
    assert seen["a"] and seen["locked"] is None
    assert seen["b"] and seen["reloaded"] is None and live.sends == []
    assert 4 in r.by_pos and 0 not in r._rendered


def test_answer_page_closes_on_set_switch_and_sleep(tmp_path, monkeypatch):
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch)
    seen = {}
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(3), *idle(0.25), lambda: seen.update(a=r._answer is not None),
        lambda: r._switch_set("set:work"), Wait(0.5), lambda: seen.update(b=r._answer)])
    assert seen["a"] and seen["b"] is None and r.active_folder == "work"
    r, live, ran, clock, launched = _answer_runner(tmp_path / "s", monkeypatch)
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(3), *idle(0.25), lambda: setattr(r, "asleep", True), *idle(0.25)])
    assert r._answer is None and live.sends == []


def test_answer_page_lock_while_sending_sends_nothing(tmp_path, monkeypatch):
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch)
    live.gate = threading.Event()
    w = r.watcher
    page = {}
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(3), Wait(ARMED), *_tap(12), lambda: page.update(p=r._answer),
        lambda: setattr(w.state, "locked", True), *idle(0.25), live.gate.set,
        lambda: _until(lambda: not page["p"].thread.is_alive()), *idle(0.25)])
    assert r._answer is None and live.sends == []


def test_agent_face_badge_when_asking():
    info = parse_agent_slots(ASKING)
    plain = LiveValues(agent_list=info, asks={})
    asking = LiveValues(agent_list=info, asks={"w1:p1": ASK_A})
    a = render_live("agent", plain, key_px=128)
    b = render_live("agent", asking, key_px=128)
    assert a.tobytes() != b.tobytes()
    assert a.crop((0, 64, 128, 128)).tobytes() == b.crop((0, 64, 128, 128)).tobytes()
    assert a.crop((80, 8, 120, 48)).tobytes() != b.crop((80, 8, 120, 48)).tobytes()
    other = render_live("agent", asking, key_px=128, slot=2)     # slot 2 does not ask
    assert other.tobytes() == render_live("agent", plain, key_px=128, slot=2).tobytes()


def test_agent_face_redraws_when_its_ask_comes(tmp_path, monkeypatch):
    live = AnswerLive(asks={})
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch, live=live)
    dock = PictureDock([], clock)
    mark = {}
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), lambda: mark.update(a=r._agents_frame(clock[0], r.by_pos[3])[0]),
        lambda: setattr(live, "values", dataclasses.replace(live.values,
                                                            asks={"w1:p1": ASK_A})),
        *idle(0.5), lambda: mark.update(b=r._agents_frame(clock[0], r.by_pos[3])[0])])
    assert mark["a"] != mark["b"]


def test_features_lists_agents_answer():
    import streamdock
    from streamdock.cli import FEATURES
    assert "agents_answer" in FEATURES and streamdock.__version__ == "0.7.0"


def test_answer_key_with_peek_hold_taps_to_open_and_holds_to_peek(tmp_path, monkeypatch):
    peeks = []
    monkeypatch.setattr(Runner, "_agent_peek", lambda self, pos, key: peeks.append(pos))
    r, live, ran, clock, launched = _answer_runner(
        tmp_path, monkeypatch, keys=[{**ANSWER_KEY, "hold_action": "agents:peek"}])
    seen = {}
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_press(3), *idle(1), *_release(3), *idle(0.25),
        lambda: seen.update(after_hold=r._answer), *_tap(3), *idle(0.25)])
    assert peeks == [3] and seen["after_hold"] is None
    assert r._answer is not None and r._answer.target == "w1:p1"


def test_answer_quick_second_yes_does_not_answer_the_next_agent(tmp_path, monkeypatch):
    live = AnswerLive(asks={"w1:p1": ASK_A, "w1:p2": ASK_B})
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch, live=live)
    seen = {}
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(3), Wait(ARMED), *_tap(12), _sent_done(r), *idle(0.25),
        lambda: seen.update(page=r._answer and r._answer.target),
        *_tap(12), *idle(0.25),                               # B's page is not armed yet
        lambda: seen.update(sends=list(live.sends)),
        Wait(ARMED), *_tap(12), _sent_done(r), *idle(0.25)])
    assert seen["page"] == "w1:p2" and seen["sends"] == [("w1:p1", "1")]
    assert live.sends == [("w1:p1", "1"), ("w1:p2", "y")]


def test_answer_first_open_also_waits_and_draws_yes_no_dimmed(tmp_path, monkeypatch):
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch)
    dock = PictureDock([], clock)
    mark = {}
    m = lambda name: lambda: mark.update({name: len(dock.pictures)})   # noqa: E731
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.25), m("pre"), *_tap(3), m("open"), *_tap(12), *_tap(13), *idle(0.1),
        lambda: mark.update(reads=list(live.ask_reads), still=r._answer is not None),
        m("before"), Wait(ARMED), m("armed")])
    assert mark["reads"] == [] and mark["still"] and live.sends == []
    dimmed = _pics(dock, 12, mark["pre"], mark["open"])
    armed = _pics(dock, 12, mark["before"], mark["armed"])
    assert len(dimmed) == 1 and len(armed) == 1 and armed[0] != dimmed[0]
    assert r._answer.armed


def test_answer_page_forgets_a_held_timer_press(tmp_path, monkeypatch):
    r, live, ran, clock, launched = _answer_runner(
        tmp_path, monkeypatch, keys=[ANSWER_KEY, {"position": 0, "live": "timer"}])
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_press(0), *_tap(3), *idle(0.25), *_tap(11), *idle(0.25),
        *_release(0), *idle(0.25)])
    assert r._answer is None and r._timer_down == {}
    assert r.timers.state(r._timer_id(0, r.by_pos[0]), control_mod.timer_clock()) is None


def test_answer_page_closes_when_answered_at_the_keyboard(tmp_path, monkeypatch):
    r, live, ran, clock, launched = _answer_runner(tmp_path, monkeypatch)
    seen = {}
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(3), *idle(0.25), lambda: seen.update(a=r._answer is not None),
        lambda: setattr(live, "values", dataclasses.replace(live.values, asks={})),
        *idle(0.25)])
    assert seen["a"] and r._answer is None and live.sends == [] and live.ask_reads == []


def test_answer_text_flows_whole_words_cell_by_cell():
    from streamdock.render import _flow, _font
    font, ink = _font(24), (255, 255, 255)
    paras = [("Claude · box-a", ink), ("Run the unit tests for the project now", ink),
             ("Do you want to proceed?", ink)]

    def cells(line):
        return 2 if line >= 3 else 3        # the last key row leaves room for Back
    placed, over, splits = _flow(paras, font, 130, cells, 5)
    assert not over and splits == 0
    assert " ".join(t for *_, t, _ in placed).split() == " ".join(p for p, _ in paras).split()
    for line, cell, text, _ in placed:
        assert cell < cells(line) and font.getlength(text) <= 130
    _, over, _ = _flow(paras, font, 130, cells, 2)
    assert over
    placed, _, splits = _flow([("--watch=false", ink)], font, 110, cells, 3)
    assert splits == 1 and [t for *_, t, _ in placed] == ["--watch=", "false"]
