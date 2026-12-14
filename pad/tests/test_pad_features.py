"""0.6.0 layout features: agent_ignore, agents:peek, agent:<label>:<glob>,
only_if_app, command-then-action, toggle_dim, app rule globs with a manual
pick that wins until focus moves, knob_reverse, the mic/stop icons and the
features list. Nothing here reaches herdr, hyprctl, notify-send or the pad."""
import json
import shlex
import threading
import time as _time

import pytest
from test_control import (
    AgentsLive,
    FakeDock,
    FakeLive,
    FakeToggles,
    PictureDock,
    Wait,
    _desktop_runner,
    _face,
    _live_runner,
    _play,
    _play_pictures,
    _press,
    _release,
    _state,
    _tap,
    _write_set,
    idle,
)

import streamdock.control as control_mod
from streamdock import __version__, launch
from streamdock.cli import FEATURES
from streamdock.control import KeyConfig, agent_jump_argv, key_from_dict, key_to_dict, plan_event
from streamdock.desktop import DesktopState, app_matches, pick_folder
from streamdock.layout import VSD_N1_5548_1002
from streamdock.live import (
    AgentInfo,
    LiveSources,
    LiveValues,
    drop_ignored,
    next_agent,
    parse_agent_slots,
    parse_herdr,
    peek_text,
)
from streamdock.render import icon_names, render_key, ring
from streamdock.sets import PadSettings, load_pad, save_pad, write_current
from streamdock.toggles import file_kind

# ---- agent_ignore ---------------------------------------------------------------
MERGED = json.dumps({"result": {"snapshot": {"focused_pane_id": None, "agents": [
    {"agent_status": "blocked", "pane_id": "box-b/w1:p1", "machine": "box-b",
     "terminal_title_stripped": "helper", "agent": "claude"},
    {"agent_status": "done", "pane_id": "box-b/w1:p2", "machine": "box-b",
     "terminal_title_stripped": "fix-tests", "agent": "claude"},
    {"agent_status": "blocked", "pane_id": "w3:p1", "machine": "",
     "terminal_title_stripped": "helper", "agent": "claude"},
]}}})


def test_ignore_drops_box_b_alice_from_slots_count_and_next_but_keeps_fix_tests():
    text = drop_ignored(MERGED, ["box-b:helper"])
    slots = parse_agent_slots(text)
    assert [(a.machine, a.title) for a in slots] == [("", "helper"), ("box-b", "fix-tests")]
    counts = parse_herdr(text)
    assert counts.waiting == 2 and "box-b/w1:p1" not in counts.ready
    assert next_agent(text, None) == "w3:p1"
    assert next_agent(text, "w3:p1") == "box-b/w1:p2"


def test_ignore_globs_and_local():
    assert [a.pane for a in parse_agent_slots(drop_ignored(MERGED, ["*:hel*"]))] == ["box-b/w1:p2"]
    assert [a.pane for a in parse_agent_slots(drop_ignored(MERGED, ["local:helper"]))] \
        == ["box-b/w1:p1", "box-b/w1:p2"]
    assert drop_ignored(MERGED, []) == MERGED
    assert drop_ignored(None, ["box-b:x"]) is None
    assert drop_ignored("not json", ["box-b:x"]) == "not json"


BUTLER = json.dumps({"result": {"snapshot": {"agents": [
    {"agent_status": "idle", "pane_id": "box-a/w1:p1", "machine": "box-a", "agent": "butler",
     "name": "helper", "terminal_title_stripped": "\u2713 helper"},
    {"agent_status": "idle", "pane_id": "box-a/w1:p2", "machine": "box-a", "agent": "butler",
     "terminal_title_stripped": "user@host: ~"},
    {"agent_status": "done", "pane_id": "box-a/w1:p3", "machine": "box-a", "agent": "claude",
     "terminal_title_stripped": "fix-tests"},
    {"agent_status": "idle", "pane_id": "w9:p1", "machine": "", "agent": "butler",
     "name": "bob", "terminal_title_stripped": "bob"},
]}}})


def _panes(text):
    return [a.pane for a in parse_agent_slots(text)]


def test_agent_info_carries_herdrs_name():
    assert [a.name for a in parse_agent_slots(BUTLER)] == ["", "helper", "", "bob"]


