"""Desktop queries and watching (Hyprland). Every query degrades to an empty
answer when ``hyprctl`` is missing or fails, and the watcher thread never raises:
without Hyprland it reports ``available=False`` and the pad behaves as before."""

from __future__ import annotations

import dataclasses
import fnmatch
import json
import logging
import os
import re
import socket
import subprocess
import threading
import time
from dataclasses import dataclass
from pathlib import Path

log = logging.getLogger(__name__)

NIGHT_BELOW = 6000            # hyprsunset temperature under this = night light on
HYPRCTL_TIMEOUT = 2.0
POLL_SECONDS = 15.0           # screens and night light, while the pad is lit
QUIET_POLL_SECONDS = 3.0      # screens only, while the pad is asleep, away or locked
EVENT_POLL_GAP = 2.0          # a desktop event or poke checks dark screens at most this often
LOCK_POLL_SECONDS = 2.0       # lock checks run on their own thread at this pace
LOCK_FAST_SECONDS = 0.4       # ... and at this one for a while after a lock may have begun
LOCK_FAST_WINDOW = 5.0
WAKE_CHECK_SECONDS = 1.0      # the event thread looks at its schedule at least this often
BACKOFF_START = 1.0
BACKOFF_MAX = 30.0
_APP_EVENT = "activewindow>>"


def list_window_classes(hyprctl: str = "hyprctl") -> "list[str]":
    """Sorted unique lowercase window classes of the open windows, without empty ones."""
    try:
        done = subprocess.run([hyprctl, "-j", "clients"], capture_output=True, text=True,
                              timeout=3, check=True)
        clients = json.loads(done.stdout)
    except (OSError, subprocess.SubprocessError, ValueError):
        return []
    if not isinstance(clients, list):
        return []
    classes = {c["class"].lower() for c in clients
               if isinstance(c, dict) and isinstance(c.get("class"), str) and c["class"]}
    return sorted(classes)


@dataclass
class DesktopState:
    available: bool = False
    locked: bool = False
    screens_off: bool = False
    night: bool = False
    app: "str | None" = None


def parse_monitors(json_text: str) -> bool:
    """True when every monitor's display is off; False for no monitors or bad input."""
    try:
        monitors = json.loads(json_text)
    except ValueError:
        return False
    if not isinstance(monitors, list) or not monitors:
        return False
    return all(isinstance(m, dict) and m.get("dpmsStatus") is False for m in monitors)


def parse_temperature(text: str) -> "int | None":
    t = (text or "").strip()
    return int(t) if re.fullmatch(r"[0-9]+", t) else None


def parse_event(line: str) -> "str | None":
    """The lowercased window class of an ``activewindow>>class,title`` event
    ("" when no window has focus), None for every other event."""
    line = line.rstrip("\r\n")
    if not line.startswith(_APP_EVENT):
        return None
    return line[len(_APP_EVENT):].split(",", 1)[0].strip().lower()


def hyprlock_running(proc: str = "/proc") -> bool:
    """True if a process named hyprlock exists. Raw os calls keep one scan of
    /proc around a millisecond, so it can run several times a second."""
    try:
        entries = os.scandir(proc)
    except OSError:
        return False
    with entries:
        for e in entries:
            if not e.name.isdigit():
                continue
            try:
                fd = os.open(os.path.join(e.path, "comm"), os.O_RDONLY)
            except OSError:
                continue
            try:
                comm = os.read(fd, 64)
            except OSError:
                comm = b""
            finally:
                os.close(fd)
            if comm.rstrip(b"\n") == b"hyprlock":
                return True
    return False


def effective_brightness(pad, state: DesktopState) -> "int | None":
    """The brightness the pad should have now; None means off (away)."""
    if pad.away_off and (state.locked or state.screens_off):
        return None
    if pad.night_dim and state.night:
        return pad.night_brightness
    return pad.brightness


