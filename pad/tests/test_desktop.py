"""Desktop watcher: parsing, brightness/folder decisions and the event-socket thread.
Nothing here talks to the real Hyprland: hyprctl is a stub or a missing path and
the event socket is a temp UNIX socket."""
import json
import os
import socket
import stat
import threading
import time

import pytest

from streamdock.desktop import (
    DesktopState,
    DesktopWatcher,
    effective_brightness,
    hyprlock_running,
    list_window_classes,
    parse_event,
    parse_monitors,
    parse_temperature,
    pick_folder,
)
from streamdock.sets import PadSettings


# ---- parsing -------------------------------------------------------------------
def test_parse_monitors():
    off = {"name": "DP-1", "dpmsStatus": False}
    on = {"name": "DP-2", "dpmsStatus": True}
    assert parse_monitors(json.dumps([off, dict(off, name="DP-2")])) is True
    assert parse_monitors(json.dumps([off, on])) is False
    assert parse_monitors("[]") is False
    assert parse_monitors("not json") is False
    assert parse_monitors(json.dumps({"dpmsStatus": False})) is False


def test_parse_temperature():
    assert parse_temperature("4000") == 4000
    assert parse_temperature("6000\n") == 6000
    assert parse_temperature("error") is None
    assert parse_temperature("") is None


def test_parse_event():
    assert parse_event("activewindow>>Code,main.py") == "code"
    assert parse_event("activewindow>>firefox,a, b, c\n") == "firefox"
    assert parse_event("activewindow>>,") == ""
    assert parse_event("workspace>>2") is None
    assert parse_event("activewindowv2>>55d0") is None


# ---- decisions -----------------------------------------------------------------
def _pad(**kw):
    return PadSettings(brightness=80, night_brightness=25, **kw)


def _state(**kw):
    return DesktopState(**{"available": True, "locked": False, "screens_off": False,
                           "night": False, "app": None, **kw})


@pytest.mark.parametrize("away_off,locked,screens_off,night_dim,night,want", [
    (False, False, False, False, False, 80),
    (False, True, False, False, False, 80),      # away_off off: locking changes nothing
    (False, False, True, False, False, 80),
    (True, False, False, False, False, 80),
    (True, True, False, False, False, None),
    (True, False, True, False, False, None),
    (True, True, True, True, True, None),        # away beats night
    (False, False, False, True, False, 80),
    (False, False, False, False, True, 80),      # night without night_dim
    (False, False, False, True, True, 25),
    (True, False, False, True, True, 25),
    (False, True, True, True, True, 25),
])
def test_effective_brightness(away_off, locked, screens_off, night_dim, night, want):
    pad = _pad(away_off=away_off, night_dim=night_dim)
    assert effective_brightness(pad, _state(locked=locked, screens_off=screens_off,
                                            night=night)) == want


def test_pick_folder():
    rules = [{"app": "code", "set": "work"}]
    folders = ["default", "work"]
    assert pick_folder(rules, "code", "default", folders) == ("work", "code")
    assert pick_folder(rules, "firefox", "default", folders) == ("default", None)
    assert pick_folder(rules, None, "default", folders) == ("default", None)
    assert pick_folder(rules, "", "default", folders) == ("default", None)
    assert pick_folder([{"app": "code", "set": "gone"}], "code", "default", folders) \
        == ("default", None)


# ---- system probes -------------------------------------------------------------
def test_hyprlock_running(tmp_path):
    for pid, comm in (("1", "systemd"), ("42", "hyprlock"), ("self", "x")):
        (tmp_path / pid).mkdir()
        (tmp_path / pid / "comm").write_text(comm + "\n")
    assert hyprlock_running(str(tmp_path)) is True
    (tmp_path / "42" / "comm").write_text("bash\n")
    assert hyprlock_running(str(tmp_path)) is False
    assert hyprlock_running(str(tmp_path / "missing")) is False


def _stub(path, body):
    path.write_text("#!/bin/sh\n" + body)
    path.chmod(path.stat().st_mode | stat.S_IEXEC)
    return str(path)


