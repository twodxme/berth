"""Toggle keys: which commands are toggles, how their states are read, and the
background source that keeps them fresh."""
import threading
import time

import pytest

from streamdock.toggles import (
    ToggleSources,
    parse_dnd,
    parse_idle,
    parse_mic,
    parse_recording,
    toggle_for,
)


# ---- which commands are toggles ---------------------------------------------------
@pytest.mark.parametrize("command,kind", [
    ("omarchy-audio-output-volume mute-toggle", "mute"),
    ("wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle", "mute"),
    ("omarchy-audio-input-mute", "mic"),
    ("omarchy toggle nightlight", "night"),
    ("omarchy-toggle-nightlight", "night"),
    ("omarchy toggle notification silencing", "dnd"),
    ("omarchy-toggle-notification-silencing", "dnd"),
    ("omarchy capture screenrecording", "recording"),
    ("omarchy-capture-screenrecording", "recording"),
    ("omarchy toggle idle", "awake"),
    ("omarchy-toggle-idle", "awake"),
])
def test_toggle_for_matches_each_table_entry(command, kind):
    assert toggle_for(command) == kind


def test_toggle_for_allows_extra_flags_and_whitespace():
    assert toggle_for("omarchy-capture-screenrecording --with-desktop-audio") == "recording"
    assert toggle_for("  omarchy   toggle\tnightlight  ") == "night"
    assert toggle_for("wpctl  set-mute   @DEFAULT_AUDIO_SINK@ toggle") == "mute"


@pytest.mark.parametrize("command", [
    None, "", "omarchy toggle nightlightx", "omarchy-toggle-nightlightx",
    "omarchy toggle", "firefox", "wpctl set-mute @DEFAULT_AUDIO_SOURCE@ toggle",
    "echo omarchy-toggle-idle",
])
def test_toggle_for_returns_none_for_anything_else(command):
    assert toggle_for(command) is None


# ---- parsers -----------------------------------------------------------------------
def test_parse_dnd():
    assert parse_dnd("on\n") is True
    assert parse_dnd("off\n") is False
    assert parse_dnd("garbage") is None
    assert parse_dnd(None) is None


def test_parse_idle_reads_enabled_from_the_status_json():
    # exactly what `omarchy-toggle-idle --status` prints (omarchy-toggle-idle print_status)
    assert parse_idle('{"enabled":true,"class":"enabled",'
                      '"tooltip":"Allow Idle Lock & Screensaver"}\n') is True
    assert parse_idle('{"enabled":false,"class":"disabled","tooltip":"Stay Awake"}\n') is False
    assert parse_idle("not json") is None
    assert parse_idle('{"enabled":"yes"}') is None
    assert parse_idle(None) is None


def test_parse_recording_reads_the_exit_status():
    # `omarchy-capture-screenrecording --status` prints nothing: it exits 0 while
    # its recorder runs (screenrecording_active) and 1 when it does not.
    assert parse_recording((0, "")) is True
    assert parse_recording((1, "")) is False
    assert parse_recording((2, "")) is None
    assert parse_recording(None) is None


def test_parse_mic_lit_while_live_dim_while_muted():
    assert parse_mic("Volume: 0.80 [MUTED]\n") is False
    assert parse_mic("Volume: 0.29\n") is True
    assert parse_mic("") is None
    assert parse_mic(None) is None


# ---- the background source -----------------------------------------------------------
class StubRun:
    """Answers each status command from ``answers`` and records the calls."""

    def __init__(self, **answers):
        self.answers = {"dnd": (0, "off\n"), "mic": (0, "Volume: 0.50\n"),
                        "recording": (1, ""), "awake": (0, '{"enabled":true}'), **answers}
        self.calls = []
        self.lock = threading.Lock()

    def __call__(self, argv):
        kind = {"omarchy-shell": "dnd", "wpctl": "mic",
                "omarchy-capture-screenrecording": "recording", "omarchy-toggle-idle": "awake"}[argv[0]]
        with self.lock:
            self.calls.append(kind)
        return self.answers[kind]