def app_matches(globs, app: "str | None") -> bool:
    """True when the window class ``app`` matches one of the ``fnmatch``
    ``globs`` (compared lowercased); never for no window (None or "")."""
    if not app:
        return False
    app = app.lower()
    return any(fnmatch.fnmatchcase(app, str(g).lower()) for g in globs)


def pick_folder(rules: "list[dict]", app: "str | None", picked: str,
                folders: "list[str]") -> "tuple[str, str | None]":
    """(folder to show, the app class that chose it or None). A rule's ``app``
    is an ``fnmatch`` glob; the first rule matching ``app`` decides, and when
    its set folder is missing the picked set is shown."""
    if app:
        for rule in rules:
            if app_matches([rule.get("app") or ""], app):
                if rule.get("set") in folders:
                    return rule["set"], app
                break
    return picked, None


def _run_hyprctl(argv: "list[str]", env: "dict | None" = None) -> "str | None":
    try:
        done = subprocess.run(argv, capture_output=True, text=True,
                              timeout=HYPRCTL_TIMEOUT, check=True, env=env)
    except (OSError, subprocess.SubprocessError):
        return None
    return done.stdout


class DesktopWatcher:
    """Background threads following the desktop. The lock (a hyprlock process)
    is checked every LOCK_POLL_SECONDS on a thread of its own, so a slow hyprctl
    never delays it; for LOCK_FAST_WINDOW after focus moves to hyprlock (or
    to no window at all, as when a lock surface takes it) every
    LOCK_FAST_SECONDS. While the pad is lit, screen power and night light are
    polled every ``poll_seconds``. While it is dark (``set_quiet``, or the
    screens off, or locked) only the screens are, every QUIET_POLL_SECONDS,
    plus soon after a desktop event while the screens are off and after a
    ``poke``; leaving the dark polls at once. The focused window comes from
    the event socket, reconnected with backoff (1 s doubling to 30 s) when it
    goes away. ``run(argv, env)`` runs one hyprctl call (stdout or None)."""

    def __init__(self, hyprctl: str = "hyprctl", runtime_dir: "str | None" = None,
                 signature: "str | None" = None, poll_seconds: float = POLL_SECONDS,
                 run=_run_hyprctl, monotonic=time.monotonic):
        self.hyprctl = hyprctl
        self._run_cmd = run
        self._mono = monotonic
        self.runtime_dir = runtime_dir if runtime_dir is not None \
            else os.environ.get("XDG_RUNTIME_DIR")
        self.signature = signature if signature is not None \
            else os.environ.get("HYPRLAND_INSTANCE_SIGNATURE")
        self.poll_seconds = poll_seconds
        self.connect_attempts = 0
        self._lock = threading.Lock()
        self._state = DesktopState()
        self._socket_ok = False
        self._hyprctl_ok = False
        self._stop: "threading.Event | None" = None
        self._thread: "threading.Thread | None" = None
        self._lock_thread: "threading.Thread | None" = None
        # poll schedule: when the screens were last polled and whether that
        # was dark; the runner's dark flag; an event or poke asking for a poll
        self._last_poll = float("-inf")
        self._polled_quiet: "bool | None" = None
        self._quiet_flag = False
        self._asked = False
        self._kick = threading.Event()          # wakes the event thread early
        self._lock_kick = threading.Event()     # wakes the lock thread early
        self._lock_fast_until = float("-inf")

    # ---- public --------------------------------------------------------------
    def start(self) -> None:
        if self._thread is not None and self._thread.is_alive() \
                and self._stop is not None and not self._stop.is_set():
            return
        self._update(locked=hyprlock_running())   # known before the first loop pass
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, args=(self._stop,),
                                        name="desktop-watcher", daemon=True)
        self._lock_thread = threading.Thread(target=self._run_lock, args=(self._stop,),
                                             name="desktop-lock", daemon=True)
        self._thread.start()
        self._lock_thread.start()

    def stop(self) -> None:
        """Ask the thread to end. Waits only briefly: it is a daemon with its
        own stop flag, so a later start() never collides with it."""
        if self._stop is not None:
            self._stop.set()
        self._kick.set()
        self._lock_kick.set()
        for t in (self._thread, self._lock_thread):
            if t is not None:
                t.join(timeout=0.5)
        self._thread = self._lock_thread = None

    def set_quiet(self, quiet: bool) -> None:
        """The pad is dark (asleep or away): poll little. Back on: poll now."""
        quiet = bool(quiet)
        if quiet == self._quiet_flag:
            return
        self._quiet_flag = quiet
        if not quiet:
            self._kick.set()

    def poke(self) -> None:
        """Check the screens soon (a pad key was pressed while away); at
        most once per EVENT_POLL_GAP."""
        self._asked = True
        self._kick.set()

    def snapshot(self) -> DesktopState:
        with self._lock:
            return dataclasses.replace(self._state)

    def socket_path(self) -> "Path | None":
        if not self.runtime_dir or not self.signature:
            return None
        return Path(self.runtime_dir) / "hypr" / self.signature / ".socket2.sock"

    # ---- thread ----------------------------------------------------------------
    def _update(self, **fields) -> None:
        with self._lock:
            for k, v in fields.items():
                setattr(self._state, k, v)
            self._state.available = self._socket_ok or self._hyprctl_ok

    def _hyprctl(self, *args: str) -> "str | None":
        env = dict(os.environ)
        if self.signature:
            env["HYPRLAND_INSTANCE_SIGNATURE"] = self.signature
        if self.runtime_dir:
            env["XDG_RUNTIME_DIR"] = self.runtime_dir
        return self._run_cmd([self.hyprctl, *args], env)

    def _quiet(self) -> bool:
        """Dark: nothing on the pad needs the screens or night light soon."""
        with self._lock:
            st = self._state
            return self._quiet_flag or st.locked or st.screens_off

    def _next_poll(self) -> float:
        """When the screens are next polled (monotonic time)."""
        quiet = self._quiet()
        if self._polled_quiet and not quiet:
            return float("-inf")                    # back from the dark: now
        gap = QUIET_POLL_SECONDS if quiet else self.poll_seconds
        if self._asked:
            gap = min(gap, EVENT_POLL_GAP)
        return self._last_poll + gap

    def _maybe_poll(self, now: float) -> None:
        if now >= self._next_poll():
            self._poll(now)

    def _poll(self, now: "float | None" = None) -> None:
        """Screens always; night light only while the pad is lit."""
        quiet = self._quiet()
        self._last_poll = self._mono() if now is None else now
        self._polled_quiet = quiet
        self._asked = False
        monitors = self._hyprctl("-j", "monitors")
        if monitors is None and not self._socket_ok:
            # Hyprland may have restarted under a new instance signature
            newest = self._live_signatures()[:1]
            if newest and newest[0] != self.signature:
                self.signature = newest[0]
                monitors = self._hyprctl("-j", "monitors")
        self._hyprctl_ok = monitors is not None
        fields = {"screens_off": parse_monitors(monitors) if monitors else False}
        if not quiet:
            temp = parse_temperature(self._hyprctl("hyprsunset", "temperature") or "")
            fields["night"] = temp is not None and temp < NIGHT_BELOW
        self._update(**fields)

    def _handle_line(self, line: str, now: float) -> None:
        """One event-socket line: follow the focused window; focus going to
        hyprlock (or to no window) checks the lock fast for a while; any event
        while the screens are off may mean they are back."""
        cls = parse_event(line)
        if cls is not None:
            self._update(app=cls)
            if cls in ("hyprlock", ""):
                self._lock_fast_until = now + LOCK_FAST_WINDOW
                self._lock_kick.set()
        if self.snapshot().screens_off:
            self._asked = True

    def _lock_interval(self, now: float) -> float:
        return LOCK_FAST_SECONDS if now < self._lock_fast_until else LOCK_POLL_SECONDS

    def _live_signatures(self) -> "list[str]":
        """Instance signatures with an event socket, newest first."""
        if not self.runtime_dir:
            return []
        found = []
        for sock in Path(self.runtime_dir, "hypr").glob("*/.socket2.sock"):
            try:
                found.append((sock.stat().st_mtime, sock.parent.name))
            except OSError:
                continue
        return [name for _, name in sorted(found, reverse=True)]

    def _seed_app(self) -> None:
        """The focused class right after connecting (events only report changes)."""
        out = self._hyprctl("-j", "activewindow")
        try:
            win = json.loads(out) if out else None
        except ValueError:
            return
        if isinstance(win, dict):
            cls = win.get("class")
            self._update(app=cls.lower() if isinstance(cls, str) else "")

    def _connect(self) -> "socket.socket | None":
        """Connect to the event socket. When the known signature's socket is dead,
        try the others (newest first): a restarted Hyprland gets a new signature,
        which is then adopted for hyprctl too."""
        self.connect_attempts += 1
        names = [self.signature] if self.signature else []
        names += [n for n in self._live_signatures() if n != self.signature]
        for name in names:
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            try:
                s.settimeout(HYPRCTL_TIMEOUT)
                s.connect(str(Path(self.runtime_dir or "", "hypr", name, ".socket2.sock")))
            except OSError:
                s.close()
                continue
            if name != self.signature:
                log.info("Hyprland instance changed: %s", name)
                self.signature = name
            self._socket_ok = True
            self._update()
            return s
        return None

    def _drop(self, sock: socket.socket) -> None:
        try:
            sock.close()
        except OSError:
            pass
        self._socket_ok = False
        self._update()

    def _run_lock(self, stop: threading.Event) -> None:
        while not stop.is_set():
            self._lock_kick.wait(self._lock_interval(self._mono()))
            self._lock_kick.clear()
            if stop.is_set():
                break
            try:
                self._update(locked=hyprlock_running())
            except Exception:  # noqa: BLE001 -- must never kill the thread
                log.exception("lock check error")

    def _run(self, stop: threading.Event) -> None:
        sock: "socket.socket | None" = None
        buf = b""
        backoff = BACKOFF_START
        next_connect = 0.0
        while not stop.is_set():
            try:
                self._kick.clear()
                self._maybe_poll(self._mono())
                if sock is None and time.monotonic() >= next_connect:
                    sock = self._connect()
                    if sock is None:
                        next_connect = time.monotonic() + backoff
                        backoff = min(backoff * 2, BACKOFF_MAX)
                    else:
                        backoff, buf = BACKOFF_START, b""
                        self._seed_app()
                wait = min(WAKE_CHECK_SECONDS, self._next_poll() - self._mono())
                if sock is None:
                    wait = min(wait, next_connect - time.monotonic())
                    self._kick.wait(max(0.05, wait))
                    continue
                if self._kick.is_set():
                    continue
                sock.settimeout(max(0.05, wait))
                try:
                    data = sock.recv(4096)
                except socket.timeout:
                    continue
                except OSError:
                    data = b""
                if not data:                    # Hyprland went away
                    self._drop(sock)
                    sock = None
                    next_connect = time.monotonic() + backoff
                    backoff = min(backoff * 2, BACKOFF_MAX)
                    continue
                *lines, buf = (buf + data).split(b"\n")
                for line in lines:
                    self._handle_line(line.decode("utf-8", "replace"), self._mono())
            except Exception:  # noqa: BLE001 -- must never kill the thread or spin
                log.exception("desktop watcher error")
                if sock is not None:
                    self._drop(sock)
                    sock = None
                stop.wait(BACKOFF_START)
        if sock is not None:
            self._drop(sock)