def test_ignore_matches_name_title_or_kind():
    # by name: the title carries a status prefix ("\u2713 helper")
    assert _panes(drop_ignored(BUTLER, ["box-a:helper"])) \
        == ["box-a/w1:p3", "box-a/w1:p2", "w9:p1"]
    # by kind: every butler pane on box-a, the shell-prompt one included
    assert _panes(drop_ignored(BUTLER, ["box-a:butler"])) == ["box-a/w1:p3", "w9:p1"]
    # by title, as before
    assert _panes(drop_ignored(BUTLER, ["box-a:fix-*"])) \
        == ["box-a/w1:p1", "box-a/w1:p2", "w9:p1"]
    assert _panes(drop_ignored(BUTLER, ["box-a:user@host*"])) \
        == ["box-a/w1:p3", "box-a/w1:p1", "w9:p1"]
    assert _panes(drop_ignored(BUTLER, ["local:butler"])) \
        == ["box-a/w1:p3", "box-a/w1:p1", "box-a/w1:p2"]


def test_find_agent_prefers_name_then_title_then_kind():
    from streamdock.live import find_agent
    assert find_agent(BUTLER, "box-a", "helper") == "box-a/w1:p1"          # by name
    assert find_agent(BUTLER, "box-a", "user@*") == "box-a/w1:p2"         # by title
    assert find_agent(BUTLER, "box-a", "claude") == "box-a/w1:p3"         # by kind
    named = json.dumps({"result": {"snapshot": {"agents": [
        {"pane_id": "box-a/w1:p1", "agent": "x", "terminal_title_stripped": "helper"},
        {"pane_id": "box-a/w1:p2", "agent": "x", "name": "helper",
         "terminal_title_stripped": "other"}]}}})
    assert find_agent(named, "box-a", "helper") == "box-a/w1:p2"           # name wins
    assert find_agent(BUTLER, "box-b", "helper") is None


def test_agent_by_name_jumps(tmp_path, monkeypatch):
    live = TitleLive(text=BUTLER)
    r = _live_runner(tmp_path, monkeypatch, [], live=live)[0]
    launched = []
    monkeypatch.setattr(control_mod, "_launch_detached", lambda argv: launched.append(argv))
    r._agent_by_title("agent:box-a:helper").join(2)
    assert launched == [agent_jump_argv("box-a/w1:p1")]


def test_live_sources_leave_ignored_agents_out_unless_asked():
    local = json.dumps({"result": {"snapshot": {"agents": [
        {"agent_status": "blocked", "pane_id": "w1:p1", "terminal_title_stripped": "helper"},
        {"agent_status": "done", "pane_id": "w1:p2", "terminal_title_stripped": "fix-tests"},
    ]}}})
    src = LiveSources(run=lambda argv, timeout=1.0: local)
    src.set_ignore(["local:helper"])
    assert [a.pane for a in parse_agent_slots(src.read_agents())] == ["w1:p2"]
    assert [a.pane for a in parse_agent_slots(src.read_agents(include_ignored=True))] \
        == ["w1:p1", "w1:p2"]
    fields = src._poll_agents()
    assert [a.pane for a in fields["agent_list"]] == ["w1:p2"]
    assert fields["agents"].waiting == 1
    assert [a.pane for a in parse_agent_slots(src.agents_text())] == ["w1:p2"]
    assert len(parse_agent_slots(src.agents_text(include_ignored=True))) == 2


def test_pad_yaml_round_trip_keeps_agent_ignore_and_knob_reverse(tmp_path):
    save_pad(tmp_path, PadSettings(agent_ignore=["box-b:helper*", "local:notes"],
                                   knob_reverse=True))
    pad = load_pad(tmp_path)
    assert pad.agent_ignore == ["box-b:helper*", "local:notes"] and pad.knob_reverse is True
    save_pad(tmp_path, PadSettings())
    text = (tmp_path / "pad.yaml").read_text()
    assert "agent_ignore" not in text and "knob_reverse" not in text
    assert load_pad(tmp_path).agent_ignore == [] and load_pad(tmp_path).knob_reverse is False
    (tmp_path / "pad.yaml").write_text(
        "agent_ignore: [nocolon, 3, ':x', 'box-b:', ' box-b : fix* ']\nknob_reverse: yes-ish\n")
    pad = load_pad(tmp_path)
    assert pad.agent_ignore == ["box-b:fix*"] and pad.knob_reverse is False


