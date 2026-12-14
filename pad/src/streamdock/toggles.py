"""Toggle keys: a key whose command switches a desktop feature on and off (mute,
mic, night light, do not disturb, screen recording, stay awake) is drawn
normally while the feature is on and dimmed while it is off.

``toggle_for`` recognises the command; ``ToggleSources`` keeps the states fresh
in background threads in the style of ``live.LiveSources``: only the toggles of
keys being shown are read, every call has a timeout of a second at most, and
``snapshot`` never waits. Mute comes from the volume listener and night light
from the desktop watcher (fed in with ``set_mute``/``set_night``); the others
are polled every ``POLL_SECONDS``, ``refresh`` re-reads one soon after its
key was pressed and ``refresh_all`` every wanted one after any command ran.
"""
from __future__ import annotations

import json
import logging
import os
import subprocess
import threading
import time

from .live import CALL_TIMEOUT, ERROR_LOG_SECONDS, parse_wpctl

log = logging.getLogger(__name__)

TOGGLE_KINDS = ("mute", "mic", "night", "dnd", "recording", "awake")
POLLED_KINDS = ("mic", "dnd", "recording", "awake")   # mute and night are fed in
POLL_SECONDS = 5.0
FILE_PREFIX = "file:"     # a key with ``toggle_file`` is the toggle "file:<raw path>"
FILE_THREAD = "file"      # one thread polls every wanted file toggle
REFRESH_DELAY = 0.25      # a pressed toggle is re-read this long after the press

# Whitespace-normalised command prefixes, matched whole word by whole word.
_TABLE = (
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
)


def file_kind(path: str) -> str:
    """The toggle of a key whose ``toggle_file`` is ``path`` (as written)."""
    return FILE_PREFIX + path


def _is_file_kind(kind: str) -> bool:
    return kind.startswith(FILE_PREFIX)


def _file_state(kind: str) -> bool:
    """Whether the file exists; ``~`` and ``$VARS`` are expanded on every read."""
    return os.path.exists(os.path.expanduser(os.path.expandvars(kind[len(FILE_PREFIX):])))


def _thread_for(kind: str) -> "str | None":
    """Which polling thread reads ``kind`` (None: fed in, not polled)."""
    if _is_file_kind(kind):
        return FILE_THREAD
    return kind if kind in POLLED_KINDS else None


def toggle_for(command: "str | None") -> "str | None":
    """The toggle a key's command switches, or None. Extra arguments after a
    known command still match (``omarchy-capture-screenrecording
    --with-desktop-audio``); a longer word does not (``nightlightx``)."""
    words = (command or "").split()
    for prefix, kind in _TABLE:
        p = prefix.split()
        if words[:len(p)] == p:
            return kind
    return None


# ---- parsers ---------------------------------------------------------------------
# Each returns the key's state: True = feature on (normal face), False = off
# (dimmed), None = unknown (normal face).

def parse_dnd(text) -> "bool | None":
    """``omarchy-shell notifications isDnd``: "on" or "off"."""
    return {"on": True, "off": False}.get((text or "").strip().lower())


def parse_idle(text) -> "bool | None":
    """``omarchy-toggle-idle --status``: JSON whose ``enabled`` is true while the
    computer is kept awake."""
    try:
        enabled = json.loads(text or "").get("enabled")
    except (ValueError, AttributeError):
        return None
    return enabled if isinstance(enabled, bool) else None


def parse_recording(result) -> "bool | None":
    """``omarchy-capture-screenrecording --status`` prints nothing: it exits 0
    while its recorder runs and 1 when none does. ``result`` is (exit, stdout)."""
    if result is None:
        return None
    return {0: True, 1: False}.get(result[0])


def parse_mic(text) -> "bool | None":
    """``wpctl get-volume @DEFAULT_AUDIO_SOURCE@``: on while live, off while
    ``[MUTED]``."""
    got = parse_wpctl(text)
    return None if got is None else not got[1]


# ---- external calls ----------------------------------------------------------------
def _run_status(argv: "list[str]") -> "tuple[int, str] | None":
    """(exit status, stdout) of a short command; None if it is missing or takes
    too long."""
    try:
        done = subprocess.run(argv, capture_output=True, text=True, timeout=CALL_TIMEOUT)
    except (OSError, subprocess.SubprocessError):
        return None
    return done.returncode, done.stdout


def _stdout(result) -> "str | None":
    return result[1] if result is not None and result[0] == 0 else None


_READERS = {
    "mic": (["wpctl", "get-volume", "@DEFAULT_AUDIO_SOURCE@"], lambda r: parse_mic(_stdout(r))),
    "dnd": (["omarchy-shell", "notifications", "isDnd"], lambda r: parse_dnd(_stdout(r))),
    "recording": (["omarchy-capture-screenrecording", "--status"], parse_recording),
    "awake": (["omarchy-toggle-idle", "--status"], lambda r: parse_idle(_stdout(r))),
}


