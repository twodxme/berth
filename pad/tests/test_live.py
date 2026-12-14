"""Live screens: parsers, the sources thread and the drawings (no real wpctl,
D-Bus or /proc; every external call is a stub)."""
import json
import logging
import os
import re
import threading
import time

import pytest

import streamdock.live as live_mod
import streamdock.render as render_mod
from streamdock.live import (
    SAMPLE_VALUES,
    LiveSources,
    LiveValues,
    cpu_percent,
    mem_percent,
    parse_player,
    parse_wpctl,
    pick_player,
    render_live,
)

PX = 128


# ---- parsers -------------------------------------------------------------------
@pytest.mark.parametrize("text, want", [
    ("Volume: 0.45", (45, False)),
    ("Volume: 0.45\n", (45, False)),
    ("Volume: 1.00 [MUTED]", (100, True)),
    ("Volume: 0.45 [MUTED]", (45, True)),
    ("Volume: 1.50", (150, False)),
    ("garbage", None),
    ("", None),
    (None, None),
])
def test_parse_wpctl(text, want):
    assert parse_wpctl(text) == want


STAT_A = "cpu  100 0 100 800 0 0 0 0 0 0\ncpu0 50 0 50 400 0 0 0 0 0 0\n"
STAT_B = "cpu  150 0 150 880 20 0 0 0 0 0\ncpu0 75 0 75 440 10 0 0 0 0 0\n"


def test_cpu_percent_from_two_samples():
    # busy +100 of total +200 (idle 80 + iowait 20 count as idle)
    assert cpu_percent(STAT_A, STAT_B) == 50


def test_cpu_percent_no_change_is_zero():
    assert cpu_percent(STAT_A, STAT_A) == 0


def test_cpu_percent_garbage_raises():
    with pytest.raises(ValueError):
        cpu_percent("nonsense", STAT_B)


MEMINFO = "MemTotal:       1000 kB\nMemFree:         100 kB\nMemAvailable:    390 kB\n"


def test_mem_percent():
    assert mem_percent(MEMINFO) == 61


def test_mem_percent_garbage_raises():
    with pytest.raises(ValueError):
        mem_percent("MemTotal: 0 kB\n")


PLAYING = ('{"type":"s","data":"Playing"}\n'
           '{"type":"a{sv}","data":{"xesam:title":{"type":"s","data":"Song"},'
           '"xesam:artist":{"type":"as","data":["A","B"]}}}\n')


def test_parse_player():
    assert parse_player(PLAYING) == ("Playing", {"title": "Song", "artist": "A, B",
                                                 "playing": True})


def test_parse_player_paused_without_title_has_no_media():
    text = '{"type":"s","data":"Paused"}\n{"type":"a{sv}","data":{}}\n'
    assert parse_player(text) == ("Paused", None)


def test_parse_player_garbage():
    assert parse_player("not json") is None
    assert parse_player(None) is None


def test_pick_player_prefers_playing_then_last_playing_then_paused():
    assert pick_player({"a": "Paused", "b": "Playing"}, None) == "b"
    assert pick_player({"a": "Playing", "b": "Playing"}, "b") == "b"
    assert pick_player({"a": "Paused", "b": "Paused"}, "b") == "b"
    assert pick_player({"a": "Paused", "b": "Stopped"}, "b") == "a"
    assert pick_player({"a": "Stopped"}, None) is None
    assert pick_player({}, "a") is None


# ---- drawings --------------------------------------------------------------------
def _texts(monkeypatch):
    seen = []
    real = render_mod._live_text

    def spy(d, text, *a, **kw):
        seen.append(text)
        return real(d, text, *a, **kw)
    monkeypatch.setattr(render_mod, "_live_text", spy)
    return seen


def _draw(kind, values, style="slate"):
    return render_live(kind, values, color=(40, 120, 200), style=style, key_px=PX,
                       nudge_x=-0.06, nudge_y=0.0)


@pytest.mark.parametrize("style", ["vivid", "slate", "neon"])
@pytest.mark.parametrize("kind", ["volume", "media", "clock", "system"])
def test_render_live_every_kind_and_style(kind, style):
    sample = _draw(kind, SAMPLE_VALUES, style)
    empty = _draw(kind, LiveValues(), style)
    assert sample.size == (PX, PX) and sample.mode == "RGB"
    assert empty.size == (PX, PX)
    assert sample.tobytes() != empty.tobytes()


def test_volume_copy(monkeypatch):
    seen = _texts(monkeypatch)
    _draw("volume", SAMPLE_VALUES)
    assert seen == ["45%"]
    seen.clear()
    _draw("volume", LiveValues(volume=(30, True)))
    assert seen == ["Muted"]
    seen.clear()
    _draw("volume", LiveValues())                       # wpctl failed: not "Muted"
    assert seen == ["--"]


def test_unreadable_volume_is_not_drawn_as_muted():
    unknown = _draw("volume", LiveValues())
    assert unknown.tobytes() != _draw("volume", LiveValues(volume=(30, True))).tobytes()
    assert unknown.tobytes() != _draw("volume", LiveValues(volume=(0, False))).tobytes()


def test_volume_level_changes_the_picture():
    a = _draw("volume", LiveValues(volume=(20, False)))
    b = _draw("volume", LiveValues(volume=(80, False)))
    assert a.tobytes() != b.tobytes()


def test_media_copy(monkeypatch):
    seen = _texts(monkeypatch)
    _draw("media", SAMPLE_VALUES)
    assert seen == ["Song title", "Artist"]
    seen.clear()
    _draw("media", LiveValues())
    assert seen == ["Nothing", "playing"]          # "Nothing playing", on two lines


def test_media_long_title_is_shortened_with_an_ellipsis():
    d = render_mod.ImageDraw.Draw(render_mod.Image.new("RGB", (8, 8)))
    font, text = render_mod._fit_text(d, "A very long song title that never ends", 0.14, 0.66,
                                      upper=False)
    assert text.endswith("…") and len(text) < 30


def test_clock_and_system_copy(monkeypatch):
    seen = _texts(monkeypatch)
    _draw("clock", SAMPLE_VALUES)
    assert seen == ["14:05", "Thu"]
    seen.clear()
    _draw("system", SAMPLE_VALUES)
    assert seen == ["CPU 23%", "MEM 61%"]
    seen.clear()
    _draw("system", LiveValues())
    assert seen == ["CPU --", "MEM --"]


# ---- the sources thread ------------------------------------------------------------
class Stub:
    """Stands in for wpctl / busctl / /proc. Counts calls; can hang."""

    def __init__(self):
        self.volume = "Volume: 0.30"
        self.players = {"org.mpris.MediaPlayer2.x": PLAYING}
        self.calls = []
        self.hang = threading.Event()        # set = calls block
        self.release = threading.Event()
        self.stat = [STAT_A, STAT_B]

    def run(self, argv):
        self.calls.append(argv[0])
        if self.hang.is_set():
            self.release.wait(5)             # a call that hangs (well past any timeout)
            return None
        if argv[0] == "wpctl":
            return self.volume
        if "ListNames" in argv:
            names = ",".join(f'"{n}"' for n in self.players)
            return '{"type":"as","data":[[":1.1",%s]]}' % names
        if "GetNameOwner" in argv:                       # org.mpris.MediaPlayer2.x -> :1.x
            return '{"type":"s","data":":1.%s"}' % argv[-1].rsplit(".", 1)[1]
        return self.players.get(argv[argv.index("get-property") + 1])

    def read(self, path):
        if path == "/proc/stat":
            return self.stat.pop(0) if len(self.stat) > 1 else self.stat[0]
        return MEMINFO


def _no_pactl(argv):
    raise FileNotFoundError(argv[0])


def _sources(stub, **kw):
    opts = dict(run=stub.run, read=stub.read, spawn=_no_pactl, fast_seconds=0.02,
                system_seconds=0.02, volume_fallback_seconds=0.02, names_seconds=0.0,
                now=lambda: time.struct_time((2026, 12, 3, 14, 5, 0, 3, 337, 0)))
    opts.update(kw)
    return LiveSources(**opts)