def test_runner_passes_agent_ignore_to_the_live_sources(tmp_path, monkeypatch):
    _write_set(tmp_path, "default", [{"position": 0, "label": "A"}])
    write_current(tmp_path, "default")
    save_pad(tmp_path, PadSettings(agent_ignore=["box-b:helper"]))
    live = FakeLive()
    control_mod.Runner(control_mod.Config(), sets_root=tmp_path, live=live,
                       watcher=_NoWatcher(), toggles=FakeToggles(), verbose=False)
    assert live.ignore == ["box-b:helper"]


class _NoWatcher:
    def snapshot(self):
        return DesktopState()


# ---- agents:peek -------------------------------------------------------------------
class PaneRun:
    """A LiveSources ``run`` stand-in for pane reads."""

    def __init__(self, answer="one\ntwo\nthree\n\n"):
        self.calls = []
        self.answer = answer

    def __call__(self, argv, timeout=1.0):
        self.calls.append((argv, timeout))
        return self.answer


def _peek_runner(tmp_path, monkeypatch, agents, run):
    live = LiveSources(run=run)
    r, _, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "live": "agent", "agent_slot": 1, "hold_action": "agents:peek"}],
        live=live)
    r._live_values = LiveValues(agent_list=agents)
    sent = []
    monkeypatch.setattr(launch, "spawn", lambda cmd, **kw: sent.append(cmd))
    r.clock = clock
    return r, sent


FIX = AgentInfo(pane="box-b/w1:p2", kind="claude", title="fix-tests", status="done", machine="box-b")


def _notify(*args):
    return shlex.join(["notify-send", "-a", "Stream Dock", "--", *args])


def test_plan_event_peek():
    k = KeyConfig(position=0, action="agents:peek")
    assert plan_event(False, k, True, True) == (False, ["flash", "peek"])
    assert plan_event(False, KeyConfig(position=0, action="agents:peek", command="x"),
                      True, False) == (False, ["dispatch", "peek"])


def test_peek_reads_the_slots_agent_and_notifies_its_last_lines(tmp_path, monkeypatch):
    run = PaneRun()
    r, sent = _peek_runner(tmp_path, monkeypatch, [FIX], run)
    r._agent_peek(0, r.by_pos[0]).join(2)
    assert run.calls == [(["herdr", "--machine", "box-b", "agent", "read", "w1:p2",
                           "--source", "recent", "--lines", "8", "--format", "text"], 6.0)]
    assert sent == [_notify("box-b · fix-tests", "one\ntwo\nthree")]


def test_peek_on_a_local_agent_names_it_local(tmp_path, monkeypatch):
    run = PaneRun("hello\n")
    local = AgentInfo(pane="w1:p1", kind="claude", title="notes", status="idle")
    r, sent = _peek_runner(tmp_path, monkeypatch, [local], run)
    r._agent_peek(0, r.by_pos[0]).join(2)
    assert run.calls[0][0][:4] == ["herdr", "agent", "read", "w1:p1"]
    assert sent == [_notify("local · notes", "hello")]


def test_peek_on_an_empty_slot_or_a_silent_machine(tmp_path, monkeypatch):
    run = PaneRun(answer=None)
    r, sent = _peek_runner(tmp_path, monkeypatch, [], run)
    t = r._agent_peek(0, r.by_pos[0])
    if t is not None:
        t.join(2)
    assert run.calls == [] and sent == [_notify("No agent here")]
    sent.clear()
    r._live_values = LiveValues(agent_list=[FIX])
    r._agent_peek(0, r.by_pos[0]).join(2)
    assert sent == [_notify("box-b not answering")]


def test_holding_an_agent_key_peeks_and_a_tap_still_jumps(tmp_path, monkeypatch):
    run = PaneRun()
    r, sent = _peek_runner(tmp_path, monkeypatch, [FIX], run)
    peeks = []
    monkeypatch.setattr(r, "_agent_peek", lambda pos, key: peeks.append((pos, key.agent_slot)))
    jumps = []
    monkeypatch.setattr(r, "_agent_press", lambda pos, key: jumps.append(pos))
    clock = r.clock
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.25), *_press(0), *idle(0.75), *_release(0), *idle(0.25),
        *_tap(0), *idle(0.25)])
    assert peeks == [(0, 1)] and jumps == [0]


