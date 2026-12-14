"""Starting the user's commands from the pad, outside the service.

A command a key runs must not inherit the service's Python venv (a launched
app that embeds Python would pick up the wrong interpreter) and must not live
in the service's cgroup (``systemctl restart`` would kill it). Under systemd it
gets its own transient scope; elsewhere its own session."""
from __future__ import annotations

import contextlib
import logging
import os
import shlex
import shutil
import signal
import subprocess
import sys
import threading
from collections.abc import Mapping

log = logging.getLogger(__name__)

SCOPE_CHECK_SECONDS = 1.0       # a systemd-run that fails does so within this


def _venv_roots(env: "Mapping[str, str]") -> "list[str]":
    roots = []
    if env.get("VIRTUAL_ENV"):
        roots.append(env["VIRTUAL_ENV"])
    if sys.prefix != getattr(sys, "base_prefix", sys.prefix):
        roots.append(sys.prefix)
    return [r.rstrip("/") for r in roots if r.rstrip("/")]


def child_env(env: "Mapping[str, str] | None" = None) -> "dict[str, str]":
    """A copy of ``env`` (default: the process environment) without the venv:
    no VIRTUAL_ENV, PYTHONHOME, PYTHONPATH or UV_*, and no PATH entry inside it."""
    src = os.environ if env is None else env
    roots = _venv_roots(src)
    out = {k: v for k, v in src.items()
           if k not in ("VIRTUAL_ENV", "PYTHONHOME", "PYTHONPATH") and not k.startswith("UV_")}
    if "PATH" in out:
        keep = [p for p in out["PATH"].split(os.pathsep)
                if not any(p.rstrip("/") == r or p.startswith(r + "/") for r in roots)]
        out["PATH"] = os.pathsep.join(keep)
    return out


def _popen(argv, env, shell=False):
    return subprocess.Popen(argv, shell=shell, env=env, stdin=subprocess.DEVNULL,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                            start_new_session=True)


def _setsid(cmd: str, env, shell: bool, done: "threading.Event | None" = None) -> None:
    try:
        proc = _popen(cmd, env, shell=shell)
    except OSError as e:
        log.warning("could not start %r: %s", cmd, e)
        if done is not None:
            done.set()
        return
    if done is not None:
        def reap():
            try:
                proc.wait()
            finally:
                done.set()
        threading.Thread(target=reap, name="spawn-wait", daemon=True).start()


def _scoped(cmd: str, env, shell: bool, done: "threading.Event | None" = None) -> None:
    """Run ``cmd`` in a transient scope; fall back to a plain session if
    systemd-run itself fails quickly. Runs on its own short-lived thread.
    ``done`` is set once the command has exited."""
    handed_over = False
    try:
        handed_over = _scoped_run(cmd, env, shell, done)
    finally:
        if done is not None and not handed_over:
            done.set()


def _scoped_run(cmd: str, env, shell: bool, done) -> bool:
    """The body of _scoped; True when the plain-session fallback took over
    (it sets ``done`` itself)."""
    argv = ["systemd-run", "--user", "--scope", "--collect", "--quiet", "--"]
    # With --scope systemd-run returns the command's own exit code. The inner
    # shell always exits 0, so a non-zero code can only be systemd-run failing
    # and the command is never started twice.
    argv += (["sh", "-c", 'sh -c "$1"; exit 0', "sh", cmd] if shell
             else ["sh", "-c", '"$@"; exit 0', "sh", cmd])
    try:
        proc = _popen(argv, env)
    except OSError as e:
        log.warning("systemd-run failed to start (%s); launching without a scope", e)
        _setsid(cmd, env, shell, done)
        return True
    try:
        code = proc.wait(timeout=SCOPE_CHECK_SECONDS)
    except subprocess.TimeoutExpired:
        proc.wait()                  # the app is running in its scope; reap it later
        return False
    if code != 0:
        log.warning("systemd-run exited %s; launching %r without a scope", code, cmd)
        _setsid(cmd, env, shell, done)
        return True
    return False


def spawn(cmd: str, *, shell: bool = True, done: "threading.Event | None" = None) -> None:
    """Start ``cmd`` outside the service and return at once. Never raises for
    a command that cannot start. ``done``, if given, is set once the command
    has exited (or could not start), so a caller can run something after it
    without waiting on the pad loop."""
    env = child_env()
    if os.environ.get("INVOCATION_ID") and shutil.which("systemd-run"):
        threading.Thread(target=_scoped, args=(cmd, env, shell, done), name="spawn",
                         daemon=True).start()
    else:
        _setsid(cmd, env, shell, done)


NOTIFY_APP = "Stream Dock"


def notify(title: str, body: "str | None" = None, *, app: "str | None" = None) -> None:
    """A desktop notification, started like any pad command (spawn):
    notify-send (``-a app`` when given), else omarchy-notification-send, else
    the failure is logged. Never raises. A title or body starting with "-"
    (a bullet, a diff line) is never read as an option: notify-send gets
    ``--`` before them; omarchy-notification-send takes no ``--``, so there a
    dash-leading text gets a space in front."""
    texts = [title, *([body] if body else [])]
    if shutil.which("notify-send"):
        argv = ["notify-send", *(["-a", app] if app else []), "--", *texts]
    else:
        exe = shutil.which("omarchy-notification-send")
        if exe is None:
            log.warning("cannot send %r notification: no notify-send or "
                        "omarchy-notification-send", title)
            return
        argv = [exe, *(["--app-name", app] if app else []),
                *(" " + t if t.startswith("-") else t for t in texts)]
    spawn(shlex.join(argv))


# ---- children that must not outlive a stop -------------------------------------
_tracked: "set" = set()
_tracked_lock = threading.Lock()


@contextlib.contextmanager
def tracked(proc):
    """Register a child that runs in its own process group while the body
    runs, so kill_tracked() can end it at shutdown."""
    with _tracked_lock:
        _tracked.add(proc)
    try:
        yield proc
    finally:
        with _tracked_lock:
            _tracked.discard(proc)


def kill_tracked() -> None:
    """SIGKILL every tracked child's process group."""
    with _tracked_lock:
        procs = list(_tracked)
    for p in procs:
        try:
            os.killpg(p.pid, signal.SIGKILL)
        except OSError:
            pass


def bounded(fn, timeout: float, name: str = "stop") -> bool:
    """Run ``fn`` on a daemon thread and wait at most ``timeout`` s for it.
    True if it finished (an exception counts as finished, and is logged)."""
    def run():
        try:
            fn()
        except Exception:      # noqa: BLE001
            log.exception("%s failed", name)
    t = threading.Thread(target=run, name=name, daemon=True)
    t.start()
    t.join(timeout)
    if t.is_alive():
        log.warning("%s still running after %g s; leaving it", name, timeout)
        return False
    return True


@contextlib.contextmanager
def ignoring_interrupts():
    """No Ctrl-C or SIGTERM can cut the body short (cleanup that must finish).
    A no-op off the main thread, where signals cannot be set."""
    if threading.current_thread() is not threading.main_thread():
        yield
        return
    saved = {s: signal.signal(s, signal.SIG_IGN) for s in (signal.SIGINT, signal.SIGTERM)}
    try:
        yield
    finally:
        for s, h in saved.items():
            signal.signal(s, h)