def test_list_window_classes_lowercases_and_dedupes(tmp_path):
    clients = json.dumps([{"class": c} for c in ["Code", "code", "firefox", ""]])
    hyprctl = _stub(tmp_path / "hyprctl", f"echo '{clients}'\n")
    assert list_window_classes(hyprctl) == ["code", "firefox"]


# ---- the watcher thread --------------------------------------------------------
def _wait_for(pred, timeout=6.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if pred():
            return True
        time.sleep(0.02)
    return False


def _serve_once(path, payload, ready):
    """Accept one client on a fresh UNIX socket, send payload, then go away."""
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(str(path))
    srv.listen(1)
    srv.settimeout(10)
    ready.set()
    try:
        conn, _ = srv.accept()
        conn.sendall(payload)
        time.sleep(0.05)
        conn.close()
    finally:
        srv.close()
        os.unlink(path)


def test_watcher_reconnects(tmp_path):
    sock_dir = tmp_path / "hypr" / "sig"
    sock_dir.mkdir(parents=True)
    path = sock_dir / ".socket2.sock"
    ready = threading.Event()
    first = threading.Thread(target=_serve_once, daemon=True,
                             args=(path, b"workspace>>2\nactivewindow>>Code,main.py\n", ready))
    first.start()
    assert ready.wait(2)
    w = DesktopWatcher(hyprctl=str(tmp_path / "no-hyprctl"), runtime_dir=str(tmp_path),
                       signature="sig", poll_seconds=0.5)
    w.start()
    try:
        assert _wait_for(lambda: w.snapshot().app == "code")
        first.join(2)
        # Hyprland "restarts": the socket is gone for a moment, then comes back
        ready.clear()
        second = threading.Thread(target=_serve_once, daemon=True,
                                  args=(path, b"activewindow>>firefox,x\n", ready))
        second.start()
        assert _wait_for(lambda: w.snapshot().app == "firefox", timeout=8)
        thread = w._thread
        assert thread.is_alive()
    finally:
        w.stop()
    thread.join(3)
    assert not thread.is_alive()


def test_watcher_without_hyprland_backs_off(tmp_path):
    w = DesktopWatcher(hyprctl=str(tmp_path / "no-hyprctl"), runtime_dir=str(tmp_path),
                       signature="nothing-here")
    w.start()
    try:
        time.sleep(2.0)
        assert w.snapshot().available is False
        assert w._thread.is_alive()
        assert 1 <= w.connect_attempts < 10
    finally:
        w.stop()


def test_watcher_polls_hyprctl(tmp_path):
    monitors = json.dumps([{"dpmsStatus": False}])
    hyprctl = _stub(tmp_path / "hyprctl", f"""case "$*" in
  "-j monitors") echo '{monitors}' ;;
  "hyprsunset temperature") echo 4000 ;;
  "-j activewindow") echo '{{"class": "Code"}}' ;;
  *) exit 1 ;;
esac
""")
    w = DesktopWatcher(hyprctl=hyprctl, runtime_dir=str(tmp_path), signature="none",
                       poll_seconds=0.2)
    w.start()
    try:
        assert _wait_for(lambda: w.snapshot().available)
        st = w.snapshot()
        assert st.screens_off is True and st.night is True
    finally:
        w.stop()


def test_watcher_follows_a_new_hyprland_instance(tmp_path):
    hypr = tmp_path / "hypr"
    (hypr / "old").mkdir(parents=True)
    dead = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    dead.bind(str(hypr / "old" / ".socket2.sock"))      # file left behind, nobody listening
    dead.close()
    (hypr / "new").mkdir()
    seen = tmp_path / "seen-signature"
    hyprctl = _stub(tmp_path / "hyprctl",
                    f'echo "$HYPRLAND_INSTANCE_SIGNATURE" >> {seen}\n'
                    'case "$*" in "-j activewindow") echo \'{"class": "Kitty"}\' ;; *) exit 1 ;; esac\n')
    ready = threading.Event()
    server = threading.Thread(target=_serve_once, daemon=True,
                              args=(hypr / "new" / ".socket2.sock",
                                    b"activewindow>>Code,x\n", ready))
    server.start()
    assert ready.wait(2)
    w = DesktopWatcher(hyprctl=hyprctl, runtime_dir=str(tmp_path), signature="old",
                       poll_seconds=0.5)
    w.start()
    try:
        assert _wait_for(lambda: w.snapshot().app == "code")
        assert w.signature == "new"
        assert "new" in seen.read_text().split()        # hyprctl got the new signature
    finally:
        w.stop()


def test_hyprctl_failure_adopts_newest_signature(tmp_path):
    for name in ("old", "new"):
        (tmp_path / "hypr" / name).mkdir(parents=True)
        (tmp_path / "hypr" / name / ".socket2.sock").write_text("")
    os.utime(tmp_path / "hypr" / "old" / ".socket2.sock", (1, 1))
    hyprctl = _stub(tmp_path / "hyprctl", """case "$HYPRLAND_INSTANCE_SIGNATURE $*" in
  "new -j monitors") echo '[{"dpmsStatus": false}]' ;;
  *) exit 1 ;;
esac
""")
    w = DesktopWatcher(hyprctl=hyprctl, runtime_dir=str(tmp_path), signature="old")
    w._poll()
    assert w.signature == "new" and w.snapshot().screens_off is True


def test_start_knows_the_lock_at_once(tmp_path, monkeypatch):
    import streamdock.desktop as desktop_mod
    monkeypatch.setattr(desktop_mod, "hyprlock_running", lambda proc="/proc": True)
    w = DesktopWatcher(hyprctl=str(tmp_path / "no-hyprctl"), runtime_dir=str(tmp_path),
                       signature="none")
    w.start()
    try:
        assert w.snapshot().locked is True              # no waiting for the thread
    finally:
        w.stop()


def test_lock_is_seen_quickly_while_hyprctl_hangs(tmp_path, monkeypatch):
    import streamdock.desktop as desktop_mod
    locked = threading.Event()
    calls = []

    def fake_hyprlock(proc="/proc"):
        calls.append(time.monotonic())
        return locked.is_set()
    monkeypatch.setattr(desktop_mod, "hyprlock_running", fake_hyprlock)
    monkeypatch.setattr(desktop_mod, "LOCK_POLL_SECONDS", 0.2)    # the pace, scaled down
    hyprctl = _stub(tmp_path / "hyprctl", "sleep 1.8\nexit 1\n")
    w = DesktopWatcher(hyprctl=hyprctl, runtime_dir=str(tmp_path), signature="none")
    w.start()
    try:
        time.sleep(0.3)                                 # the poll is stuck in hyprctl now
        locked.set()
        seen = time.monotonic()
        assert _wait_for(lambda: w.snapshot().locked, timeout=0.6)
        assert time.monotonic() - seen < 0.6
        before = len(calls)
        time.sleep(1.0)
        assert len(calls) - before <= 1.0 / 0.2 + 1     # a steady pace, no spinning
    finally:
        w.stop()


# ---- idle cost: what is spawned, on a fake clock -----------------------------------
class CountingRun:
    """A fake hyprctl: records each call (one would be a spawned process)."""

    def __init__(self, dpms_on=True, temperature="6500"):
        self.calls = []
        self.dpms_on = dpms_on
        self.temperature = temperature

    def __call__(self, argv, env=None):
        self.calls.append(tuple(argv[1:]))
        if argv[1:] == ["-j", "monitors"]:
            return json.dumps([{"dpmsStatus": self.dpms_on}])
        if argv[1:] == ["hyprsunset", "temperature"]:
            return self.temperature
        return None


def _minute(w, start=1000.0, step=0.1, seconds=60.0, during=None):
    t = start
    while t < start + seconds - 1e-9:
        if during is not None:
            during(t)
        w._maybe_poll(t)
        t += step


def test_asleep_hyprctl_checks_the_screens_every_three_seconds_only():
    import streamdock.desktop as desktop_mod
    assert desktop_mod.QUIET_POLL_SECONDS == 3.0
    run = CountingRun()
    w = DesktopWatcher(run=run, runtime_dir="", signature="s")
    w.set_quiet(True)
    _minute(w)
    assert 15 <= len(run.calls) <= 20
    assert all(c == ("-j", "monitors") for c in run.calls)     # no night-light poll asleep


def test_screens_off_or_locked_counts_as_asleep():
    run = CountingRun(dpms_on=False)                  # every screen off: away
    w = DesktopWatcher(run=run, runtime_dir="", signature="s")
    _minute(w)
    assert len(run.calls) <= 21                       # the first (awake) poll sees it, then quiet
    assert run.calls.count(("hyprsunset", "temperature")) == 1
    run2 = CountingRun()
    w2 = DesktopWatcher(run=run2, runtime_dir="", signature="s")
    w2._update(locked=True)
    _minute(w2)
    assert len(run2.calls) <= 20 and ("hyprsunset", "temperature") not in run2.calls


def test_awake_hyprctl_runs_at_most_eight_times_a_minute():
    run = CountingRun()
    w = DesktopWatcher(run=run, runtime_dir="", signature="s")
    _minute(w)
    assert 2 <= len(run.calls) <= 8
    assert ("hyprsunset", "temperature") in run.calls          # night light every 15 s
    assert w.snapshot().night is False and w.snapshot().available


def test_waking_up_polls_at_once():
    run = CountingRun()
    w = DesktopWatcher(run=run, runtime_dir="", signature="s")
    w.set_quiet(True)
    w._maybe_poll(1000.0)
    w._maybe_poll(1001.0)
    assert len(run.calls) == 1
    w.set_quiet(False)
    w._maybe_poll(1001.1)
    assert ("-j", "monitors") in run.calls[1:] and ("hyprsunset", "temperature") in run.calls[1:]


def test_a_desktop_event_while_screens_are_off_checks_them_soon():
    run = CountingRun(dpms_on=False)
    w = DesktopWatcher(run=run, runtime_dir="", signature="s")
    w._maybe_poll(1000.0)                              # screens off now: quiet
    assert w.snapshot().screens_off
    run.dpms_on = True
    w._maybe_poll(1002.0)
    n = len(run.calls)
    w._handle_line("activewindow>>kitty,x", 1002.0)
    w._maybe_poll(1002.0)
    assert len(run.calls) == n + 1 and not w.snapshot().screens_off


def test_a_poke_checks_the_screens_soon_but_not_in_a_burst():
    run = CountingRun(dpms_on=False)
    w = DesktopWatcher(run=run, runtime_dir="", signature="s")
    w._maybe_poll(1000.0)
    for i in range(50):                               # a key pressed many times while away
        w.poke()
        w._maybe_poll(1001.0 + i * 0.1)
    assert len(run.calls) <= 1 + 3                    # at most one every 2 s, not a burst


def test_lock_check_is_slow_unless_hyprlock_just_took_focus():
    import streamdock.desktop as desktop_mod
    w = DesktopWatcher(run=CountingRun(), runtime_dir="", signature="s")
    assert w._lock_interval(1000.0) == desktop_mod.LOCK_POLL_SECONDS == 2.0
    w._handle_line("activewindow>>hyprlock,", 1000.0)
    assert w._lock_interval(1000.1) == desktop_mod.LOCK_FAST_SECONDS == 0.4
    assert w._lock_interval(1004.9) == 0.4
    assert w._lock_interval(1005.1) == 2.0
    w._handle_line("activewindow>>,", 1010.0)          # focus left every window (a lock surface)
    assert w._lock_interval(1010.1) == 0.4
    w._handle_line("activewindow>>kitty,x", 1020.0)
    assert w._lock_interval(1020.1) == 2.0