# ---- agent:<label>:<glob> ------------------------------------------------------------
BOXES = json.dumps({"result": {"snapshot": {"agents": [
    {"agent_status": "working", "pane_id": "w1:p1", "machine": "",
     "terminal_title_stripped": "helper"},
    {"agent_status": "idle", "pane_id": "box-a/w1:p3", "machine": "box-",
     "terminal_title_stripped": "helper-main"},
    {"agent_status": "idle", "pane_id": "box-b/w1:p4", "machine": "box-",
     "terminal_title_stripped": "helper"},
]}}})


class TitleLive(AgentsLive):
    def __init__(self, text=BOXES):
        super().__init__(text=text)
        self.raw_asked = []

    def agents_text(self, max_age=3.0, include_ignored=False):
        self.raw_asked.append(include_ignored)
        return self.text

    def read_agents(self, include_ignored=False):
        self.reads += 1
        return self.fetched


def test_plan_event_agent_by_title():
    k = KeyConfig(position=0, action="agent:box-a:hel*")
    assert plan_event(False, k, True, True) == (False, ["flash", "agent_title"])
    k = KeyConfig(position=0, action="agent:box-a:hel*", command="x")
    assert plan_event(False, k, True, True) == (False, ["flash", "dispatch", "agent_title"])


def test_agent_by_title_jumps_like_a_slot_press(tmp_path, monkeypatch):
    live = TitleLive()
    r, _, ran, clock = _live_runner(tmp_path, monkeypatch, [
        {"position": 0, "label": "Helper", "action": "agent:box-a:hel*"}], live=live)
    launched = []
    monkeypatch.setattr(control_mod, "_launch_detached", lambda argv: launched.append(argv))
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.25), *_tap(0), lambda: _until(lambda: launched), *idle(0.25)])
    assert launched == [agent_jump_argv("box-a/w1:p3")]
    assert live.raw_asked == [True]                 # ignored agents can still be reached


def test_agent_by_title_on_the_local_machine_and_none_found(tmp_path, monkeypatch):
    live = TitleLive()
    r = _live_runner(tmp_path, monkeypatch, [], live=live)[0]
    launched, sent = [], []
    monkeypatch.setattr(control_mod, "_launch_detached", lambda argv: launched.append(argv))
    monkeypatch.setattr(launch, "spawn", lambda cmd, **kw: sent.append(cmd))
    r._agent_by_title("agent:local:helper").join(2)
    assert launched == [agent_jump_argv("w1:p1")]
    r._agent_by_title("agent:box-b:nobody*").join(2)
    assert sent == [_notify("No pane matching nobody* on box-b")]
    assert len(launched) == 1


def test_control_with_agent_by_title_jumps(tmp_path, monkeypatch):
    live = TitleLive()
    r = _live_runner(tmp_path, monkeypatch, [], live=live)[0]
    launched = []
    monkeypatch.setattr(control_mod, "_launch_detached", lambda argv: launched.append(argv))
    r._handle_control(KeyConfig(position=-1, action="agent:box-b:helper"))
    r._agent_thread.join(2)
    assert launched == [agent_jump_argv("box-b/w1:p4")]


def _until(cond, timeout=2.0):
    end = _time.monotonic() + timeout
    while _time.monotonic() < end and not cond():
        _time.sleep(0.005)


# ---- only_if_app ---------------------------------------------------------------------
def test_only_if_app_round_trips():
    k = key_from_dict({"position": 0, "only_if_app": ["foot", "herdr-*"]})
    assert k.only_if_app == ("foot", "herdr-*")
    assert key_to_dict(k)["only_if_app"] == ["foot", "herdr-*"]
    one = key_from_dict({"position": 0, "only_if_app": "Foot"})
    assert one.only_if_app == ("foot",) and key_to_dict(one)["only_if_app"] == "foot"
    assert "only_if_app" not in key_to_dict(key_from_dict({"position": 0}))