def _until(cond, timeout=1.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if cond():
            return True
        time.sleep(0.01)
    return False


def test_nothing_is_called_while_no_toggle_is_wanted():
    run = StubRun()
    t = ToggleSources(run=run)
    t.start()
    try:
        time.sleep(0.2)
        assert run.calls == []
        assert t.snapshot() == {"mute": None, "mic": None, "night": None, "dnd": None,
                                "recording": None, "awake": None}
    finally:
        t.stop()


def test_only_the_wanted_toggles_are_read():
    run = StubRun()
    t = ToggleSources(run=run)
    t.start()
    try:
        t.want({"dnd", "night"})
        assert _until(lambda: t.snapshot()["dnd"] is False)
        time.sleep(0.1)
        assert set(run.calls) == {"dnd"}
        t.want({"recording", "awake", "mic"})
        assert _until(lambda: t.snapshot()["recording"] is False
                      and t.snapshot()["awake"] is True and t.snapshot()["mic"] is True)
    finally:
        t.stop()


def test_wanted_toggles_poll_within_two_seconds():
    run = StubRun()
    t = ToggleSources(run=run, poll_seconds=0.05)
    t.start()
    try:
        t.want({"dnd"})
        assert _until(lambda: run.calls.count("dnd") >= 3)
    finally:
        t.stop()
    from streamdock import toggles
    assert toggles.POLL_SECONDS == 5.0


def _fake_minute(t, kinds, clock, stop, end):
    """Run one kind's loop on a fake clock until ``end``: each wait moves the
    clock on instead of sleeping."""
    def wait(event, timeout=None):
        if timeout is None or clock[0] + timeout >= end:      # the minute is [start, end)
            stop.set()
            return True
        clock[0] += timeout
        return False
    t._wait = wait
    t.want(kinds)


def test_an_idle_toggle_is_probed_at_most_twelve_times_a_minute():
    run = StubRun()
    clock = [1000.0]
    stop = threading.Event()
    t = ToggleSources(run=run, monotonic=lambda: clock[0])
    _fake_minute(t, {"dnd"}, clock, stop, 1060.0)
    t._loop("dnd", stop)
    assert 6 <= run.calls.count("dnd") <= 12


def test_refresh_all_re_reads_every_wanted_toggle_soon():
    clock = [1000.0]
    t = ToggleSources(run=StubRun(), monotonic=lambda: clock[0])
    t.want({"dnd", "awake", "night", "file:/nowhere"})
    for e in t._wake.values():
        e.clear()
    t.refresh_all()
    assert set(t._refresh_at) == {"dnd", "awake", "file"}
    assert all(due == 1000.0 + t._refresh_delay for due in t._refresh_at.values())
    assert t._wake["dnd"].is_set() and t._wake["awake"].is_set() and t._wake["file"].is_set()
    assert not t._wake["mic"].is_set()


def test_refresh_re_reads_within_300ms():
    run = StubRun()
    t = ToggleSources(run=run, poll_seconds=60)
    t.start()
    try:
        t.want({"dnd"})
        assert _until(lambda: t.snapshot()["dnd"] is False)
        run.answers["dnd"] = (0, "on\n")
        start = time.monotonic()
        t.refresh("dnd")
        assert _until(lambda: t.snapshot()["dnd"] is True, timeout=0.6)
        assert time.monotonic() - start < 0.4
    finally:
        t.stop()


def test_mute_and_night_come_from_their_feeds():
    t = ToggleSources(run=StubRun())
    t.set_mute(True)
    t.set_night(True)
    assert t.snapshot()["mute"] is False          # muted: the key dims
    assert t.snapshot()["night"] is True
    t.set_mute(False)
    t.set_night(None)
    assert t.snapshot()["mute"] is True and t.snapshot()["night"] is None
    t.set_mute(None)
    assert t.snapshot()["mute"] is None


def test_a_failing_source_reads_unknown_and_logs_once(caplog):
    def boom(argv):
        raise RuntimeError("broken")
    t = ToggleSources(run=boom, poll_seconds=0.02)
    t.start()
    try:
        t.want({"dnd"})
        time.sleep(0.2)
        assert t.snapshot()["dnd"] is None
    finally:
        t.stop()
    assert len([r for r in caplog.records if "dnd" in r.getMessage()]) == 1


def test_a_hanging_source_does_not_hold_back_the_others():
    release = threading.Event()
    run = StubRun()

    def hang_dnd(argv):
        if argv[0] == "omarchy-shell":
            release.wait(5)
            return None
        return run(argv)
    t = ToggleSources(run=hang_dnd)
    t.start()
    try:
        t.want({"dnd", "awake"})
        assert _until(lambda: t.snapshot()["awake"] is True, timeout=0.5)
        start = time.monotonic()
        snap = t.snapshot()                   # never waits on the hung call
        assert time.monotonic() - start < 0.05 and snap["dnd"] is None
    finally:
        release.set()
        t.stop()


def test_awake_asks_the_idle_script_directly():
    # omarchy-toggle-idle answers --status itself; no trip through `omarchy`
    from streamdock.toggles import _READERS
    assert _READERS["awake"][0] == ["omarchy-toggle-idle", "--status"]


# ---- file toggles -------------------------------------------------------------------
def test_toggle_file_lit_when_present(tmp_path):
    from streamdock.toggles import file_kind
    f = tmp_path / "rec.flag"
    kind = file_kind(str(f))
    t = ToggleSources(run=StubRun(), poll_seconds=0.05)
    t.start()
    try:
        t.want({kind})
        assert _until(lambda: t.snapshot().get(kind) is False)
        f.write_text("x")
        assert _until(lambda: t.snapshot().get(kind) is True)
        f.unlink()
        assert _until(lambda: t.snapshot().get(kind) is False)
    finally:
        t.stop()


def test_toggle_file_expands_vars(monkeypatch, tmp_path):
    from streamdock.toggles import file_kind
    monkeypatch.setenv("HOME", str(tmp_path))
    monkeypatch.setenv("FLAGDIR", str(tmp_path / "d"))
    (tmp_path / "d").mkdir()
    (tmp_path / "d" / "on").write_text("x")
    (tmp_path / "home.flag").write_text("x")
    k1, k2, k3 = (file_kind(p) for p in ("$FLAGDIR/on", "~/home.flag", "~/missing"))
    t = ToggleSources(run=StubRun(), poll_seconds=0.05)
    t.start()
    try:
        t.want({k1, k2, k3})
        assert _until(lambda: t.snapshot().get(k3) is False)
        s = t.snapshot()
        assert s[k1] is True and s[k2] is True
    finally:
        t.stop()


def test_toggle_file_refresh_re_reads_soon(tmp_path):
    from streamdock.toggles import file_kind
    f = tmp_path / "x"
    kind = file_kind(str(f))
    t = ToggleSources(run=StubRun(), poll_seconds=60)
    t.start()
    try:
        t.want({kind})
        assert _until(lambda: t.snapshot().get(kind) is False)
        f.write_text("x")
        t.refresh(kind)
        assert _until(lambda: t.snapshot().get(kind) is True, timeout=0.6)
    finally:
        t.stop()