def _wait_for(pred, timeout=2.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if pred():
            return True
        time.sleep(0.01)
    return False


def test_sources_poll_only_the_wanted_kinds():
    stub = Stub()
    src = _sources(stub)
    src.start()
    try:
        time.sleep(0.15)
        assert stub.calls == []                     # nothing wanted: no calls at all
        src.want({"volume"})
        assert _wait_for(lambda: src.snapshot().volume == (30, False))
        assert set(stub.calls) == {"wpctl"}
        src.want({"media", "system"})
        assert _wait_for(lambda: src.snapshot().media is not None
                         and src.snapshot().mem is not None)
        snap = src.snapshot()
        assert snap.media == {"title": "Song", "artist": "A, B", "playing": True}
        assert snap.mem == 61
        assert _wait_for(lambda: src.snapshot().cpu == 50)
        assert snap.clock == "14:05" and snap.weekday == "Thu"
    finally:
        src.stop()


def test_sources_failures_give_none():
    stub = Stub()
    stub.volume = "wpctl: not found"
    stub.players = {}
    src = _sources(stub)
    src.want({"volume", "media"})
    src.start()
    try:
        assert _wait_for(lambda: stub.calls.count("wpctl") >= 2 and stub.calls.count("busctl") >= 2)
        snap = src.snapshot()
        assert snap.volume is None and snap.media is None
    finally:
        src.stop()


def test_sources_value_goes_back_to_none_when_the_player_vanishes():
    stub = Stub()
    src = _sources(stub)
    src.want({"media"})
    src.start()
    try:
        assert _wait_for(lambda: src.snapshot().media is not None)
        stub.players = {}
        assert _wait_for(lambda: src.snapshot().media is None)
    finally:
        src.stop()


def test_hanging_source_never_blocks_snapshot_or_stop():
    stub = Stub()
    stub.hang.set()
    src = _sources(stub)
    src.want({"volume", "media", "system"})
    src.start()
    try:
        assert _wait_for(lambda: "wpctl" in stub.calls)
        t0 = time.monotonic()
        for _ in range(50):
            src.snapshot()
        assert time.monotonic() - t0 < 0.1
        t0 = time.monotonic()
        src.stop()
        assert time.monotonic() - t0 < 1.0
    finally:
        stub.release.set()
        src.stop()


def test_default_run_has_a_timeout(monkeypatch):
    import subprocess

    import streamdock.live as live_mod
    seen = {}

    def fake_run(argv, **kw):
        seen.update(kw)
        raise subprocess.TimeoutExpired(argv, kw["timeout"])
    monkeypatch.setattr(live_mod.subprocess, "run", fake_run)
    assert live_mod._run(["wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@"]) is None
    assert 0 < seen["timeout"] <= 1.0


# ---- previews and precedence -----------------------------------------------------------
def test_render_key_live_draws_the_sample(tmp_path):
    from PIL import Image
    from typer.testing import CliRunner

    from streamdock.cli import app
    from streamdock.control import DISPLAY_CAL
    out = tmp_path / "k.png"
    r = CliRunner().invoke(app, ["render-key", "--json", '{"position":15,"label":"x"}',
                                 "--out", str(out), "--style", "slate", "--live", "volume"])
    assert r.exit_code == 0, r.output
    want = render_live("volume", SAMPLE_VALUES, color=None, style="slate", key_px=PX,
                       nudge_x=DISPLAY_CAL[0], nudge_y=DISPLAY_CAL[1])
    assert Image.open(out).convert("RGB").tobytes() == want.tobytes()
    bad = CliRunner().invoke(app, ["render-key", "--json", '{"position":0}', "--out",
                                   str(tmp_path / "b.png"), "--style", "slate", "--live", "x"])
    assert bad.exit_code == 1 and not (tmp_path / "b.png").exists()


def test_key_image_precedence(tmp_path):
    from PIL import Image

    from streamdock.control import KeyConfig, key_image
    Image.new("RGB", (32, 32), (255, 0, 0)).save(tmp_path / "a.png")
    full = key_image(KeyConfig(position=0, image="a.png", live="clock"), tmp_path, "slate", PX)
    assert full.getpixel((64, 64)) == (255, 0, 0)                 # image wins over live
    live = key_image(KeyConfig(position=0, live="clock", label="L", icon="lock"), tmp_path,
                     "slate", PX, live=SAMPLE_VALUES)
    clock = render_live("clock", SAMPLE_VALUES, style="slate", key_px=PX)
    assert live.tobytes() == clock.tobytes()                       # live wins over label/icon
    unknown = key_image(KeyConfig(position=0, live="weather", label="L"), tmp_path, "slate", PX)
    plain = key_image(KeyConfig(position=0, label="L"), tmp_path, "slate", PX)
    assert unknown.tobytes() == plain.tobytes()                    # unknown kind: ignored


# ---- the volume subscriber -----------------------------------------------------------
class FakeProc:
    """A ``pactl subscribe`` child: lines are written to its stdout pipe."""

    def __init__(self):
        r, w = os.pipe()
        self.stdout = os.fdopen(r, "r")
        self._w = os.fdopen(w, "w")
        self.code = None
        self.terminated = self.waited = False

    def send(self, line):
        self._w.write(line + "\n")
        self._w.flush()

    def _end(self, code):
        self.code = code
        try:
            self._w.close()
        except OSError:
            pass

    def die(self):
        self._end(1)

    def poll(self):
        return self.code

    def terminate(self):
        self.terminated = True
        self._end(-15)

    def kill(self):
        self._end(-9)

    def wait(self, timeout=None):
        self.waited = True
        return self.code


class Spawner:
    def __init__(self, program="pactl"):
        self.program = program
        self.procs = []

    def __call__(self, argv):
        if argv[0] != self.program:
            raise FileNotFoundError(argv[0])
        self.procs.append(FakeProc())
        return self.procs[-1]


def test_volume_follows_subscriber_events_only():
    stub, spawn = Stub(), Spawner()
    src = _sources(stub, spawn=spawn, volume_safety_seconds=60)
    src.want({"volume"})
    src.start()
    try:
        assert _wait_for(lambda: src.snapshot().volume == (30, False) and spawn.procs)
        time.sleep(0.1)
        reads = stub.calls.count("wpctl")
        assert reads <= 2                                   # no polling while subscribed
        proc = spawn.procs[0]
        proc.send("Event 'change' on sink-input #12")        # an app stream: ignored
        proc.send("Event 'new' on client #5")
        time.sleep(0.1)
        assert stub.calls.count("wpctl") == reads
        stub.volume = "Volume: 0.80 [MUTED]"
        proc.send("Event 'change' on sink #56")
        assert _wait_for(lambda: src.snapshot().volume == (80, True))
        stub.volume = "Volume: 0.50"
        proc.send("Event 'change' on server #1")
        assert _wait_for(lambda: src.snapshot().volume == (50, False))
    finally:
        src.stop()
    assert proc.terminated and proc.waited                 # killed and reaped on stop
    assert len(spawn.procs) == 1


def test_dead_subscriber_falls_back_to_polling_and_retries_with_backoff():
    stub, spawn = Stub(), Spawner()
    clock = [0.0]
    src = _sources(stub, spawn=spawn, volume_safety_seconds=60, monotonic=lambda: clock[0])
    src.want({"volume"})
    src.start()
    try:
        assert _wait_for(lambda: spawn.procs)
        spawn.procs[0].die()
        reads = stub.calls.count("wpctl")
        assert _wait_for(lambda: stub.calls.count("wpctl") >= reads + 5)   # 1 s polling
        assert len(spawn.procs) == 1 and spawn.procs[0].waited           # reaped, no retry yet
        clock[0] += 1.5                                                  # backoff passed
        assert _wait_for(lambda: len(spawn.procs) == 2)
    finally:
        src.stop()
    assert spawn.procs[1].terminated


def test_missing_pactl_polls_and_retries_with_backoff():
    stub = Stub()
    tries = []
    clock = [0.0]

    def missing(argv):
        tries.append(clock[0])
        raise FileNotFoundError("pactl")
    src = _sources(stub, spawn=missing, monotonic=lambda: clock[0])
    src.want({"volume"})
    src.start()
    try:
        assert _wait_for(lambda: stub.calls.count("wpctl") >= 5)
        assert len(tries) == 1
        clock[0] += 1.1
        assert _wait_for(lambda: len(tries) == 2)
        clock[0] += 1.1                                     # backoff doubled to 2 s
        time.sleep(0.1)
        assert len(tries) == 2
        clock[0] += 1.0
        assert _wait_for(lambda: len(tries) == 3)
    finally:
        src.stop()


def test_subscriber_is_killed_when_volume_is_no_longer_wanted():
    stub, spawn = Stub(), Spawner()
    src = _sources(stub, spawn=spawn, volume_safety_seconds=60)
    src.want({"volume"})
    src.start()
    try:
        assert _wait_for(lambda: spawn.procs)
        src.want(set())
        assert _wait_for(lambda: spawn.procs[0].terminated and spawn.procs[0].waited)
        calls = len(stub.calls)
        time.sleep(0.1)
        assert len(stub.calls) == calls                     # idle: nothing runs
    finally:
        src.stop()


# ---- media cost ------------------------------------------------------------------------
def test_media_lists_names_rarely_and_skips_a_failing_player():
    stub = Stub()
    stub.players["org.mpris.MediaPlayer2.y"] = None          # its calls fail (time out)
    argvs = []
    real = stub.run

    def run(argv):
        argvs.append(argv)
        return real(argv)
    clock = [0.0]
    src = _sources(stub, run=run, names_seconds=5.0, skip_seconds=10.0,
                   monotonic=lambda: clock[0])
    src.want({"media"})
    src.start()
    try:
        assert _wait_for(lambda: src.snapshot().media is not None)
        time.sleep(0.2)                                     # many polls at a fixed clock
        lists = [a for a in argvs if "ListNames" in a]
        y = [a for a in argvs if "org.mpris.MediaPlayer2.y" in a]
        assert len(lists) == 2          # first list, then once more after y failed
        assert len(y) == 1              # then skipped
        assert all("--timeout=0.4" in a for a in argvs)
        clock[0] += 10.5                                    # skip and cache both expire
        assert _wait_for(lambda: len([a for a in argvs if "org.mpris.MediaPlayer2.y" in a]) == 2)
    finally:
        src.stop()


# ---- system and logging ---------------------------------------------------------------
def test_cpu_sample_is_dropped_when_system_is_not_wanted():
    stub = Stub()
    stub.stat = [STAT_A, STAT_B, STAT_B]
    src = _sources(stub)
    src.want({"system"})
    src.start()
    try:
        assert _wait_for(lambda: src.snapshot().cpu is not None)
        src.want(set())
        assert src._prev_stat is None
        stub.stat = [STAT_A, STAT_A]
        src.want({"system"})
        assert _wait_for(lambda: src.snapshot().cpu == 0)   # from fresh samples only
    finally:
        src.stop()


def test_source_errors_are_logged_once_until_recovered(caplog):
    stub = Stub()
    broken = [True]
    real = stub.read

    def read(path):
        if broken[0]:
            raise RuntimeError("boom")
        return real(path)
    clock = [0.0]
    src = _sources(stub, read=read, monotonic=lambda: clock[0])
    with caplog.at_level(logging.INFO, logger="streamdock.live"):
        src.want({"system"})
        src.start()
        try:
            assert _wait_for(lambda: len(src._failing) == 1)
            time.sleep(0.15)                                # many failing polls
            errors = [r for r in caplog.records if r.levelno == logging.ERROR]
            assert len(errors) == 1
            clock[0] += 301
            assert _wait_for(lambda: len([r for r in caplog.records
                                          if r.levelno == logging.ERROR]) == 2)
            broken[0] = False
            assert _wait_for(lambda: any("recovered" in r.getMessage() for r in caplog.records))
        finally:
            src.stop()


# ---- the media listener ------------------------------------------------------------------
from streamdock.live import MEDIA_LISTENER, VOLUME_LISTENER, parse_media_event  # noqa: E402


def _player(status, title):
    return ('{"type":"s","data":"%s"}\n{"type":"a{sv}","data":{"xesam:title":'
            '{"type":"s","data":"%s"}}}\n' % (status, title))


def _changed(sender, iface="org.mpris.MediaPlayer2.Player"):
    return json.dumps({"type": "signal", "sender": sender, "path": "/org/mpris/MediaPlayer2",
                       "interface": "org.freedesktop.DBus.Properties",
                       "member": "PropertiesChanged",
                       "payload": {"type": "sa{sv}as", "data": [iface, {}, []]}})


def _owner(name, old, new):
    return json.dumps({"type": "signal", "sender": "org.freedesktop.DBus",
                       "member": "NameOwnerChanged",
                       "payload": {"type": "sss", "data": [name, old, new]}})


X, Y, Z = (f"org.mpris.MediaPlayer2.{c}" for c in "xyz")


def test_listener_commands():
    assert VOLUME_LISTENER == ["pactl", "subscribe"]
    assert MEDIA_LISTENER[:4] == ["busctl", "--user", "monitor", "--json=short"]
    assert any("PropertiesChanged" in a and "/org/mpris/MediaPlayer2" in a
               for a in MEDIA_LISTENER)
    assert any("NameOwnerChanged" in a and "org.mpris.MediaPlayer2" in a
               for a in MEDIA_LISTENER)


def test_parse_media_event():
    assert parse_media_event(_changed(":1.7")) == ("changed", ":1.7", "")
    assert parse_media_event(_changed(":1.7", "org.mpris.MediaPlayer2")) is None
    assert parse_media_event(_owner(X, "", ":1.9")) == ("owner", X, ":1.9")
    assert parse_media_event(_owner(X, ":1.9", "")) == ("owner", X, "")
    assert parse_media_event(_owner("org.other", "", ":1.9")) is None
    assert parse_media_event("not json") is None
    assert parse_media_event('{"type":"signal"}') is None


def _calls(argvs, what):
    """Calls naming ``what``; for a player, only its property reads."""
    return len([a for a in argvs if what in a and (what == "ListNames" or "get-property" in a)])


def _media_sources(stub, **kw):
    argvs = []
    real = stub.run

    def run(argv):
        argvs.append(argv)
        return real(argv)
    spawn = Spawner("busctl")
    return _sources(stub, run=run, spawn=spawn, **kw), spawn, argvs


def test_media_listener_rereads_only_the_affected_player():
    stub = Stub()
    stub.players = {X: _player("Playing", "Song"), Y: _player("Paused", "Other")}
    clock = [0.0]
    src, spawn, argvs = _media_sources(stub, monotonic=lambda: clock[0])
    src.want({"media"})
    src.start()
    try:
        assert _wait_for(lambda: src.snapshot().media is not None and spawn.procs)
        assert src.snapshot().media["title"] == "Song"
        time.sleep(0.2)                                     # no polling with the listener
        assert (_calls(argvs, "ListNames"), _calls(argvs, X), _calls(argvs, Y)) == (1, 1, 1)
        proc = spawn.procs[0]
        stub.players[X] = _player("Paused", "Song 2")
        proc.send(_changed(":1.x"))
        assert _wait_for(lambda: src.snapshot().media["title"] == "Song 2")
        assert (_calls(argvs, "ListNames"), _calls(argvs, X), _calls(argvs, Y)) == (1, 2, 1)
        proc.send(_owner(X, ":1.x", ""))                    # x quits
        assert _wait_for(lambda: src.snapshot().media["title"] == "Other")
        stub.players[Z] = _player("Playing", "New")
        proc.send(_owner(Z, "", ":1.z"))                    # z starts
        assert _wait_for(lambda: src.snapshot().media["title"] == "New")
        assert (_calls(argvs, "ListNames"), _calls(argvs, X), _calls(argvs, Y),
                _calls(argvs, Z)) == (1, 2, 1, 1)
        stub.players[Z] = _player("Paused", "New")
        proc.send(_changed(":1.z"))                          # owner learnt from the event
        assert _wait_for(lambda: not src.snapshot().media["playing"])
        assert _calls(argvs, "ListNames") == 1
        proc.send(_changed(":1.unknown"))                    # unknown sender: full re-read
        assert _wait_for(lambda: _calls(argvs, "ListNames") == 2)
    finally:
        src.stop()
    assert proc.terminated and proc.waited                  # killed and reaped on stop


def test_a_new_player_that_fails_its_first_read_is_read_on_the_safety_pass():
    # A player may announce its name before it exports its object: a failed
    # read right after NameOwnerChanged must not skip it for 10 s.
    stub = Stub()
    stub.players = {X: _player("Paused", "Song")}
    clock = [0.0]
    src, spawn, argvs = _media_sources(stub, monotonic=lambda: clock[0],
                                       media_safety_seconds=5.0, skip_seconds=10.0)
    src.want({"media"})
    src.start()
    try:
        assert _wait_for(lambda: src.snapshot().media is not None and spawn.procs)
        proc = spawn.procs[0]
        stub.players[Z] = None                              # not exported yet: the read fails
        proc.send(_owner(Z, "", ":1.z"))
        assert _wait_for(lambda: _calls(argvs, Z) == 1)
        stub.players[Z] = _player("Playing", "New")
        clock[0] += 5.5                                     # the safety pass, well within 10 s
        proc.send(_changed(":1.x"))                         # wakes the media thread
        assert _wait_for(lambda: src.snapshot().media["title"] == "New")
    finally:
        src.stop()


def test_volume_going_idle_does_not_force_a_media_reread():
    stub = Stub()
    stub.players = {X: _player("Playing", "Song")}
    argvs = []
    real = stub.run

    def run(argv):
        argvs.append(argv)
        return real(argv)
    procs = {}

    def spawn(argv):
        procs[argv[0]] = FakeProc()
        return procs[argv[0]]
    src = _sources(stub, run=run, spawn=spawn, volume_safety_seconds=60, media_safety_seconds=60)
    src.want({"media", "volume"})
    src.start()
    try:
        assert _wait_for(lambda: src.snapshot().media is not None and len(procs) == 2)
        assert _calls(argvs, "ListNames") == 1
        src.want({"media"})                                 # volume idles; media goes on
        assert _wait_for(lambda: procs["pactl"].terminated)
        n = _calls(argvs, X)
        procs["busctl"].send(_changed(":1.x"))
        assert _wait_for(lambda: _calls(argvs, X) == n + 1)
        time.sleep(0.1)
        assert _calls(argvs, "ListNames") == 1              # no full re-read for it
    finally:
        src.stop()


def test_listener_pipe_reads_bad_bytes_as_replacement_characters(monkeypatch):
    seen = {}

    class Popen:
        def __init__(self, argv, **kw):
            seen.update(kw)
    monkeypatch.setattr(live_mod.subprocess, "Popen", Popen)
    live_mod._spawn(["busctl"])
    assert seen["text"] and seen["encoding"] == "utf-8" and seen["errors"] == "replace"


def test_media_listener_has_a_safety_reread():
    stub = Stub()
    src, spawn, argvs = _media_sources(stub, media_safety_seconds=0.1)
    src.want({"media"})
    src.start()
    try:
        assert _wait_for(lambda: _calls(argvs, "ListNames") >= 3)
        assert spawn.procs and len(spawn.procs) == 1
    finally:
        src.stop()


def test_dead_media_listener_falls_back_to_polling_and_retries():
    stub = Stub()
    clock = [0.0]
    src, spawn, argvs = _media_sources(stub, monotonic=lambda: clock[0])
    src.want({"media"})
    src.start()
    try:
        assert _wait_for(lambda: spawn.procs and src.snapshot().media is not None)
        spawn.procs[0].die()
        n = _calls(argvs, X)
        assert _wait_for(lambda: _calls(argvs, X) >= n + 5)          # polling again
        stub.players = {}
        assert _wait_for(lambda: src.snapshot().media is None)       # and still correct
        assert len(spawn.procs) == 1 and spawn.procs[0].waited
        clock[0] += 1.5
        assert _wait_for(lambda: len(spawn.procs) == 2)
        src.want(set())                                              # not wanted: killed
        assert _wait_for(lambda: spawn.procs[1].terminated and spawn.procs[1].waited)
    finally:
        src.stop()


def test_media_falls_back_to_polling_without_busctl_monitor():
    stub = Stub()
    src, spawn, argvs = _media_sources(stub)
    spawn.program = "nothing"                                         # monitor unavailable
    src.want({"media"})
    src.start()
    try:
        assert _wait_for(lambda: _calls(argvs, X) >= 5)
        assert src.snapshot().media["title"] == "Song"
    finally:
        src.stop()


# ---- timer face ------------------------------------------------------------------
def test_timer_face_shows_mm_ss_under_an_hour_and_h_mm_ss_above(monkeypatch):
    from streamdock.timers import TimerState
    seen = _texts(monkeypatch)
    _draw("timer", SAMPLE_VALUES)
    assert seen == ["25:00"]
    seen.clear()
    _draw("timer", LiveValues(timer=TimerState(remaining=7200, running=True, done=False,
                                               total=7200)))
    assert seen == ["2:00:00"]


@pytest.mark.parametrize("style", ["vivid", "slate", "neon"])
def test_timer_faces_differ_by_state(style):
    from streamdock.timers import TimerState

    def face(**kw):
        state = TimerState(**{"remaining": 600.0, "running": True, "done": False,
                              "total": 1500, **kw})
        return _draw("timer", LiveValues(timer=state), style).tobytes()
    running, paused = face(), face(running=False)
    later = face(remaining=599.0)
    done, flash = face(remaining=0.0, running=False, done=True), \
        face(remaining=0.0, running=False, done=True, flash_on=True)
    assert len({running, paused, later, done, flash}) == 5


def test_render_key_live_timer_previews_25_minutes(tmp_path):
    from PIL import Image
    from typer.testing import CliRunner

    from streamdock.cli import app
    from streamdock.control import DISPLAY_CAL
    out = tmp_path / "t.png"
    r = CliRunner().invoke(app, ["render-key", "--json", '{"position":0}', "--out", str(out),
                                 "--style", "slate", "--live", "timer"])
    assert r.exit_code == 0, r.output
    want = render_live("timer", SAMPLE_VALUES, color=None, style="slate", key_px=PX,
                       nudge_x=DISPLAY_CAL[0], nudge_y=DISPLAY_CAL[1])
    assert Image.open(out).convert("RGB").tobytes() == want.tobytes()


# ---- agents (herdr) ----------------------------------------------------------------
from streamdock.live import AgentCounts, next_agent, parse_herdr  # noqa: E402


def _herdr(*agents, focused_pane=None):
    """A ``herdr api snapshot`` reply with these (pane, status[, focused]) agents."""
    rows = [{"agent": "claude", "agent_status": a[1], "pane_id": a[0],
             "focused": bool(a[2]) if len(a) > 2 else False,
             "terminal_title_stripped": "t"} for a in agents]
    return json.dumps({"id": "cli:api:snapshot", "result": {"snapshot": {
        "agents": rows, "focused_pane_id": focused_pane, "panes": [], "version": 1}}})


SNAPSHOT = _herdr(("w1:p1", "idle"), ("w1:p2", "working", True), ("w2:p1", "done"),
                  ("w2:p2", "blocked"), ("w3:p1", "working"), ("w3:p2", "unknown"),
                  ("w3:p3", "blocked"), focused_pane="w1:p2")


def test_parse_herdr_counts_and_orders_the_ready_panes():
    got = parse_herdr(SNAPSHOT)
    assert got == AgentCounts(working=2, waiting=3,
                              ready=["w2:p2", "w3:p3", "w2:p1", "w1:p1"])
    assert parse_herdr(_herdr()) == AgentCounts(working=0, waiting=0, ready=[])


@pytest.mark.parametrize("text", [None, "", "garbage", "{}", '{"result": {}}',
                                  '{"result": {"snapshot": {"agents": 3}}}', "[1, 2]"])
def test_parse_herdr_garbage_is_none(text):
    assert parse_herdr(text) is None


def test_next_agent_skips_the_focused_one_and_cycles():
    # focused pane w1:p2 is working, not ready: start at the top
    assert next_agent(SNAPSHOT, None) == "w2:p2"
    assert next_agent(SNAPSHOT, "w2:p2") == "w3:p3"
    assert next_agent(SNAPSHOT, "w3:p3") == "w2:p1"
    assert next_agent(SNAPSHOT, "w2:p1") == "w1:p1"
    assert next_agent(SNAPSHOT, "w1:p1") == "w2:p2"          # around again
    on_blocked = _herdr(("a", "blocked", True), ("b", "done"), focused_pane="a")
    assert next_agent(on_blocked, None) == "b"              # the snapshot's focus is skipped
    assert next_agent(_herdr(("a", "working")), None) is None
    assert next_agent("garbage", None) is None and next_agent(None, "a") is None


def _agents(working, waiting, phase=0, style="slate"):
    counts = AgentCounts(working=working, waiting=waiting, ready=[])
    return _draw("agents", LiveValues(agents=counts, agents_phase=phase), style).tobytes()


def test_agents_face_copy(monkeypatch):
    seen = []
    real = render_mod._live_text

    def spy(d, text, frac, *a, **kw):
        seen.append((text, frac))
        return real(d, text, frac, *a, **kw)
    monkeypatch.setattr(render_mod, "_live_text", spy)
    _draw("agents", SAMPLE_VALUES)
    (big, big_frac), (small, small_frac) = seen
    assert (big, small) == ("1", "2 working") and big_frac > 2 * small_frac
    seen.clear()
    _draw("agents", LiveValues(agents=AgentCounts(3, 0, [])))
    assert [t for t, _ in seen] == ["3 working"]          # working only: no big "0"
    seen.clear()
    _draw("agents", LiveValues(agents=AgentCounts(0, 0, [])))
    assert [t for t, _ in seen] == ["All quiet"]
    seen.clear()
    _draw("agents", LiveValues())                       # herdr missing / not running
    assert [t for t, _ in seen] == ["--"]


def test_all_quiet_fits_without_an_ellipsis():
    d = render_mod.ImageDraw.Draw(render_mod.Image.new("RGB", (8, 8)))
    for upper in (False, True):
        _, text = render_mod._fit_text(d, "All quiet", 0.13, 0.66, upper=upper)
        assert not text.endswith("…")


@pytest.mark.parametrize("style", ["vivid", "slate", "neon"])
def test_agents_frames_move_only_while_working_or_waiting(style):
    quiet = {_agents(0, 0, p, style) for p in range(8)}
    assert len(quiet) == 1                                  # static: one picture
    spin = [_agents(2, 0, p, style) for p in range(8)]
    assert len(set(spin)) == 8                              # the arc turns
    pulse = [_agents(0, 1, p, style) for p in range(8)]
    assert len(set(pulse)) > 1 and pulse[0] == _agents(0, 1, 8, style)
    # pulse wins over the spinner: with both, the frames follow the pulse only
    both = [_agents(2, 1, p, style) for p in range(8)]
    assert both[1] == both[7] and both[2] == both[6]        # symmetric like the pulse


def test_agents_pulse_eases_between_70_and_100_percent():
    from PIL import ImageStat
    counts = AgentCounts(working=0, waiting=1, ready=[])

    def mean(phase):
        img = render_live("agents", LiveValues(agents=counts, agents_phase=phase),
                          color=(200, 200, 200), style="vivid", key_px=PX)
        return ImageStat.Stat(img.convert("L")).mean[0]
    levels = [mean(p) for p in range(8)]
    assert levels[0] == max(levels)                         # starts at full brightness
    assert 0.65 < min(levels) / levels[0] < 0.75


def test_agents_sample_is_1_waiting_and_2_working():
    assert SAMPLE_VALUES.agents.waiting == 1 and SAMPLE_VALUES.agents.working == 2


def test_render_key_live_agents_previews_the_sample(tmp_path):
    from PIL import Image
    from typer.testing import CliRunner

    from streamdock.cli import app
    from streamdock.control import DISPLAY_CAL
    out = tmp_path / "a.png"
    r = CliRunner().invoke(app, ["render-key", "--json", '{"position":0}', "--out", str(out),
                                 "--style", "slate", "--live", "agents"])
    assert r.exit_code == 0, r.output
    want = render_live("agents", SAMPLE_VALUES, color=None, style="slate", key_px=PX,
                       nudge_x=DISPLAY_CAL[0], nudge_y=DISPLAY_CAL[1])
    assert Image.open(out).convert("RGB").tobytes() == want.tobytes()


class HerdrStub(Stub):
    def __init__(self, text=SNAPSHOT):
        super().__init__()
        self.herdr = text

    def run(self, argv):
        if argv[0] != "herdr":
            return super().run(argv)
        self.calls.append(argv[0])
        if self.hang.is_set():
            self.release.wait(5)
            return None
        return self.herdr


def test_sources_poll_herdr_only_while_agents_are_wanted():
    stub = HerdrStub()
    src = _sources(stub, agents_seconds=0.02)
    src.start()
    try:
        time.sleep(0.1)
        assert stub.calls == []
        src.want({"agents"})
        assert _wait_for(lambda: src.snapshot().agents is not None)
        assert src.snapshot().agents.waiting == 3
        assert src.agents_text() == SNAPSHOT                 # the latest reply, for the jump
        assert set(stub.calls) == {"herdr"}
        stub.herdr = None                                    # herdr gone / not running
        assert _wait_for(lambda: src.snapshot().agents is None)
        assert src.agents_text() is None
        src.want(())
        time.sleep(0.05)
        n = len(stub.calls)
        time.sleep(0.1)
        assert len(stub.calls) == n                          # not wanted: not polled
    finally:
        src.stop()


def test_herdr_snapshot_command_and_default_period():
    assert live_mod.HERDR_SNAPSHOT == ["herdr", "api", "snapshot"]
    assert live_mod.AGENTS_SECONDS == 2.0 and live_mod.CALL_TIMEOUT <= 1.0
    assert "agents" in live_mod.LIVE_KINDS


def test_hanging_herdr_never_blocks_snapshot():
    stub = HerdrStub()
    stub.hang.set()
    src = _sources(stub, agents_seconds=0.02)
    src.want({"agents"})
    src.start()
    try:
        assert _wait_for(lambda: "herdr" in stub.calls)
        t0 = time.monotonic()
        for _ in range(50):
            src.snapshot()
            src.agents_text()
        assert time.monotonic() - t0 < 0.1
        assert src.snapshot().agents is None
    finally:
        stub.release.set()
        src.stop()


# ---- one agent per key (live: agent) -----------------------------------------------
from streamdock.live import AgentInfo, agent_slot_target, parse_agent_slots  # noqa: E402


def _herdr_full(*agents):
    """A snapshot with (pane, status, kind, title) agents (made-up values)."""
    rows = [{"agent": kind, "agent_status": status, "pane_id": pane, "focused": False,
             "terminal_title_stripped": title, "cwd": "/home/someone/project"}
            for pane, status, kind, title in agents]
    return json.dumps({"result": {"snapshot": {"agents": rows, "panes": []}}})


SLOTS = _herdr_full(("w1:p1", "idle", "claude", "Tidy notes"),
                    ("w1:p2", "working", "codex", "Build the thing"),
                    ("w2:p1", "blocked", "claude", "Approve a change"),
                    ("w2:p2", "done", "pi", "Write a poem"),
                    ("w3:p1", "unknown", "claude", "Something else"))


def test_parse_agent_slots_orders_blocked_done_working_idle():
    got = parse_agent_slots(SLOTS)
    assert [a.pane for a in got] == ["w2:p1", "w2:p2", "w1:p2", "w1:p1", "w3:p1"]
    assert got[0] == AgentInfo(pane="w2:p1", kind="claude", title="Approve a change",
                               status="blocked")
    assert got[-1].status == "idle"                     # unknown counts as idle
    assert parse_agent_slots(_herdr()) == []
    # inside a group, the snapshot's order
    two = _herdr_full(("b", "working", "x", "1"), ("a", "working", "x", "2"))
    assert [a.pane for a in parse_agent_slots(two)] == ["b", "a"]


@pytest.mark.parametrize("text", [None, "", "garbage", "{}", '{"result": {}}',
                                  '{"result": {"snapshot": {"agents": 3}}}', "[1, 2]"])
def test_parse_agent_slots_garbage_is_none(text):
    assert parse_agent_slots(text) is None


def _slot_face(agent_list, slot=1, phase=0, style="slate"):
    return render_live("agent", LiveValues(agent_list=agent_list, agents_phase=phase),
                       color=(40, 120, 200), style=style, key_px=PX, slot=slot).tobytes()


def _one(status, title="Do a task"):
    return [AgentInfo(pane="w1:p1", kind="claude", title=title, status=status)]


@pytest.mark.parametrize("style", ["vivid", "slate", "neon"])
def test_agent_faces_differ_by_status_empty_and_unreadable(style):
    faces = [_slot_face(_one(s), style=style) for s in ("blocked", "done", "working", "idle")]
    faces.append(_slot_face([], style=style))                 # empty slot
    faces.append(_slot_face(None, style=style))               # herdr unreadable
    assert len(set(faces)) == 6
    # the slot picks the agent: slot 2 of a one-agent list is empty
    assert _slot_face(_one("done"), slot=2, style=style) == _slot_face([], style=style)


def test_agent_face_copy(monkeypatch):
    seen = []
    real = render_mod._live_text

    def spy(d, text, frac, *a, **kw):
        seen.append(text)
        return real(d, text, frac, *a, **kw)
    monkeypatch.setattr(render_mod, "_live_text", spy)
    _slot_face([])
    assert seen == ["—"]
    seen.clear()
    _slot_face(None)
    assert seen == ["--"]
    seen.clear()
    _slot_face(_one("blocked", "Fix the tests"))
    assert "Fix the tests" in seen
    seen.clear()
    _slot_face(_one("idle", ""))                              # no title: the agent's kind
    assert "claude" in seen


@pytest.mark.parametrize("style", ["vivid", "slate", "neon"])
def test_agent_blocked_pulses_working_spins_done_and_idle_are_still(style):
    for status in ("done", "idle"):
        assert len({_slot_face(_one(status), phase=p, style=style) for p in range(8)}) == 1
    spin = [_slot_face(_one("working"), phase=p, style=style) for p in range(8)]
    assert len(set(spin)) == 8
    pulse = [_slot_face(_one("blocked"), phase=p, style=style) for p in range(8)]
    assert len(set(pulse)) > 1 and pulse[1] == pulse[7]       # eased like the pulse


def test_agent_slot_target_prefers_the_shown_pane():
    # w1:p2 was drawn in slot 1; it is still there, now in slot 3: it wins
    assert agent_slot_target(SLOTS, "w1:p2", 1) == "w1:p2"
    # the shown pane is gone: the slot's agent in this snapshot
    assert agent_slot_target(SLOTS, "w9:p9", 2) == "w2:p2"
    assert agent_slot_target(SLOTS, None, 1) == "w2:p1"
    # an empty slot (and a gone pane on it) jumps nowhere; unreadable too
    assert agent_slot_target(SLOTS, None, 6) is None
    assert agent_slot_target(SLOTS, "w9:p9", 6) is None
    assert agent_slot_target(None, "w1:p2", 1) is None


def test_agent_kind_is_live_and_shares_the_agents_poll():
    assert "agent" in live_mod.LIVE_KINDS and "agent" in live_mod.POLLED_KINDS
    stub = HerdrStub(SLOTS)
    src = _sources(stub, agents_seconds=0.02)
    src.start()
    try:
        src.want({"agent"})
        assert _wait_for(lambda: src.snapshot().agent_list is not None)
        assert [a.pane for a in src.snapshot().agent_list][:2] == ["w2:p1", "w2:p2"]
        assert src.agents_text() == SLOTS
        src.want({"agent", "agents"})                         # one herdr poll for both
        assert not any(t.name == "live-agent" for t in src._threads)
        stub.herdr = "garbage"
        assert _wait_for(lambda: src.snapshot().agent_list is None)
    finally:
        src.stop()


def test_render_key_live_agent_draws_the_sample_in_the_keys_slot(tmp_path):
    from dataclasses import replace

    from PIL import Image
    from typer.testing import CliRunner

    from streamdock.cli import app
    from streamdock.control import DISPLAY_CAL
    from streamdock.live import SAMPLE_AGENT as sample
    assert sample == AgentInfo(pane="w1:p1", kind="claude", title="Fix the tests",
                               status="blocked")
    faces = {}
    for slot in (1, 3, 7):
        out = tmp_path / f"a{slot}.png"
        r = CliRunner().invoke(app, ["render-key", "--json",
                                     json.dumps({"position": 0, "agent_slot": slot}),
                                     "--out", str(out), "--style", "slate", "--live", "agent"])
        assert r.exit_code == 0, r.output
        # the sample's title names the slot, so previews of different slots differ
        agents = [replace(sample, title=f"Agent {n}") for n in range(1, slot + 1)]
        want = render_live("agent", LiveValues(agent_list=agents), color=None,
                           style="slate", key_px=PX, nudge_x=DISPLAY_CAL[0],
                           nudge_y=DISPLAY_CAL[1], slot=slot)
        faces[slot] = Image.open(out).convert("RGB").tobytes()
        assert faces[slot] == want.tobytes()
    assert faces[1] != faces[3] != faces[7]


# ---- agents from several machines --------------------------------------------------
from streamdock.live import merge_snapshots, split_target, target_id  # noqa: E402
from streamdock.sets import MachineRef  # noqa: E402

TAGS = {"local": "", "box-a": "a", "box-b": "b"}
MACHINES = [MachineRef("local", ""), MachineRef("box-a", "a")]


def agent(pane, status):
    return {"agent": "claude", "agent_status": status, "pane_id": pane, "focused": False,
            "terminal_title_stripped": f"Task {pane}"}


def snap(agents, focused=None):
    return json.dumps({"result": {"snapshot": {"agents": agents, "focused_pane_id": focused,
                                               "panes": []}}})


def test_merge_snapshots_tags_and_prefixes_panes():
    local = snap([agent("w1:p1", "blocked")], focused="w1:p1")
    remote = snap([agent("w1:p1", "done")], focused="w1:p1")
    text = merge_snapshots({"local": local, "box-a": remote}, {"local": "", "box-a": "a"})
    slots = parse_agent_slots(text)
    assert [(a.pane, a.machine, a.status) for a in slots] == [("w1:p1", "", "blocked"),
                                                              ("box-a/w1:p1", "a", "done")]
    got = json.loads(text)["result"]["snapshot"]
    assert got["focused_pane_id"] == "w1:p1" and got["stale_machines"] == []
    assert parse_herdr(text).ready == ["w1:p1", "box-a/w1:p1"]


def test_merge_snapshots_focus_comes_from_local_only():
    remote = snap([agent("w1:p1", "done")], focused="w1:p1")
    text = merge_snapshots({"local": snap([]), "box-a": remote}, TAGS)
    assert json.loads(text)["result"]["snapshot"]["focused_pane_id"] is None


def test_merge_snapshots_marks_stale_and_survives_one_bad_reply():
    text = merge_snapshots({"local": snap([agent("w1:p1", "idle")]), "box-a": "garbage",
                            "box-b": None}, TAGS)
    assert json.loads(text)["result"]["snapshot"]["stale_machines"] == ["box-a", "box-b"]
    assert len(parse_agent_slots(text)) == 1


def test_merge_snapshots_all_bad_is_none():
    assert merge_snapshots({"local": None, "box-a": "x"}, TAGS) is None


def test_split_target_round_trip():
    assert split_target(target_id("box-a", "w2:p3")) == ("box-a", "w2:p3")
    assert target_id("local", "w2:p3") == "w2:p3"
    assert split_target("w2:p3") == ("local", "w2:p3")


def test_remote_constants():
    assert live_mod.REMOTE_TIMEOUT == 4.0 and live_mod.REMOTE_COLD_TIMEOUT == 10.0
    assert live_mod.REMOTE_AGENTS_SECONDS == 5.0 and live_mod.REMOTE_STALE_SECONDS == 15.0


class MachinesStub:
    """herdr on the local machine and on box-a/box-b (made-up replies)."""

    def __init__(self):
        self.replies = {"local": snap([agent("w1:p1", "blocked")], focused="w1:p1"),
                        "box-a": snap([agent("w1:p1", "done")]),
                        "box-b": snap([agent("w9:p9", "idle")])}
        self.calls = []                       # (label, timeout)
        self.hang = set()                     # labels whose call hangs
        self.release = threading.Event()
        self.lock = threading.Lock()

    def run(self, argv, timeout=None):
        assert argv[0] == "herdr"
        label = argv[argv.index("--machine") + 1] if "--machine" in argv else "local"
        with self.lock:
            self.calls.append((label, timeout))
        if label in self.hang:
            self.release.wait(10)             # well past REMOTE_TIMEOUT
            return None
        return self.replies.get(label)

    def labels(self):
        with self.lock:
            return [c[0] for c in self.calls]


def _machine_sources(stub, machines=MACHINES, **kw):
    opts = dict(run=stub.run, read=lambda p: None, spawn=_no_pactl, agents_seconds=0.02,
                remote_seconds=0.02, machines=machines)
    opts.update(kw)
    return LiveSources(**opts)


def test_local_only_machines_never_call_remote_and_keep_the_raw_reply():
    stub = MachinesStub()
    src = _machine_sources(stub, machines=[MachineRef("local", "")])
    src.want({"agents"})
    src.start()
    try:
        assert _wait_for(lambda: src.agents_text() is not None)
        assert src.agents_text() == stub.replies["local"]
        time.sleep(0.05)
        assert set(stub.labels()) == {"local"}
    finally:
        src.stop()


def test_remote_machine_is_polled_with_its_timeout_and_merged():
    stub = MachinesStub()
    src = _machine_sources(stub)
    src.want({"agents"})
    src.start()
    try:
        assert _wait_for(lambda: len(src.snapshot().agent_list or []) == 2)
        panes = [(a.pane, a.machine) for a in src.snapshot().agent_list]
        assert panes == [("w1:p1", ""), ("box-a/w1:p1", "a")]
        box_a = [t for label, t in stub.calls if label == "box-a"]
        assert box_a[0] == live_mod.REMOTE_COLD_TIMEOUT          # the first ask may wake ssh
        assert all(t == live_mod.REMOTE_TIMEOUT for t in box_a[1:])
        assert all(t is None for label, t in stub.calls if label == "local")
        assert split_target(next_agent(src.agents_text(), "w1:p1")) == ("box-a", "w1:p1")
    finally:
        src.stop()


def test_remote_machines_are_not_polled_while_agents_are_not_wanted():
    stub = MachinesStub()
    src = _machine_sources(stub)
    src.start()
    try:
        time.sleep(0.1)
        assert stub.labels() == []
    finally:
        src.stop()


def test_remote_reply_older_than_stale_limit_is_dropped():
    stub = MachinesStub()
    clock = [100.0]
    src = _machine_sources(stub, monotonic=lambda: clock[0])
    src.want({"agents"})
    src.start()
    try:
        assert _wait_for(lambda: "box-a/w1:p1" in (src.read_agents() or ""))
        stub.replies["box-a"] = None                      # box-a stops answering
        n = stub.labels().count("box-a")
        assert _wait_for(lambda: stub.labels().count("box-a") > n)
        clock[0] += live_mod.REMOTE_STALE_SECONDS - 1     # the last answer still serves
        assert "box-a/w1:p1" in src.read_agents()
        clock[0] += 2                                     # now it is too old
        text = src.read_agents()
        assert [a.pane for a in parse_agent_slots(text)] == ["w1:p1"]
        assert json.loads(text)["result"]["snapshot"]["stale_machines"] == ["box-a"]
    finally:
        src.stop()


def test_hanging_remote_never_delays_local_poll():
    stub = MachinesStub()
    stub.hang.add("box-a")
    src = _machine_sources(stub)
    src.want({"agents"})
    src.start()
    try:
        assert _wait_for(lambda: "box-a" in stub.labels())
        t0 = time.monotonic()
        text = src.read_agents()
        assert time.monotonic() - t0 < live_mod.CALL_TIMEOUT + 0.5
        assert [a.pane for a in parse_agent_slots(text)] == ["w1:p1"]
        assert _wait_for(lambda: len(src.snapshot().agent_list or []) == 1)
        t0 = time.monotonic()
        for _ in range(50):
            src.snapshot()
            src.agents_text()
        assert time.monotonic() - t0 < 0.1
    finally:
        stub.release.set()
        src.stop()


def test_set_machines_adds_and_drops_remote_machines():
    stub = MachinesStub()
    src = _machine_sources(stub, machines=[MachineRef("local", "")])
    src.want({"agents"})
    src.start()
    try:
        src.set_machines([MachineRef("local", ""), MachineRef("box-b", "b")])
        assert _wait_for(lambda: "box-b/w9:p9" in (src.agents_text() or ""))
        assert [a.machine for a in src.snapshot().agent_list if a.pane.startswith("box-b/")] \
            == ["b"]
        src.set_machines([MachineRef("local", "")])
        assert _wait_for(lambda: src.agents_text() == stub.replies["local"])
        time.sleep(0.05)
        n = stub.labels().count("box-b")
        time.sleep(0.1)
        assert stub.labels().count("box-b") == n          # its thread has ended
    finally:
        src.stop()


# ---- machine tag on an agent face --------------------------------------------------
def _tagged(machine, status="blocked", style="slate", nudge_x=0.0):
    info = AgentInfo(pane="w1:p1", kind="claude", title="Do a task", status=status,
                     machine=machine)
    return render_live("agent", LiveValues(agent_list=[info]), color=(40, 120, 200),
                       style=style, key_px=PX, nudge_x=nudge_x)


def _diff_box(a, b):
    from PIL import ImageChops
    return ImageChops.difference(a.convert("RGB"), b.convert("RGB")).getbbox()


@pytest.mark.parametrize("style", ["vivid", "slate", "neon"])
def test_agent_face_draws_machine_tag(style):
    plain, tagged = _tagged("", style=style), _tagged("a", style=style)
    box = _diff_box(plain, tagged)
    assert box is not None                                  # the tag is drawn
    x0, y0, x1, y1 = box
    assert y0 >= 76 and y1 <= 97              # only in the status line


def test_agent_face_tag_leads_the_status_word(monkeypatch):
    seen = _texts(monkeypatch)
    _tagged("box")
    assert "box \u00b7 Blocked" in seen
    seen.clear()
    _tagged("")
    assert "Blocked" in seen and not any("\u00b7" in t for t in seen)


def test_agent_face_local_tag_is_not_drawn(monkeypatch):
    """A local agent ("" tag) looks exactly as it did before tags existed: the
    plain status word, drawn the old way."""
    for status in ("blocked", "done", "working", "idle"):
        want = _tagged("", status=status)
        with monkeypatch.context() as m:
            m.setattr(live_mod, "_agent_status_line",
                      lambda info: live_mod._AGENT_WORDS[info.status])
            assert _tagged("", status=status).tobytes() == want.tobytes()


@pytest.mark.parametrize("nudge_x", [0.0, -0.06])
@pytest.mark.parametrize("tag", ["a", "bx2", "B", "boxy"])
def test_agent_face_tag_stays_in_the_status_line(tag, nudge_x):
    """Every pixel the tag changes lies in the status line's band (clear of the
    title, the circle and the bar) and inside the inner outline."""
    off = round(nudge_x * PX)
    for style in ("vivid", "slate", "neon"):
        box = _diff_box(_tagged(tag, style=style, nudge_x=nudge_x),
                        _tagged("", style=style, nudge_x=nudge_x))
        assert box is not None
        x0, y0, x1, y1 = box
        assert y0 >= 76 and y1 <= 97, (style, box)   # below the title, above the bar
        assert x0 - off >= 10 and x1 - off <= PX - 10, (style, box)   # inside the outline


# ---- warnings screen ---------------------------------------------------------------
from streamdock._color import parse_color  # noqa: E402
from streamdock.live import pane_warning  # noqa: E402


def test_pane_warning_full_context():
    assert pane_warning("  Opus | ctx ████████▒▒"
                        " 91% (9% left)\n❯ \n") == "full"
    assert pane_warning("ctx ---- 85% (15% left)\n❯ \n") == "full"     # the limit counts


def test_pane_warning_unsent_text():
    assert pane_warning("ctx ▒▒▒ 12% (88% left)\n❯ keep going\n") == "unsent"
    # a full context wins over unsent text
    assert pane_warning("ctx 90% (10% left)\n❯ keep going\n") == "full"


def test_pane_warning_clean_and_garbage():
    assert pane_warning("ctx ---------- 0% (100% left)\n❯\n") is None
    assert pane_warning("  Opus 5.5 (xhigh) think | ctx ---------- 84% (16% left of 1…\n"
                        "❯   \n") is None
    assert pane_warning("") is None and pane_warning("no footer here") is None
    assert pane_warning(None) is None and pane_warning(b"ctx 99%") is None
    assert pane_warning("ctx --- (cut off") is None
    assert pane_warning("used 99% of the disk\n") is None          # no "ctx"


def test_pane_warning_both_footer_forms():
    assert pane_warning("  Opus 5.5 (high) think | ctx #########- 95% (5% left of 1M\u2026\n"
                        "\u276f \n") == "full"
    ruflo = ("  \u258a Project V1.0 \u25cf claude  \u2502  main  \u2502  Opus  "
             "\u2502  \u25cf {}% ctx  \u2502  $0.99\n\u276f \n")
    assert pane_warning(ruflo.format(91)) == "full"
    assert pane_warning(ruflo.format(12)) is None
    assert pane_warning(ruflo.format(12).replace("\u276f ", "\u276f draft")) == "unsent"


def test_pane_warning_uses_the_last_context_match():
    old_above = "the tool said ctx 99% once\n  Opus | ctx ---------- 10% (90% left)\n\u276f \n"
    assert pane_warning(old_above) is None
    assert pane_warning("ctx 10% (90% left)\nnow ctx ######### 90% (10% left)\n") == "full"


def test_warn_constants():
    assert live_mod.WARN_CONTEXT_PERCENT == 85 and live_mod.WARN_SECONDS == 60.0
    assert live_mod.WARN_LINES == 12
    assert "agent_warnings" in live_mod.LIVE_KINDS and "agent_warnings" in live_mod.POLLED_KINDS


def _wagent(pane, status, kind="claude"):
    return dict(agent(pane, status), agent=kind)


class WarnStub(MachinesStub):
    """herdr snapshots plus ``agent read`` replies per (label, pane)."""

    def __init__(self, local, remote=None, pages=None):
        super().__init__()
        self.replies = {"local": snap(local), "box-a": snap(remote or [])}
        self.pages = pages or {}
        self.reads = []                       # (label, pane, argv, timeout)

    def run(self, argv, timeout=None):
        if "read" in argv:
            label = argv[argv.index("--machine") + 1] if "--machine" in argv else "local"
            pane = argv[argv.index("read") + 1]
            with self.lock:
                self.reads.append((label, pane, list(argv), timeout))
            return self.pages.get((label, pane))
        return super().run(argv, timeout)


FULL = "ctx █████████▒ 92% (8% left)\n❯ \n"
UNSENT = "ctx ▒▒ 10% (90% left)\n❯ half a thought\n"
CLEAN = "ctx ▒▒ 10% (90% left)\n❯ \n"


def _warn_sources(stub, machines=MACHINES):
    return _machine_sources(stub, machines=machines, warn_seconds=0.05)


def test_warnings_reads_only_idle_or_done_claude():
    stub = WarnStub([_wagent("w1:p1", "idle"), _wagent("w1:p2", "working"),
                     _wagent("w1:p3", "done", kind="codex"), _wagent("w1:p4", "done"),
                     _wagent("w1:p5", "blocked"), _wagent("-x", "idle")],
                    remote=[_wagent("w1:p1", "done")],
                    pages={("local", "w1:p1"): CLEAN, ("local", "w1:p4"): FULL,
                           ("box-a", "w1:p1"): UNSENT})
    src = _warn_sources(stub)
    src.want({"agent_warnings"})
    src.start()
    try:
        assert _wait_for(lambda: src.snapshot().warnings is not None
                         and len(src.snapshot().warnings) == 2)
        assert src.snapshot().warnings == ["w1:p4", "box-a/w1:p1"]    # slot order
        assert _wait_for(lambda: src.agents_text() is not None)      # it polls agents too
        with stub.lock:
            reads = list(stub.reads)
        assert {(lb, p) for lb, p, _, _ in reads} == {("local", "w1:p1"), ("local", "w1:p4"),
                                                      ("box-a", "w1:p1")}
        argv = {(lb, p): a for lb, p, a, _ in reads}
        assert argv[("local", "w1:p4")] == ["herdr", "agent", "read", "w1:p4", "--source",
                                            "recent", "--lines", "12", "--format", "text"]
        assert argv[("box-a", "w1:p1")] == ["herdr", "--machine", "box-a", "agent", "read",
                                            "w1:p1", "--source", "recent", "--lines", "12",
                                            "--format", "text"]
        assert all(t == live_mod.REMOTE_TIMEOUT for _, _, _, t in reads)
    finally:
        src.stop()


def test_warnings_not_read_while_no_warnings_screen_shows():
    stub = WarnStub([_wagent("w1:p1", "idle")], pages={("local", "w1:p1"): FULL})
    src = _warn_sources(stub)
    src.want({"agents"})
    src.start()
    try:
        assert _wait_for(lambda: src.agents_text() is not None)
        time.sleep(0.1)
        assert stub.reads == [] and src.snapshot().warnings is None
    finally:
        src.stop()


def test_warnings_none_when_herdr_unreadable_and_empty_when_all_clean():
    stub = WarnStub([_wagent("w1:p1", "idle")], pages={("local", "w1:p1"): CLEAN})
    stub.replies["local"] = None
    src = _warn_sources(stub, machines=[MachineRef("local", "")])
    rounds = []
    real = src._poll_agent_warnings

    def counted():
        out = real()
        rounds.append(out)
        return out
    src._poll_agent_warnings = counted
    src.want({"agent_warnings"})
    src.start()
    try:
        assert _wait_for(lambda: len(rounds) >= 2)            # the poll ran (and retried)
        assert rounds[0] == {"warnings": None} and src.snapshot().warnings is None
        assert stub.reads == []
        stub.replies["local"] = snap([_wagent("w1:p1", "idle")])
        assert _wait_for(lambda: src.snapshot().warnings == [])
    finally:
        src.stop()


def _warn_round(src, clock, stub):
    """One agents poll then one warnings round, driven by hand (no threads):
    the remote machines' latest replies are whatever the stub says now."""
    for label in src._remote_wake:
        reply = stub.replies.get(label)
        if reply is None:
            src._remote_reply.pop(label, None)
        else:
            src._remote_reply[label] = (reply, clock[0])
    src._poll_agents()
    out = src._poll_agent_warnings()
    clock[0] += 1.0
    return out["warnings"], src._wait_seconds("agent_warnings")


def _hand_sources(stub, machines):
    clock = [100.0]
    src = LiveSources(run=stub.run, read=lambda p: None, spawn=_no_pactl,
                      monotonic=lambda: clock[0], machines=machines,
                      remote_seconds=5.0, warn_seconds=60.0)
    return src, clock


def test_warnings_round_missing_a_machine_is_retried_soon_once():
    stub = WarnStub([_wagent("w1:p1", "idle")], remote=[_wagent("w1:p1", "done")],
                    pages={("local", "w1:p1"): CLEAN, ("box-a", "w1:p1"): FULL})
    stub.replies["box-a"] = None                      # box-a has not answered yet
    src, clock = _hand_sources(stub, MACHINES)
    assert _warn_round(src, clock, stub) == ([], 5.0)         # missed box-a: soon
    stub.replies["box-a"] = snap([_wagent("w1:p1", "done")])
    assert _warn_round(src, clock, stub) == (["box-a/w1:p1"], 60.0)   # all in: back to slow


def test_warnings_machine_that_stays_down_falls_back_to_warn_seconds():
    machines = [MachineRef("local", ""), MachineRef("box-a", "a"), MachineRef("box-b", "b")]
    stub = WarnStub([_wagent("w1:p1", "idle")], remote=[_wagent("w1:p1", "done")],
                    pages={("local", "w1:p1"): CLEAN, ("box-a", "w1:p1"): CLEAN,
                           ("box-b", "w1:p1"): CLEAN})
    stub.replies["box-b"] = snap([_wagent("w1:p1", "idle")])
    stub.replies["box-a"] = None                      # box-a sleeps
    src, clock = _hand_sources(stub, machines)
    waits = [_warn_round(src, clock, stub)[1] for _ in range(4)]
    assert waits == [5.0, 60.0, 60.0, 60.0]           # one fast retry, then slow
    stub.replies["box-b"] = None                      # box-b goes to sleep too: new outage
    waits = [_warn_round(src, clock, stub)[1] for _ in range(3)]
    assert waits == [5.0, 60.0, 60.0]
    stub.replies["box-a"] = stub.replies["box-b"] = snap([_wagent("w1:p1", "idle")])
    assert _warn_round(src, clock, stub)[1] == 60.0   # every machine back
    stub.replies["box-a"] = None                      # box-a sleeps again: one more retry
    assert [_warn_round(src, clock, stub)[1] for _ in range(2)] == [5.0, 60.0]


def test_warnings_unreadable_herdr_retries_once_then_slows():
    stub = WarnStub([_wagent("w1:p1", "idle")], pages={("local", "w1:p1"): CLEAN})
    stub.replies["local"] = None
    src, clock = _hand_sources(stub, [MachineRef("local", "")])
    rounds = [_warn_round(src, clock, stub) for _ in range(3)]
    assert rounds == [(None, 5.0), (None, 60.0), (None, 60.0)]


# ---- remote calls run in their own process group -----------------------------------
def _gone(pid):
    try:
        with open(f"/proc/{pid}/stat") as f:
            return f.read().rsplit(")", 1)[1].split()[0] == "Z"   # a zombie is gone too
    except (FileNotFoundError, ProcessLookupError, IndexError):
        return True     # exited (or was reaped) while we read its stat


def _spawner(tmp_path):
    """A fake command that starts a child (as herdr starts ssh), notes both
    pids and sleeps; both ignore SIGTERM, so only a SIGKILL ends them."""
    pids = tmp_path / "pids"
    exe = tmp_path / "fake-herdr"
    exe.write_text("#!/bin/sh\ntrap '' TERM\nsleep 30 &\n"
                   f"echo $$ $! > {pids}\nwait\n")
    exe.chmod(0o755)
    return exe, pids


def test_remote_run_timeout_kills_the_whole_group(tmp_path):
    exe, pids = _spawner(tmp_path)
    t0 = time.monotonic()
    assert live_mod._run([str(exe), "--machine", "box-a", "api", "snapshot"],
                         timeout=0.5) is None
    assert time.monotonic() - t0 < 3
    parent, child = (int(p) for p in pids.read_text().split())
    assert _wait_for(lambda: _gone(parent) and _gone(child))


def test_remote_run_returns_stdout(tmp_path):
    exe = tmp_path / "fake-herdr"
    exe.write_text("#!/bin/sh\necho hello \"$2\"\n")
    exe.chmod(0o755)
    assert live_mod._run([str(exe), "--machine", "box-a"], timeout=2) == "hello box-a\n"
    exe.write_text("#!/bin/sh\nexit 3\n")
    assert live_mod._run([str(exe), "--machine", "box-a"], timeout=2) is None
    assert live_mod._run([str(tmp_path / "missing"), "--machine", "box-a"]) is None


def test_current_warnings_keeps_only_agents_still_at_rest():
    agents = [AgentInfo("w1:p1", "claude", "t", "working"), AgentInfo("w1:p2", "claude", "t",
                                                                      "done"),
              AgentInfo("box-a/w1:p1", "claude", "t", "idle", "a")]
    values = LiveValues(warnings=["w1:p1", "w1:p2", "w1:p9", "box-a/w1:p1"], agent_list=agents)
    assert live_mod.current_warnings(values) == ["w1:p2", "box-a/w1:p1"]
    assert live_mod.current_warnings(LiveValues(warnings=["w1:p2"])) is None
    assert live_mod.current_warnings(LiveValues(agent_list=agents)) is None


def test_snapshot_drops_warnings_of_agents_that_started_working():
    stub = WarnStub([_wagent("w1:p1", "idle"), _wagent("w1:p2", "idle")],
                    pages={("local", "w1:p1"): FULL, ("local", "w1:p2"): UNSENT})
    src = _warn_sources(stub, machines=[MachineRef("local", "")])
    src._period["agent_warnings"] = 30.0              # no new pane reads after the first
    src.want({"agent_warnings"})
    src.start()
    try:
        assert _wait_for(lambda: src.snapshot().warnings == ["w1:p1", "w1:p2"])
        stub.replies["local"] = snap([_wagent("w1:p2", "working")])   # p1 gone, p2 busy
        assert _wait_for(lambda: src.snapshot().warnings == [])
    finally:
        src.stop()


def test_warnings_read_at_most_four_panes_at_once():
    agents = [_wagent(f"w1:p{i}", "idle") for i in range(10)]
    busy, peak = [0], [0]
    lock = threading.Lock()

    class Slow(WarnStub):
        def run(self, argv, timeout=None):
            if "read" not in argv:
                return super().run(argv, timeout)
            with lock:
                busy[0] += 1
                peak[0] = max(peak[0], busy[0])
            time.sleep(0.03)
            with lock:
                busy[0] -= 1
            return FULL
    stub = Slow(agents)
    src = _warn_sources(stub, machines=[MachineRef("local", "")])
    src.want({"agent_warnings"})
    src.start()
    try:
        assert _wait_for(lambda: len(src.snapshot().warnings or []) == 10)
        assert peak[0] == 4
    finally:
        src.stop()


def _warn_texts(monkeypatch, values, style="slate"):
    seen = []
    real = render_mod._live_text

    def spy(d, text, frac, cx, cy, fill, **kw):
        seen.append((text, frac, tuple(fill[:3])))
        return real(d, text, frac, cx, cy, fill, **kw)
    monkeypatch.setattr(render_mod, "_live_text", spy)
    _draw("agent_warnings", values, style)
    monkeypatch.setattr(render_mod, "_live_text", real)
    return seen


@pytest.mark.parametrize("style", ["vivid", "slate", "neon"])
def test_warnings_face_count_and_dim_when_zero(monkeypatch, style):
    amber = parse_color("yellow")
    two = _warn_texts(monkeypatch, LiveValues(warnings=["w1:p1", "box-a/w1:p2"]), style)
    (big, big_frac, big_fill), (label, label_frac, label_fill) = two
    assert (big, label) == ("2", "Warnings") and big_frac > 2 * label_frac
    assert big_fill == amber
    zero = _warn_texts(monkeypatch, LiveValues(warnings=[]), style)
    assert [t for t, _, _ in zero] == ["0", "Warnings"]
    assert all(f != amber for _, _, f in zero)
    assert zero[0][2] == zero[1][2]                         # dim: the faint ink throughout
    assert [t for t, _, _ in _warn_texts(monkeypatch, LiveValues(), style)] == ["--"]


def test_warnings_live_fields_and_sample():
    assert live_mod.live_fields("agent_warnings", LiveValues(warnings=["a", "b"])) == ("a", "b")
    assert live_mod.live_fields("agent_warnings", LiveValues()) is None
    assert len(SAMPLE_VALUES.warnings) == 2


def test_render_key_live_agent_warnings_previews_the_sample(tmp_path):
    from PIL import Image
    from typer.testing import CliRunner

    from streamdock.cli import app
    from streamdock.control import DISPLAY_CAL
    out = tmp_path / "w.png"
    r = CliRunner().invoke(app, ["render-key", "--json", '{"position":0}', "--out", str(out),
                                 "--style", "slate", "--live", "agent_warnings"])
    assert r.exit_code == 0, r.output
    want = render_live("agent_warnings", SAMPLE_VALUES, color=None, style="slate", key_px=PX,
                       nudge_x=DISPLAY_CAL[0], nudge_y=DISPLAY_CAL[1])
    assert Image.open(out).convert("RGB").tobytes() == want.tobytes()


# ---- remote health: cold timeout, one line when stale and one when back -------------
class ClockedRemote:
    """box-a's herdr on a fake clock: a failing call uses its whole timeout,
    an answer takes 0.6 s."""

    def __init__(self, clock):
        self.clock = clock
        self.up = False
        self.timeouts = []

    def run(self, argv, timeout=None):
        self.timeouts.append(timeout)
        if self.up:
            self.clock[0] += 0.6
            return snap([agent("w1:p1", "done")])
        self.clock[0] += timeout
        return None


def _remote_health_sources(clock, remote):
    src = LiveSources(run=remote.run, read=lambda p: None, spawn=_no_pactl,
                      monotonic=lambda: clock[0], machines=MACHINES)
    return src, src._new_health()


def test_first_remote_poll_is_cold_then_warm():
    clock = [1000.0]
    remote = ClockedRemote(clock)
    remote.up = True
    src, health = _remote_health_sources(clock, remote)
    for _ in range(3):
        src._poll_remote("box-a", health)
        clock[0] += live_mod.REMOTE_AGENTS_SECONDS
    assert remote.timeouts == [10.0, 4.0, 4.0]


def test_a_stale_machine_logs_once_and_once_when_back(caplog):
    caplog.set_level(logging.INFO, logger="streamdock.live")
    clock = [1000.0]
    remote = ClockedRemote(clock)
    remote.up = True
    src, health = _remote_health_sources(clock, remote)
    assert src._poll_remote("box-a", health) is not None
    remote.up = False
    for _ in range(100):
        clock[0] += live_mod.REMOTE_AGENTS_SECONDS
        assert src._poll_remote("box-a", health) is None
    remote.up = True
    clock[0] += live_mod.REMOTE_AGENTS_SECONDS
    assert src._poll_remote("box-a", health) is not None
    lines = [r.getMessage() for r in caplog.records if r.getMessage().startswith("box-a:")]
    assert len(lines) == 2
    assert lines[0] == "box-a: not answering (timeout 4.0 s)"
    assert re.fullmatch(r"box-a: back after \d+ s, answered in 0\.6 s", lines[1])
    # the poll right after going stale was cold again, the rest warm
    failed = remote.timeouts[1:101]
    assert failed.count(10.0) == 1 and failed.count(4.0) == 99


# ---- yes/no menus (asks) -----------------------------------------------------------
from pathlib import Path  # noqa: E402

from streamdock.live import (  # noqa: E402
    Ask,
    AskReadError,
    answer_argv,
    ask_read_argv,
    parse_ask,
)

ASKS = Path(__file__).parent / "fixtures" / "asks"


def _page(name):
    return (ASKS / f"{name}.txt").read_text(encoding="utf-8")


def test_ask_constants():
    assert live_mod.ASK_SECONDS == 2.0 and live_mod.ASK_LINES == 30
    assert "agent_asks" in live_mod.POLLED_KINDS and "agent_asks" not in live_mod.LIVE_KINDS
    assert live_mod._ALSO_POLL["agent_asks"] == "agents"


def test_parse_ask_claude_bash():
    ask = parse_ask("claude", _page("claude_bash"))
    assert isinstance(ask, Ask)
    assert ask.kind == "claude" and ask.yes == "1" and ask.no == "esc"
    assert ask.question == ("Bash command", "npm test", "Do you want to proceed?")
    assert re.fullmatch(r"[0-9a-f]{64}", ask.fingerprint)


def test_parse_ask_claude_edit():
    ask = parse_ask("claude", _page("claude_edit"))
    assert ask is not None and ask.yes == "1"
    assert ask.question[-1] == "Do you want to make this edit to notes.md?"
    assert len(ask.question) <= 4


def test_parse_ask_codex():
    ask = parse_ask("codex", _page("codex_command"))
    assert ask is not None and ask.kind == "codex" and ask.yes == "y" and ask.no == "esc"
    assert ask.question == ("Would you like to run the following command?",
                            "Reason: the tests need a fresh build",
                            "$ cargo build --release")


def test_parse_ask_cursor_anywhere():
    ask = parse_ask("claude", _page("claude_cursor_on_2"))     # ❯ on 2, a hint line below
    assert ask is not None and ask.yes == "1"
    assert ask.question == ("Bash command", "make clean", "Clear the build cache",
                            "Do you want to proceed?")


def test_parse_ask_keeps_at_most_four_question_lines():
    text = _page("claude_bash").replace(
        "│   npm test                                                   │",
        "│   npm run build &&                                           │\n"
        "│   npm run lint &&                                            │\n"
        "│   npm test                                                   │")
    ask = parse_ask("claude", text)
    assert ask.question == ("npm run build &&", "npm run lint &&", "npm test",
                            "Do you want to proceed?")


def test_parse_ask_rejects_open_question():
    assert parse_ask("claude", _page("claude_open_question")) is None


def test_parse_ask_rejects_list_not_menu():
    assert parse_ask("claude", _page("claude_list_not_menu")) is None


def test_parse_ask_rejects_scrolled_menu():
    assert parse_ask("claude", _page("claude_menu_scrolled_up")) is None


def test_parse_ask_rejects_menu_without_marker_or_no_option():
    bash = _page("claude_bash")
    assert parse_ask("claude", bash.replace("❯ 1. Yes", "  1. Yes")) is None
    assert parse_ask("claude", bash.replace("3. No, and tell", "3. Nope, tell")) is None


def test_parse_ask_rejects_menu_above_the_last_30_lines():
    bash = _page("claude_bash").rstrip("\n").splitlines()
    assert parse_ask("claude", "\n".join(bash + [""] * 15)) is not None   # blanks are fine
    # a long wrapped option pushes the question and "1. Yes" out of the last 30 lines
    tall = "\n".join(bash[:9] + ["│   more of option 2 │"] * 30 + bash[9:])
    assert parse_ask("claude", tall) is None


def test_parse_ask_unknown_kind_none():
    bash = _page("claude_bash")
    assert parse_ask("pi", bash) is None and parse_ask("", bash) is None
    assert parse_ask("claude", None) is None and parse_ask("claude", b"x") is None
    assert parse_ask("claude", "") is None


def test_fingerprint_changes_with_command():
    bash = _page("claude_bash")
    a = parse_ask("claude", bash)
    assert parse_ask("claude", bash).fingerprint == a.fingerprint            # stable
    dollar = bash.replace("  npm test  ", "$ npm test")       # a shape both kinds take
    assert (parse_ask("codex", dollar).fingerprint
            != parse_ask("claude", dollar).fingerprint)                      # kind counts
    other = bash.replace("  npm test  ", "  npm run e2e")
    assert parse_ask("claude", other).fingerprint != a.fingerprint
    # moving the cursor is not a different question
    moved = bash.replace("❯ 1. Yes", "  1. Yes").replace("  2. Yes, and", "❯ 2. Yes, and")
    assert parse_ask("claude", moved).fingerprint == a.fingerprint
    # nor is the bottom of the page scrolling with it
    assert parse_ask("claude", "older output\n" + bash).fingerprint == a.fingerprint


def test_fingerprint_sees_codex_command_below_the_question():
    codex = _page("codex_command")
    a = parse_ask("codex", codex)
    b = parse_ask("codex", codex.replace("cargo build --release", "cargo clean"))
    assert a.fingerprint != b.fingerprint


def test_codex_edits_to_different_files_differ_and_name_the_file():
    a = parse_ask("codex", _page("codex_edit_notes"))
    b = parse_ask("codex", _page("codex_edit_todo"))
    assert a is not None and b is not None and a.yes == "y"
    assert a.question == ("• Edited notes.md (+1 -1)",
                          "Would you like to make the following edits?")
    assert b.question[0] == "• Edited todo.md (+1 -1)"
    assert a.fingerprint != b.fingerprint
    # the diff itself counts too, and an unrelated line above the block does not
    other = _page("codex_edit_notes").replace("+- oat milk", "+- soy milk")
    assert parse_ask("codex", other).fingerprint != a.fingerprint
    assert parse_ask("codex", "older output\n• done.\n" + _page("codex_edit_notes")
                     ).fingerprint == a.fingerprint


def test_codex_prompt_naming_no_command_or_file_is_refused():
    assert parse_ask("codex", _page("codex_edit_unnamed")) is None
    no_cmd = _page("codex_command").replace("  $ cargo build --release\n", "")
    assert parse_ask("codex", no_cmd) is None


def test_codex_command_question_shows_the_command_first_when_reasons_crowd():
    text = _page("codex_command").replace(
        "  Reason: the tests need a fresh build\n",
        "  Reason: the tests need a fresh build\n  and the cache is stale\n"
        "  and the docs say so\n")
    ask = parse_ask("codex", text)
    assert ask is not None and ask.question[0] == "Would you like to run the following command?"
    edit = _page("codex_edit_notes").replace(
        "  Would you like to make the following edits?\n",
        "  Would you like to make the following edits?\n\n  Reason: one\n  two\n  three\n")
    assert parse_ask("codex", edit).question[:2] == (
        "• Edited notes.md (+1 -1)", "Would you like to make the following edits?")


def _framed(page):
    rows = page.rstrip("\n").splitlines()
    width = max(len(r) for r in rows) + 2
    return "\n".join(["╭" + "─" * width + "╮"]
                     + ["│" + r.ljust(width) + "│" for r in rows]
                     + ["╰" + "─" * width + "╯"]) + "\n"


def test_framed_claude_edit_fingerprints_the_diff_above_a_dashed_rule():
    edit = _page("claude_edit").split("────", 1)[1].split("\n", 1)[1]   # below the top rule
    a = parse_ask("claude", _framed(edit))
    b = parse_ask("claude", _framed(edit.replace("+- oat milk", "+- soy milk")))
    assert a is not None and b is not None
    assert a.question[-1] == "Do you want to make this edit to notes.md?"
    assert a.fingerprint != b.fingerprint


def test_ask_read_argv_reads_30_lines():
    assert ask_read_argv("w1:p1") == ["herdr", "agent", "read", "w1:p1", "--source", "recent",
                                      "--lines", "30", "--format", "text"]
    assert ask_read_argv("box-a/w1:p1")[:3] == ["herdr", "--machine", "box-a"]
    assert ask_read_argv("-x") is None and ask_read_argv("box-a/-x") is None


def test_answer_argv_local_remote_and_refusals():
    assert answer_argv("w1:p1", "1") == ["herdr", "agent", "send-keys", "w1:p1", "1"]
    assert answer_argv("w1:p1", "esc") == ["herdr", "agent", "send-keys", "w1:p1", "esc"]
    assert answer_argv("box-a/w1:p2", "y") == ["herdr", "--machine", "box-a", "agent",
                                               "send-keys", "w1:p2", "y"]
    assert answer_argv("-x", "1") is None and answer_argv("box-a/-x", "y") is None
    assert answer_argv("", "1") is None and answer_argv("box-a/", "1") is None
    for key in ("2", "n", "enter", "", "1 ", "Y", "--help"):
        assert answer_argv("w1:p1", key) is None


def _ask_sources(stub, machines=MACHINES, **kw):
    return _machine_sources(stub, machines=machines, ask_seconds=0.05, **kw)


def test_asks_poll_reads_only_blocked_claude_codex():
    stub = WarnStub([_wagent("w1:p1", "blocked"), _wagent("w1:p2", "blocked", kind="codex"),
                     _wagent("w1:p3", "working"), _wagent("w1:p4", "blocked", kind="pi"),
                     _wagent("w1:p5", "idle"), _wagent("w1:p6", "blocked"),
                     _wagent("w1:p7", "done", kind="codex"), _wagent("-x", "blocked")],
                    remote=[_wagent("w1:p1", "blocked")],
                    pages={("local", "w1:p1"): _page("claude_bash"),
                           ("local", "w1:p2"): _page("codex_command"),
                           ("local", "w1:p6"): _page("claude_open_question"),
                           ("box-a", "w1:p1"): _page("claude_edit")})
    src = _ask_sources(stub)
    src.want({"agents"})
    src.start()
    try:
        assert _wait_for(lambda: src.agents_text() is not None)
        time.sleep(0.1)
        assert stub.reads == [] and src.snapshot().asks is None      # not wanted: no reads
        src.want({"agent", "agent_asks"})
        assert _wait_for(lambda: src.snapshot().asks is not None
                         and len(src.snapshot().asks) == 3)
        asks = src.snapshot().asks
        assert set(asks) == {"w1:p1", "w1:p2", "box-a/w1:p1"}
        assert asks["w1:p1"].yes == "1" and asks["w1:p2"].yes == "y"
        assert asks["box-a/w1:p1"].question[-1] == "Do you want to make this edit to notes.md?"
        with stub.lock:
            reads = list(stub.reads)
        assert {(lb, p) for lb, p, _, _ in reads} == {("local", "w1:p1"), ("local", "w1:p2"),
                                                      ("local", "w1:p6"), ("box-a", "w1:p1")}
        assert all(a[a.index("--lines") + 1] == "30" for _, _, a, _ in reads)
        assert all(t == live_mod.REMOTE_TIMEOUT for _, _, _, t in reads)
    finally:
        src.stop()


def test_asks_none_when_herdr_unreadable_and_empty_without_menus():
    stub = WarnStub([_wagent("w1:p1", "blocked")],
                    pages={("local", "w1:p1"): _page("claude_open_question")})
    src = _ask_sources(stub, machines=[MachineRef("local", "")])
    stub.replies["local"] = None
    assert src._poll_agent_asks() == {"asks": None}
    stub.replies["local"] = snap([_wagent("w1:p1", "blocked")])
    src._poll_agents()
    assert src._poll_agent_asks() == {"asks": {}}
    stub.pages.clear()                                     # every read fails
    assert src._poll_agent_asks() == {"asks": None}
    stub.replies["local"] = snap([_wagent("w1:p1", "working")])
    src._poll_agents()
    assert src._poll_agent_asks() == {"asks": {}}          # nobody blocked: nothing read


def test_current_asks_keeps_only_agents_still_blocked():
    a = parse_ask("claude", _page("claude_bash"))
    c = parse_ask("codex", _page("codex_command"))
    agents = [AgentInfo("w1:p1", "claude", "t", "blocked"),
              AgentInfo("w1:p2", "codex", "t", "working"),
              AgentInfo("box-a/w1:p1", "codex", "t", "blocked", "a"),
              AgentInfo("w1:p3", "codex", "t", "blocked")]
    values = LiveValues(asks={"w1:p1": a, "w1:p2": c, "box-a/w1:p1": c, "w1:p9": a,
                              "w1:p3": a}, agent_list=agents)
    # w1:p2 works again, w1:p9 is gone, w1:p3 is now a different kind of agent
    assert live_mod.current_asks(values) == {"w1:p1": a, "box-a/w1:p1": c}
    assert live_mod.current_asks(LiveValues(asks={"w1:p1": a})) is None
    assert live_mod.current_asks(LiveValues(agent_list=agents)) is None


def test_snapshot_drops_asks_no_longer_blocked():
    stub = WarnStub([_wagent("w1:p1", "blocked"), _wagent("w1:p2", "blocked", kind="codex")],
                    pages={("local", "w1:p1"): _page("claude_bash"),
                           ("local", "w1:p2"): _page("codex_command")})
    src = _ask_sources(stub, machines=[MachineRef("local", "")])
    src._period["agent_asks"] = 30.0              # no new pane reads after the first
    src.want({"agent_asks"})
    src.start()
    try:
        assert _wait_for(lambda: len(src.snapshot().asks or {}) == 2)
        with stub.lock:
            stub.replies["local"] = snap([_wagent("w1:p1", "working"),
                                          _wagent("w1:p2", "blocked", kind="codex")])
        assert _wait_for(lambda: set(src.snapshot().asks or {}) == {"w1:p2"})
    finally:
        src.stop()


def _ask_round(src):
    """One agents poll and one asks round, stored as the threads would."""
    src._values.agent_list = src._poll_agents()["agent_list"]
    src._values.asks = src._poll_agent_asks()["asks"]
    return src.snapshot().asks


def _reads_of(stub, pane):
    with stub.lock:
        return sum(1 for _, p, _, _ in stub.reads if p == pane)


def test_failed_pane_read_keeps_the_previous_ask_until_unblocked():
    stub = WarnStub([_wagent("w1:p1", "blocked"), _wagent("w1:p2", "blocked", kind="codex")],
                    pages={("local", "w1:p1"): _page("claude_bash"),
                           ("local", "w1:p2"): _page("codex_command")})
    clock = [0.0]
    src = _ask_sources(stub, machines=[MachineRef("local", "")], monotonic=lambda: clock[0])
    first = _ask_round(src)
    assert set(first) == {"w1:p1", "w1:p2"}
    clock[0] = 20.0                                   # both due for a fresh read
    stub.pages.pop(("local", "w1:p1"))                # ... and w1:p1's read fails
    asks = _ask_round(src)
    assert asks == first                              # its Ask stays: the page stays open
    clock[0] = 22.0
    n = _reads_of(stub, "w1:p1")
    stub.pages.clear()                                # every read fails now
    assert _ask_round(src) == first                   # still kept, not None
    assert _reads_of(stub, "w1:p1") == n + 1          # a failed pane is retried every round
    stub.replies["local"] = snap([_wagent("w1:p1", "working"),
                                  _wagent("w1:p2", "blocked", kind="codex")])
    assert set(_ask_round(src)) == {"w1:p2"}          # dropped once it no longer blocks
    stub.replies["local"] = snap([_wagent("w1:p1", "blocked"),
                                  _wagent("w1:p2", "blocked", kind="codex")])
    assert set(_ask_round(src)) == {"w1:p2"}          # blocked again: never the old Ask
    assert src.send_answer("w1:p2", "y") is True      # the fake herdr took it
    assert not _ask_round(src)                        # answered: its old Ask is not kept


def test_known_ask_pane_is_reread_only_every_ten_seconds():
    assert live_mod.ASK_KNOWN_SECONDS == 10.0
    stub = WarnStub([_wagent("w1:p1", "blocked"), _wagent("w1:p2", "blocked")],
                    pages={("local", "w1:p1"): _page("claude_bash"),
                           ("local", "w1:p2"): _page("claude_open_question")})
    clock = [0.0]
    src = _ask_sources(stub, machines=[MachineRef("local", "")], monotonic=lambda: clock[0])
    assert set(_ask_round(src)) == {"w1:p1"}
    for t in (2.0, 4.0, 6.0, 8.0):                    # every 2 s round
        clock[0] = t
        assert set(_ask_round(src)) == {"w1:p1"}
    assert _reads_of(stub, "w1:p1") == 1              # its Ask is known: not read again yet
    assert _reads_of(stub, "w1:p2") == 5              # no menu known there: read each round
    clock[0] = 10.0
    _ask_round(src)
    assert _reads_of(stub, "w1:p1") == 2              # 10 s on: read again
    # a newly blocked agent is read in the very next round
    stub.replies["local"] = snap([_wagent("w1:p1", "blocked"), _wagent("w1:p2", "blocked"),
                                  _wagent("w1:p3", "blocked", kind="codex")])
    stub.pages[("local", "w1:p3")] = _page("codex_command")
    clock[0] = 12.0
    assert set(_ask_round(src)) == {"w1:p1", "w1:p3"}
    assert _reads_of(stub, "w1:p1") == 2
    # the send path always reads fresh, and a sent answer forgets the known Ask
    n = _reads_of(stub, "w1:p1")
    assert src.read_ask("w1:p1") == parse_ask("claude", _page("claude_bash"))
    assert _reads_of(stub, "w1:p1") == n + 1
    assert src.send_answer("w1:p1", "1") is True              # the fake herdr took it
    clock[0] = 13.0
    _ask_round(src)
    assert _reads_of(stub, "w1:p1") == n + 2          # answered: read afresh next round


def test_read_ask_reads_fresh_and_tells_unreachable_from_no_menu():
    stub = WarnStub([_wagent("w1:p1", "blocked"), _wagent("w1:p2", "blocked", kind="codex")],
                    remote=[_wagent("w1:p1", "blocked")],
                    pages={("local", "w1:p1"): _page("claude_bash"),
                           ("local", "w1:p2"): _page("codex_command"),
                           ("box-a", "w1:p1"): _page("claude_menu_scrolled_up")})
    src = _ask_sources(stub)
    src._remote_reply["box-a"] = (stub.replies["box-a"], src._mono())
    src._values.agent_list = src._poll_agents()["agent_list"]
    ask = src.read_ask("w1:p1")
    assert ask == parse_ask("claude", _page("claude_bash"))
    assert src.read_ask("w1:p2").yes == "y"                  # its kind comes from herdr
    assert src.read_ask("box-a/w1:p1") is None               # read, but no menu now
    last = stub.reads[-1]
    assert last[2] == ask_read_argv("box-a/w1:p1") and last[3] == live_mod.REMOTE_TIMEOUT
    stub.pages.pop(("local", "w1:p1"))                      # the read fails
    with pytest.raises(AskReadError):
        src.read_ask("w1:p1")
    assert src.read_ask("w1:p9") is None and src.read_ask("-x") is None   # unknown agent
    n = len(stub.reads)
    src.read_ask("w1:p9")
    assert len(stub.reads) == n                               # ... is never read


def test_parse_ask_rejects_plan_approval_and_trust_folder():
    assert parse_ask("claude", _page("claude_plan_approval")) is None
    assert parse_ask("claude", _page("claude_trust_folder")) is None


def test_parse_ask_option_one_must_be_a_plain_yes():
    bash = _page("claude_bash")
    for other in ("1. Yes, and auto-accept edits", "1. Yes, I trust this folder",
                  "1. Yes please", "1. Yesterday"):
        assert parse_ask("claude", bash.replace("1. Yes   ", other + " ")) is None, other
    # a plain "1. Yes" menu whose question speaks of trust or a plan is no permission
    for q in ("Do you trust the files in this folder?", "Shall I keep this plan?",
              "Auto-accept edits from now on?"):
        assert parse_ask("claude", bash.replace("Do you want to proceed?", q)) is None, q
    # ... but a command that mentions a plan is fine
    plan = bash.replace("  npm test  ", "  terraform plan")
    assert parse_ask("claude", plan).question[1] == "terraform plan"


def test_fingerprint_covers_the_whole_edit_diff():
    edit = _page("claude_edit")
    a = parse_ask("claude", edit)
    b = parse_ask("claude", edit.replace("+- oat milk", "+- rice milk"))
    assert a.question == b.question                    # the same file, shown alike
    assert a.fingerprint != b.fingerprint              # ... but another change


def test_fingerprint_covers_every_line_of_a_long_command():
    def long_command(first):
        return _page("claude_bash").replace(
            "│   npm test                                                   │",
            f"│   {first} &&                                     │\n"
            "│   npm run build &&                                           │\n"
            "│   npm run lint &&                                            │\n"
            "│   npm test                                                   │")
    a = parse_ask("claude", long_command("git stash"))
    b = parse_ask("claude", long_command("git reset"))
    assert a.question == b.question == ("npm run build &&", "npm run lint &&", "npm test",
                                        "Do you want to proceed?")
    assert a.fingerprint != b.fingerprint


def test_send_answer_runs_answer_argv_with_the_remote_timeout():
    calls = []
    replies = {"ok": "", "fail": None}
    mode = ["ok"]

    def run(argv, timeout=1.0):
        calls.append((argv, timeout))
        if mode[0] == "boom":
            raise OSError("gone")
        return replies[mode[0]]
    src = LiveSources(run=run)
    assert src.send_answer("box-a/w1:p2", "y") is True
    assert calls[-1] == (answer_argv("box-a/w1:p2", "y"), live_mod.REMOTE_TIMEOUT)
    mode[0] = "fail"
    assert src.send_answer("w1:p1", "esc") is False
    mode[0] = "boom"
    assert src.send_answer("w1:p1", "1") is False
    n = len(calls)
    assert src.send_answer("-x", "1") is False and src.send_answer("w1:p1", "2") is False
    assert len(calls) == n                                      # refused: never run