def test_app_matches():
    globs = ("foot", "herdr-*")
    assert app_matches(globs, "herdr-box-a") and app_matches(globs, "foot")
    assert not app_matches(globs, "firefox")
    assert not app_matches(globs, None) and not app_matches(globs, "")


def test_app_allows_needs_an_unlocked_matching_window(tmp_path, monkeypatch):
    r = _live_runner(tmp_path, monkeypatch, [])[0]
    k = KeyConfig(position=0, command="x", only_if_app=("foot", "herdr-*"))
    r.watcher.state = DesktopState(available=True, app="herdr-box-a")
    assert r._app_allows(k)
    r.watcher.state = DesktopState(available=True, app="herdr-box-a", locked=True)
    assert not r._app_allows(k)
    r.watcher.state = DesktopState(available=True, app=None)
    assert not r._app_allows(k)
    assert r._app_allows(KeyConfig(position=0, command="x"))
    r.watcher = None                       # no watcher: the cached reading is used
    r._desk = DesktopState(available=True, app="foot")
    assert r._app_allows(k)
    r._desk = DesktopState(available=True, app="firefox")
    assert not r._app_allows(k)


SEND = {"position": 0, "label": "Send", "command": "wtype -k Return",
        "only_if_app": ["foot", "herdr-*"]}


def test_only_if_app_runs_for_a_matching_class_else_flashes_red(tmp_path, monkeypatch):
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [SEND])
    w = r.watcher
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [
        lambda: setattr(w.state, "app", "herdr-box-a"), *idle(0.5), *_tap(0), *idle(0.5),
        lambda: setattr(w.state, "app", "firefox"), *idle(0.5), *_tap(0), *idle(0.5),
        lambda: setattr(w.state, "app", None), *idle(0.5), *_tap(0), *idle(0.5)])
    assert ran == ["wtype -k Return"]
    assert dock.calls.count(("set_position_color", 0, control_mod.DENY_RGB)) == 2
    drawn = [c for c in dock.calls if c[0] in ("set_position_image", "set_position_color")]
    assert drawn[-1] == ("set_position_image", 0)          # the face came back


def test_red_flash_lasts_about_a_third_of_a_second(tmp_path, monkeypatch):
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [SEND])
    r.watcher.state.app = "firefox"
    dock = PictureDock([], clock)
    at = {}
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), lambda: at.setdefault("tap", clock[0]), *_tap(0), *idle(1.0)])
    red = dock.calls.index(("set_position_color", 0, control_mod.DENY_RGB))
    assert ("set_position_image", 0) in dock.calls[red:]
    back = [t for p, t in dock.times if p == 0][-1]
    assert 0.3 <= back - at["tap"] <= 0.5


def test_only_if_app_checks_hold_commands_too(tmp_path, monkeypatch):
    held = {"position": 1, "label": "H", "hold_command": "hold-cmd", "only_if_app": "foot"}
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [held])
    r.watcher.state.app = "firefox"
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.5), *_press(1), *idle(0.75), *_release(1), *idle(0.5),
        lambda: setattr(r.watcher.state, "app", "foot"), *idle(0.5),
        *_press(1), *idle(0.75), *_release(1), *idle(0.5)])
    assert ran == ["hold-cmd"]


class _FlipThenKey:
    """A script step: change the focused app inside the same read that
    delivers the key, so no loop pass runs in between."""

    def __init__(self, flip, event):
        self.flip, self.event = flip, event


class _FlipDock(PictureDock):
    def read_key(self, timeout_ms=None):
        if self.script and isinstance(self.script[0], _FlipThenKey):
            self.clock[0] += self.tick
            step = self.script.pop(0)
            step.flip()
            return step.event
        return super().read_key(timeout_ms)


def test_only_if_app_reads_the_focus_at_press_time(tmp_path, monkeypatch):
    """Focus moved after the last loop pass: the press is judged on the window
    that has focus now, not on the reading cached up to a second ago."""
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [SEND])
    r.watcher.state.app = "foot"
    kid = VSD_N1_5548_1002.position_to_key_id(0)
    flip = lambda: setattr(r.watcher.state, "app", "firefox")  # noqa: E731
    dock = _FlipDock([], clock)
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), _FlipThenKey(flip, (kid, True)), (kid, False), *idle(0.5)])
    assert ran == []
    assert ("set_position_color", 0, control_mod.DENY_RGB) in dock.calls


