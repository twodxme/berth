"""Timer keys: a countdown per key, kept in one table for the whole service.

A timer is keyed by (set folder, page name, position), so it keeps counting
while its key is off screen, on another set, or while the pad sleeps; the
table lives on the Runner and survives set switches and device reconnects.
All times are on the caller's clock (``now``): the Runner passes a
suspend-inclusive clock (CLOCK_BOOTTIME), so a timer keeps counting while the
laptop sleeps, a paused timer does not drift, and tests can drive a fake clock.
"""
from __future__ import annotations

import logging
import math
from dataclasses import dataclass

from . import launch

log = logging.getLogger(__name__)

TIMER_DEFAULT_SECONDS = 1500        # 25 minutes
TIMER_MIN_SECONDS = 60
TIMER_MAX_SECONDS = 86400           # 24 hours
DONE_TITLE = "Timer done"


def clamp_timer_seconds(value) -> int:
    """A set entry's ``timer_seconds`` as a length in seconds: the default when
    missing, else clamped to 1 minute .. 24 hours."""
    if value is None:
        return TIMER_DEFAULT_SECONDS
    return max(TIMER_MIN_SECONDS, min(TIMER_MAX_SECONDS, int(value)))


def format_remaining(seconds: float) -> str:
    """Remaining time as shown on the key: "MM:SS" under an hour, else
    "H:MM:SS". Whole seconds round up, so a timer reads 00:00 only when done."""
    s = max(0, math.ceil(seconds - 1e-9))
    h, rest = divmod(s, 3600)
    m, sec = divmod(rest, 60)
    return f"{h}:{m:02d}:{sec:02d}" if h else f"{m:02d}:{sec:02d}"


@dataclass(frozen=True)
class TimerState:
    remaining: float
    running: bool
    done: bool
    total: int
    flash_on: bool = False      # drawing phase of a done timer's flash (set by the runner)

    @classmethod
    def idle(cls, seconds: int) -> "TimerState":
        """A timer never started (or reset): the full length, not running."""
        return cls(float(seconds), False, False, int(seconds))


class _Timer:
    __slots__ = ("total", "left", "started", "done", "reported")

    def __init__(self, total: int):
        self.total = total
        self.left = float(total)        # remaining when last paused / started
        self.started: "float | None" = None   # clock time it was (re)started
        self.done = False
        self.reported = False           # due() has returned it

    def finish(self) -> None:
        self.left, self.started, self.done = 0.0, None, True

    def remaining(self, now: float) -> float:
        if self.started is None:
            return self.left
        return max(0.0, self.left - (now - self.started))


class Timers:
    """The service-wide timer table. A key id is (set folder, page, position)."""

    def __init__(self):
        self._timers: "dict[tuple, _Timer]" = {}

    def press(self, key_id, seconds: int, now: float) -> None:
        """A tap: start, pause or resume; on a finished timer, acknowledge it."""
        t = self._timers.get(key_id)
        if t is None or t.total != seconds:
            t = self._timers[key_id] = _Timer(seconds)
        if t.done:
            self._timers[key_id] = _Timer(seconds)
        elif t.started is None:
            t.started = now
        elif t.remaining(now) <= 0:
            t.finish()                  # ended before due() saw it: still done and reported
        else:
            t.left = t.remaining(now)
            t.started = None

    def hold(self, key_id, seconds: int, now: float) -> None:
        """A hold: back to the full length, not running."""
        self._timers[key_id] = _Timer(seconds)

    def ack(self, key_id) -> None:
        """Stop a finished timer's flash: it goes back to idle."""
        t = self._timers.get(key_id)
        if t is not None and t.done:
            self._timers[key_id] = _Timer(t.total)

    def state(self, key_id, now: float) -> "TimerState | None":
        """The timer's state now; None for a key whose timer was never used."""
        t = self._timers.get(key_id)
        if t is None:
            return None
        return TimerState(t.remaining(now), t.started is not None, t.done, t.total)

    def due(self, now: float) -> list:
        """Timers that reached zero since the last call (each reported once);
        they stop and are done from now on."""
        finished = []
        for key_id, t in self._timers.items():
            if t.started is not None and t.remaining(now) <= 0:
                t.finish()
            if t.done and not t.reported:
                t.reported = True
                finished.append(key_id)
        return finished

    def sync(self, folder: str, lengths: dict) -> None:
        """Set ``folder`` was (re)loaded with these timer keys ({key id:
        seconds}): forget its timers whose key is gone, is no timer any more
        or has a new length. Other sets' timers are not touched."""
        for key_id in [k for k in self._timers if k[0] == folder]:
            if lengths.get(key_id) != self._timers[key_id].total:
                if self._timers[key_id].started is not None:
                    log.warning("timer dropped: %s (its key changed)",
                                "/".join(map(str, key_id)))
                del self._timers[key_id]


def notify_done(label: "str | None") -> None:
    """Send the "Timer done" desktop notification, with the key's label if it
    has one, started outside the service (launch.notify). Never raises."""
    launch.notify(DONE_TITLE, label or None)
