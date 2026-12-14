"""Timer keys: the service-wide timer table, the time format and the
"Timer done" notification (no real notify-send; launch.spawn is a stub)."""
import logging

import pytest

from streamdock import launch
from streamdock.timers import (
    Timers,
    TimerState,
    clamp_timer_seconds,
    format_remaining,
    notify_done,
)

A = ("default", "main", 3)
B = ("default", "apps", 1)


def test_clamp_timer_seconds():
    assert clamp_timer_seconds(30) == 60
    assert clamp_timer_seconds(100000) == 86400
    assert clamp_timer_seconds(None) == 1500
    assert clamp_timer_seconds("600") == 600


def test_tap_starts_pauses_and_resumes_without_drift():
    t = Timers()
    t.press(A, 300, 100.0)
    assert t.state(A, 110.0) == TimerState(remaining=290.0, running=True, done=False, total=300)
    t.press(A, 300, 110.0)                          # pause
    assert t.state(A, 120.0).remaining == 290.0     # frozen across 10 s
    assert t.state(A, 120.0).running is False
    t.press(A, 300, 120.0)                          # resume
    assert t.state(A, 125.0).remaining == 285.0


def test_hold_resets_to_full_length_without_starting():
    t = Timers()
    t.press(A, 300, 0.0)
    t.hold(A, 300, 50.0)
    assert t.state(A, 60.0) == TimerState(remaining=300.0, running=False, done=False, total=300)


def test_unknown_key_has_no_state_and_idle_is_full_length():
    assert Timers().state(A, 0.0) is None
    assert TimerState.idle(1500) == TimerState(1500.0, False, False, 1500)


def test_due_once_at_zero_then_done_until_ack():
    t = Timers()
    t.press(A, 60, 0.0)
    assert t.due(59.9) == []
    assert t.due(60.0) == [A]
    assert t.due(61.0) == []                        # reported once
    s = t.state(A, 70.0)
    assert (s.remaining, s.running, s.done) == (0.0, False, True)
    t.ack(A)
    assert t.state(A, 71.0) == TimerState.idle(60)


def test_press_on_a_done_timer_acknowledges_it():
    t = Timers()
    t.press(A, 60, 0.0)
    t.due(60.0)
    t.press(A, 60, 61.0)
    assert t.state(A, 62.0) == TimerState.idle(60)  # not restarted


def test_two_timers_run_independently():
    t = Timers()
    t.press(A, 60, 0.0)
    t.press(B, 120, 30.0)
    t.press(A, 60, 40.0)                            # pause A only
    assert t.state(A, 50.0).remaining == 20.0
    assert t.state(B, 50.0).remaining == 100.0
    assert t.due(150.0) == [B]


def test_sync_drops_changed_and_removed_timers_of_that_set_only():
    t = Timers()
    other = ("work", "main", 0)
    for kid in (A, B, other):
        t.press(kid, 300, 0.0)
    t.sync("default", {A: 300, B: 600})             # B's length changed
    assert t.state(A, 10.0).running
    assert t.state(B, 10.0) is None
    t.sync("default", {})                           # A is no timer any more
    assert t.state(A, 10.0) is None
    assert t.state(other, 10.0).running             # another set's timer is kept


@pytest.mark.parametrize("seconds, text", [
    (1500, "25:00"), (59.2, "01:00"), (0, "00:00"), (3599, "59:59"),
    (3600, "1:00:00"), (86400, "24:00:00"), (3725, "1:02:05"),
])
def test_format_remaining(seconds, text):
    assert format_remaining(seconds) == text


def test_notify_done_sends_notify_send_through_launch(monkeypatch):
    sent = []
    monkeypatch.setattr(launch, "spawn", lambda cmd, **kw: sent.append(cmd))
    monkeypatch.setattr(launch.shutil, "which", lambda name: "/usr/bin/" + name)
    notify_done("Focus")
    notify_done("")
    assert sent == ["notify-send -- 'Timer done' Focus", "notify-send -- 'Timer done'"]


def test_notify_done_falls_back_to_omarchy_and_logs_failures(monkeypatch, caplog):
    sent = []
    monkeypatch.setattr(launch, "spawn", lambda cmd, **kw: sent.append(cmd))
    monkeypatch.setattr(launch.shutil, "which", lambda name: None if name == "notify-send"
                        else "/usr/bin/omarchy-notification-send")
    notify_done("Tea")
    assert sent == ["/usr/bin/omarchy-notification-send 'Timer done' Tea"]
    monkeypatch.setattr(launch.shutil, "which", lambda name: None)
    with caplog.at_level(logging.WARNING, logger="streamdock.launch"):
        notify_done("Tea")                          # nothing to run: logged, not raised
    assert "Timer done" in caplog.text and len(sent) == 1


def test_tap_after_zero_before_due_finishes_the_timer():
    t = Timers()
    t.press(A, 60, 0.0)
    t.press(A, 60, 60.1)                            # due() has not run since zero
    s = t.state(A, 61.0)
    assert (s.remaining, s.running, s.done) == (0.0, False, True)
    assert t.due(100.0) == [A]                      # still reported once
    assert t.due(101.0) == []
    t.ack(A)
    assert t.state(A, 102.0) == TimerState.idle(60)


def test_sync_logs_a_dropped_running_timer(caplog):
    t = Timers()
    t.press(A, 300, 0.0)
    t.hold(B, 300, 0.0)                             # idle: dropped quietly
    with caplog.at_level(logging.WARNING, logger="streamdock.timers"):
        t.sync("default", {})
    assert caplog.text.count("timer dropped") == 1 and "default/main/3" in caplog.text