def test_app_allows_ignores_a_stale_cached_focus(tmp_path, monkeypatch):
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [SEND])
    key = KeyConfig(position=0, command="x", only_if_app=("foot",))
    r._desk = DesktopState(available=True, app="foot")       # last loop pass
    r.watcher.state.app = "firefox"                           # focus moved since
    assert r._app_allows(key) is False
    r.watcher.state.app = "foot"
    r._desk = DesktopState(available=True, app="firefox")
    assert r._app_allows(key) is True


# ---- command first, then the action --------------------------------------------------
def test_hold_with_command_and_action_runs_both_in_order(tmp_path, monkeypatch):
    k = KeyConfig(position=0, hold_command="wtype -k Return", hold_action="agents:next")
    stand_in = control_mod.Runner._hold_stand_in(k)
    assert plan_event(False, stand_in, True, False) == (False, ["dispatch", "agents"])


def test_the_jump_waits_for_the_command_to_finish(tmp_path, monkeypatch):
    live = AgentsLive()
    r = _live_runner(tmp_path, monkeypatch, [], live=live)[0]
    monkeypatch.setattr(r, "_dispatch", control_mod.Runner._dispatch.__get__(r))
    done = threading.Event()
    order = []

    def spawn(cmd, done_event=None, **kw):
        order.append(("spawn", cmd))
        threading.Thread(target=lambda: (done.wait(2), order.append(("exited", cmd)),
                                         done_event and done_event.set()),
                         daemon=True).start()
    monkeypatch.setattr(launch, "spawn", lambda cmd, **kw: spawn(cmd, kw.get("done")))
    monkeypatch.setattr(control_mod, "_launch_detached",
                        lambda argv: order.append(("jump", argv[2])))
    k = KeyConfig(position=-1, command="wtype -k Return", action="agents:next")
    r._apply_effects(FakeDock(), -1, k, ["dispatch", "agents"])
    _time.sleep(0.1)
    assert order == [("spawn", "wtype -k Return")]       # the jump waits ...
    done.set()
    r._agent_thread.join(2)
    assert [o[0] for o in order] == ["spawn", "exited", "jump"]    # ... until it is done


def test_control_runs_its_command_before_its_action(tmp_path, monkeypatch):
    live = AgentsLive()
    r = _live_runner(tmp_path, monkeypatch, [], live=live)[0]
    order = []
    monkeypatch.setattr(r, "_dispatch", lambda key: order.append("command"))
    monkeypatch.setattr(r, "_agents_next", lambda after=None: order.append("action"))
    r._handle_control(KeyConfig(position=-1, command="wtype -k Return", action="agents:next"))
    assert order == ["command", "action"]


# ---- toggle_dim ----------------------------------------------------------------------
def test_toggle_dim_round_trips():
    k = key_from_dict({"position": 0, "toggle_file": "/tmp/x", "toggle_dim": False})
    assert k.toggle_dim is False and key_to_dict(k)["toggle_dim"] is False
    assert key_from_dict({"position": 0}).toggle_dim is True
    assert "toggle_dim" not in key_to_dict(key_from_dict({"position": 0}))


def test_toggle_dim_false_is_undimmed_off_and_ringed_on(tmp_path, monkeypatch):
    toggles = FakeToggles()
    rec = {"position": 0, "label": "Rec", "icon": "record", "color": "red",
           "toggle_file": "/nonexistent/rec.flag", "toggle_dim": False}
    r = _live_runner(tmp_path, monkeypatch, [rec], toggles=toggles)[0]
    kind = file_kind("/nonexistent/rec.flag")
    plain = _face(r, label="Rec", icon="record", color=r.by_pos[0].color)
    toggles.states[kind] = False
    dock = FakeDock()
    r.render_all(dock, full=True)
    assert r._rendered[0].tobytes() == plain.tobytes()             # off: the unlit face
    toggles.states[kind] = True
    r._update_toggles(dock)
    on = r._rendered[0]
    assert on.tobytes() == ring(plain, r.by_pos[0].color).tobytes()
    assert on.tobytes() != plain.tobytes()