class ToggleSources:
    """Background threads keeping the toggle states fresh, one per polled kind
    so a hung call cannot hold back the others. A kind not wanted sleeps (its
    last value is kept), so with no toggle keys shown nothing runs."""

    def __init__(self, run=_run_status, poll_seconds: float = POLL_SECONDS,
                 refresh_delay: float = REFRESH_DELAY, monotonic=time.monotonic,
                 wait=None):
        self._run = run
        # how the threads wait on their wake-up event (tests move a fake clock)
        self._wait = wait if wait is not None else (lambda event, timeout=None: event.wait(timeout))
        self._poll_seconds = poll_seconds
        self._refresh_delay = refresh_delay
        self._mono = monotonic
        self._lock = threading.Lock()
        self._states: "dict[str, bool | None]" = {k: None for k in TOGGLE_KINDS}
        self._wanted: "frozenset[str]" = frozenset()
        self._refresh_at: "dict[str, float]" = {}
        self._wake = {k: threading.Event() for k in (*POLLED_KINDS, FILE_THREAD)}
        self._stop: "threading.Event | None" = None
        self._threads: "list[threading.Thread]" = []
        self._failing: "dict[str, float]" = {}

    # ---- public ------------------------------------------------------------------
    def want(self, kinds) -> None:
        """Read exactly these toggles from now on (others sleep)."""
        new = frozenset(k for k in kinds if k in TOGGLE_KINDS or _is_file_kind(k))
        with self._lock:
            added, removed = new - self._wanted, self._wanted - new
            self._wanted = new
            for k in removed:
                if _is_file_kind(k):
                    self._states.pop(k, None)
        for k in added | removed:
            thread = _thread_for(k)
            if thread is not None:
                self._wake[thread].set()   # read now / notice it is no longer wanted

    def refresh(self, kind: str) -> None:
        """Re-read ``kind`` shortly (its key was just pressed)."""
        thread = _thread_for(kind)
        if thread is None:
            return                       # mute and night arrive by themselves
        with self._lock:
            self._refresh_at[thread] = self._mono() + self._refresh_delay
        self._wake[thread].set()

    def refresh_all(self) -> None:
        """Re-read every wanted polled toggle shortly (a command just ran,
        and it may have switched any of them)."""
        with self._lock:
            threads = {_thread_for(k) for k in self._wanted} - {None}
            due = self._mono() + self._refresh_delay
            for thread in threads:
                self._refresh_at[thread] = due
        for thread in threads:
            self._wake[thread].set()

    def set_mute(self, muted: "bool | None") -> None:
        """The volume listener's ``[MUTED]``: muted dims the key."""
        with self._lock:
            self._states["mute"] = None if muted is None else not muted

    def set_night(self, on: "bool | None") -> None:
        with self._lock:
            self._states["night"] = on

    def snapshot(self) -> "dict[str, bool | None]":
        """Each toggle's state: True on, False off (dimmed), None unknown."""
        with self._lock:
            return dict(self._states)

    def start(self) -> None:
        if self._stop is not None and not self._stop.is_set():
            return
        stop = self._stop = threading.Event()
        self._threads = [threading.Thread(target=self._loop, args=(k, stop),
                                          name=f"toggle-{k}", daemon=True)
                         for k in (*POLLED_KINDS, FILE_THREAD)]
        for t in self._threads:
            t.start()

    def stop(self) -> None:
        """End the threads; waits at most half a second for them (they are
        daemons with their own stop flag, so a later start() never collides)."""
        if self._stop is not None:
            self._stop.set()
        for e in self._wake.values():
            e.set()
        deadline = time.monotonic() + 0.5
        for t in self._threads:
            t.join(timeout=max(0.0, deadline - time.monotonic()))
        self._threads = []

    # ---- threads -----------------------------------------------------------------
    def _loop(self, kind: str, stop: threading.Event) -> None:
        wake = self._wake[kind]
        argv, parse = _READERS.get(kind, (None, None))
        while not stop.is_set():
            wake.clear()
            if kind == FILE_THREAD:
                wanted = any(_is_file_kind(k) for k in self._wanted)
            else:
                wanted = kind in self._wanted
            if not wanted:
                self._wait(wake)          # asleep until wanted again (or stopped)
                continue
            with self._lock:
                due = self._refresh_at.get(kind)
            if due is not None:
                left = due - self._mono()
                if left > 0:
                    self._wait(wake, left)    # let the pressed command take effect
                    continue
                with self._lock:
                    self._refresh_at.pop(kind, None)
            if kind == FILE_THREAD:
                self._poll_files(stop)
                self._wait(wake, self._poll_seconds)
                continue
            try:
                state = parse(self._run(argv))
                self._recovered(kind)
            except Exception:  # noqa: BLE001 -- must never kill the thread
                self._log_failure(kind)
                state = None
            if not stop.is_set():
                with self._lock:
                    self._states[kind] = state
            self._wait(wake, self._poll_seconds)

    def _poll_files(self, stop: threading.Event) -> None:
        for kind in sorted(k for k in self._wanted if _is_file_kind(k)):
            try:
                state = _file_state(kind)
                self._recovered(kind)
            except Exception:  # noqa: BLE001 -- must never kill the thread
                self._log_failure(kind)
                state = None
            if not stop.is_set():
                with self._lock:
                    if kind in self._wanted:      # not dropped while reading
                        self._states[kind] = state

    def _log_failure(self, kind: str) -> None:
        """Log a source error once, then at most every ERROR_LOG_SECONDS."""
        now = self._mono()
        last = self._failing.get(kind)
        if last is None or now - last >= ERROR_LOG_SECONDS:
            self._failing[kind] = now
            log.exception("toggle %s source error", kind)

    def _recovered(self, kind: str) -> None:
        if self._failing.pop(kind, None) is not None:
            log.info("toggle %s source recovered", kind)