def test_ring_draws_a_three_pixel_border_in_the_colour():
    from PIL import Image
    img = Image.new("RGB", (128, 128), (0, 0, 0))
    out = ring(img, (10, 200, 30))
    assert out.getpixel((64, 1)) == (10, 200, 30) and out.getpixel((64, 64)) == (0, 0, 0)
    assert out.getpixel((64, 5)) == (0, 0, 0)
    assert img.getpixel((64, 1)) == (0, 0, 0)                      # the input is kept


# ---- app rule globs and the manual pick -----------------------------------------------
def test_pick_folder_globs_first_match_wins():
    rules = [{"app": "herdr-*", "set": "work"}, {"app": "herdr-box-a", "set": "other"}]
    assert pick_folder(rules, "herdr-box-a", "default", ["default", "work", "other"]) \
        == ("work", "herdr-box-a")
    assert pick_folder(rules, "foot", "default", ["default", "work"]) == ("default", None)
    assert pick_folder([{"app": "code", "set": "work"}], "code", "d", ["d", "work"]) \
        == ("work", "code")


def test_manual_pick_wins_until_the_focused_class_changes(tmp_path, monkeypatch):
    r, w, ran, clock = _desktop_runner(
        tmp_path, monkeypatch, app_rules=[{"app": "herdr-*", "set": "work"}])
    _write_set(tmp_path, "third", [{"position": 0, "label": "T"}])
    seen = []
    _play(r, monkeypatch, clock, [
        lambda: setattr(w.state, "app", "herdr-box-a"), Wait(0.5),
        lambda: seen.append(r.active_folder),                         # the rule: work
        lambda: r._switch_set("set:default"), Wait(0.5),
        lambda: seen.append(r.active_folder),                         # picked by hand
        Wait(3.0), lambda: seen.append(r.active_folder),             # and it stays
        lambda: setattr(w.state, "app", "firefox"), Wait(0.5),
        lambda: seen.append(r.active_folder),
        lambda: setattr(w.state, "app", "herdr-box-b"), Wait(0.5),
        lambda: seen.append(r.active_folder),                         # rules are back
        lambda: write_current(tmp_path, "third"), Wait(2.5),         # the CLI / Berth
        lambda: seen.append(r.active_folder),
        lambda: setattr(w.state, "app", "herdr-box-a"), Wait(0.5),
        lambda: seen.append(r.active_folder),
    ])
    assert seen == ["work", "default", "default", "default", "work", "third", "work"], seen
    assert _state(r)["picked"] == "third"


# ---- knob_reverse ---------------------------------------------------------------------
KNOB_CW, KNOB_CCW = 0x32, 0x33


@pytest.mark.parametrize("reverse, expect", [(False, ["up", "down"]), (True, ["down", "up"])])
def test_knob_reverse_swaps_the_turns(tmp_path, monkeypatch, reverse, expect):
    r, w, ran, clock = _desktop_runner(tmp_path, monkeypatch, knob_reverse=reverse)
    r.cfg.controls = {"knob_cw": KeyConfig(position=-1, command="up"),
                      "knob_ccw": KeyConfig(position=-1, command="down")}
    _play(r, monkeypatch, clock, [*idle(0.25), (KNOB_CW, False), (KNOB_CCW, False)])
    assert ran == expect


# ---- icons, features, version ------------------------------------------------------------
@pytest.mark.parametrize("name", ["mic", "stop"])
def test_new_icons_render(name):
    assert name in icon_names()
    blank = render_key(label=None, icon=None, color=(40, 90, 200))
    drawn = render_key(label=None, icon=name, color=(40, 90, 200))
    assert drawn.getbbox() and drawn.tobytes() != blank.tobytes()


def test_features_and_version():
    for f in ("agent_ignore", "agents_peek", "agent_jump_by_title", "only_if_app",
              "toggle_dim", "app_rule_globs", "knob_reverse"):
        assert f in FEATURES
    assert __version__ == "0.7.0"


def test_timer_notification_goes_through_launch(monkeypatch):
    from streamdock.timers import notify_done
    sent = []
    monkeypatch.setattr(launch, "spawn", lambda cmd, **kw: sent.append(cmd))
    notify_done("Tea")
    assert sent == [shlex.join(["notify-send", "--", "Timer done", "Tea"])]


def test_peek_body_starting_with_a_dash_is_not_an_option(tmp_path, monkeypatch):
    run = PaneRun("- [ ] a bullet\n-x diff line\n")
    r, sent = _peek_runner(tmp_path, monkeypatch, [FIX], run)
    r._agent_peek(0, r.by_pos[0]).join(2)
    assert sent == [_notify("box-b · fix-tests", "- [ ] a bullet\n-x diff line")]
    argv = shlex.split(sent[0])
    assert argv[argv.index("--") + 1:] == ["box-b · fix-tests", "- [ ] a bullet\n-x diff line"]


def test_peek_body_escapes_markup(tmp_path, monkeypatch):
    """mako reads the body as Pango markup: &, < and > in pane text are escaped."""
    run = PaneRun("if a < b && c > d:\n<b>not bold</b> &amp;\n")
    r, sent = _peek_runner(tmp_path, monkeypatch, [FIX], run)
    r._agent_peek(0, r.by_pos[0]).join(2)
    body = "if a &lt; b &amp;&amp; c &gt; d:\n&lt;b&gt;not bold&lt;/b&gt; &amp;amp;"
    assert sent == [_notify("box-b · fix-tests", body)]


def test_peek_text_escapes_markup_characters():
    assert peek_text("x < y & z > w\n\n") == "x &lt; y &amp; z &gt; w"
    assert peek_text("plain") == "plain" and peek_text(None) is None


def test_notify_fallback_keeps_dash_texts_positional(monkeypatch):
    sent = []
    monkeypatch.setattr(launch, "spawn", lambda cmd, **kw: sent.append(cmd))
    monkeypatch.setattr(launch.shutil, "which", lambda name: None if name == "notify-send"
                        else "/usr/bin/omarchy-notification-send")
    launch.notify("-g", "- bullet", app="Stream Dock")
    assert shlex.split(sent[0]) == ["/usr/bin/omarchy-notification-send", "--app-name",
                                    "Stream Dock", " -g", " - bullet"]


def test_hold_rechecks_the_focused_class_when_it_fires(tmp_path, monkeypatch):
    held = {"position": 1, "label": "H", "hold_command": "hold-cmd", "only_if_app": "foot"}
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [held])
    r.watcher.state.app = "foot"
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), *_press(1), lambda: setattr(r.watcher.state, "app", "firefox"),
        Wait(0.75), *_release(1), Wait(0.5)])
    assert ran == []
    assert ("set_position_color", 1, control_mod.DENY_RGB) in dock.calls
    drawn = [c for c in dock.calls if c[0] in ("set_position_image", "set_position_color")]
    assert drawn[-1] == ("set_position_image", 1)
    assert r._hold_down == {} and r._denied == {}


def test_tap_rechecks_the_focused_class_on_release(tmp_path, monkeypatch):
    key = {"position": 1, "label": "T", "command": "tap-cmd", "hold_command": "hold-cmd",
           "only_if_app": "foot"}
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [key])
    r.watcher.state.app = "foot"
    dock = PictureDock([], clock)
    _play_pictures(r, monkeypatch, dock, [
        *idle(0.5), *_press(1), lambda: setattr(r.watcher.state, "app", "firefox"),
        None, *_release(1), Wait(0.5),
        lambda: setattr(r.watcher.state, "app", "foot"), Wait(0.5),
        *_press(1), None, *_release(1), Wait(0.5)])
    assert ran == ["tap-cmd"]                       # only the second, still in foot
    assert dock.calls.count(("set_position_color", 1, control_mod.DENY_RGB)) == 1


def test_control_hold_and_tap_recheck_the_class(tmp_path, monkeypatch):
    r, live, ran, clock = _live_runner(tmp_path, monkeypatch, [], controls=[
        {"name": "circle_1", "command": "tap-c", "hold_command": "hold-c",
         "only_if_app": "foot"}])
    r.watcher.state.app = "foot"
    flip = lambda: setattr(r.watcher.state, "app", "firefox")  # noqa: E731
    _play_pictures(r, monkeypatch, PictureDock([], clock), [
        *idle(0.5), (0x1E, True), flip, Wait(0.75), (0x1E, False), Wait(0.25),
        lambda: setattr(r.watcher.state, "app", "foot"), Wait(0.5),
        (0x1E, True), flip, None, (0x1E, False), Wait(0.25)])
    assert ran == []

