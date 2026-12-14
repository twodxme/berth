"""launch.child_env / launch.spawn: commands started from the pad run outside the
service (own scope or session) with the venv scrubbed. systemd-run is a fake on
PATH; nothing here reaches a real systemd."""
import os
import stat
import sys
import time

import pytest

from streamdock import launch


def _wait(pred, timeout=5.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if pred():
            return True
        time.sleep(0.01)
    return False


def _fake(bindir, name, body):
    p = bindir / name
    p.write_text("#!/bin/sh\n" + body)
    p.chmod(p.stat().st_mode | stat.S_IXUSR)


@pytest.fixture
def bindir(tmp_path, monkeypatch):
    d = tmp_path / "bin"
    d.mkdir()
    monkeypatch.setenv("PATH", f"{d}:/usr/bin:/bin")
    monkeypatch.delenv("INVOCATION_ID", raising=False)
    return d


# ---- child_env ---------------------------------------------------------------
def test_child_env_strips_the_venv():
    env = {"VIRTUAL_ENV": "/v/.venv", "PYTHONHOME": "/x", "PYTHONPATH": "/y",
           "UV_PROJECT": "/p", "UV_INTERNAL__PARENT_INTERPRETER": "/i",
           "PATH": "/v/.venv/bin:/usr/bin:/v/.venv/lib/x:/bin", "HOME": "/home/u",
           "WAYLAND_DISPLAY": "wayland-1"}
    out = launch.child_env(env)
    assert out == {"PATH": "/usr/bin:/bin", "HOME": "/home/u", "WAYLAND_DISPLAY": "wayland-1"}
    assert "VIRTUAL_ENV" in env                      # the input is not modified


def test_child_env_drops_the_running_venv_bin_when_prefix_is_a_venv(monkeypatch):
    monkeypatch.setattr(sys, "prefix", "/opt/pyvenv")
    monkeypatch.setattr(sys, "base_prefix", "/usr")
    out = launch.child_env({"PATH": "/opt/pyvenv/bin:/usr/bin"})
    assert out["PATH"] == "/usr/bin"


def test_child_env_defaults_to_os_environ(monkeypatch):
    monkeypatch.setenv("UV_FOO", "1")
    monkeypatch.setenv("KEEP_ME", "yes")
    out = launch.child_env()
    assert "UV_FOO" not in out and out["KEEP_ME"] == "yes"


# ---- spawn -------------------------------------------------------------------
def test_spawn_uses_systemd_run_under_systemd(bindir, tmp_path, monkeypatch):
    log = tmp_path / "argv"
    _fake(bindir, "systemd-run", f'printf "%s\\n" "$@" > {log}\nexit 0\n')
    monkeypatch.setenv("INVOCATION_ID", "abc")
    monkeypatch.setenv("VIRTUAL_ENV", "/v/.venv")
    launch.spawn("echo hi")
    assert _wait(lambda: log.exists() and log.read_text().count("\n") >= 8)
    assert log.read_text().splitlines() == [
        "--user", "--scope", "--collect", "--quiet", "--", "sh", "-c",
        'sh -c "$1"; exit 0', "sh", "echo hi"]


def test_spawn_without_invocation_id_starts_a_new_session(bindir, tmp_path, monkeypatch):
    out = tmp_path / "out"
    launch.spawn(f"echo $$ > {out}; sleep 0.3")
    assert _wait(out.exists) and _wait(lambda: out.read_text().strip() != "")
    child = int(out.read_text())
    assert os.getsid(child) != os.getsid(0)


def test_spawn_scrubs_the_environment(bindir, tmp_path, monkeypatch):
    out = tmp_path / "env"
    monkeypatch.setenv("VIRTUAL_ENV", "/v/.venv")
    monkeypatch.setenv("UV_PROJECT", "/p")
    launch.spawn(f'echo "[$VIRTUAL_ENV][$UV_PROJECT]" > {out}')
    assert _wait(lambda: out.exists() and out.read_text() != "")
    assert out.read_text().strip() == "[][]"


def test_spawn_falls_back_when_systemd_run_fails(bindir, tmp_path, monkeypatch):
    _fake(bindir, "systemd-run", "exit 1\n")
    monkeypatch.setenv("INVOCATION_ID", "abc")
    out = tmp_path / "ran"
    launch.spawn(f"echo ok > {out}")
    assert _wait(out.exists)


def test_spawn_does_not_block_the_caller(bindir, monkeypatch):
    _fake(bindir, "systemd-run", "sleep 0.8\n")
    monkeypatch.setenv("INVOCATION_ID", "abc")
    t0 = time.monotonic()
    launch.spawn("true")
    assert time.monotonic() - t0 < 0.3


def test_spawn_swallows_a_missing_shell_command(bindir):
    launch.spawn("definitely-not-a-command-xyz")      # no exception, no hang


def test_failing_command_runs_exactly_once_under_systemd_run(bindir, tmp_path, monkeypatch):
    # The fake runs its arguments like `systemd-run --scope` does and returns
    # the command's own exit code.
    _fake(bindir, "systemd-run", 'while [ "$1" != "--" ]; do shift; done; shift; exec "$@"\n')
    monkeypatch.setenv("INVOCATION_ID", "abc")
    f = tmp_path / "f"
    launch.spawn(f"echo x >> {f}; false")
    assert _wait(f.exists)
    time.sleep(1.5)                              # past the 1 s fallback window
    assert f.read_text().splitlines() == ["x"]


def test_bounded_gives_up_on_a_hung_step():
    import threading
    gate = threading.Event()
    t0 = time.monotonic()
    assert launch.bounded(gate.wait, 0.2) is False
    assert time.monotonic() - t0 < 1
    gate.set()
    assert launch.bounded(lambda: None, 1) is True
    assert launch.bounded(lambda: 1 / 0, 1) is True      # logged, not raised


def test_kill_tracked_ends_a_registered_group():
    import subprocess
    p = subprocess.Popen(["sleep", "30"], start_new_session=True)
    with launch.tracked(p):
        launch.kill_tracked()
        assert p.wait(timeout=5) != 0


def test_spawn_sets_done_once_the_command_has_exited(bindir, tmp_path):
    import threading
    gate = tmp_path / "gate"
    done = threading.Event()
    launch.spawn(f"while [ ! -e {gate} ]; do sleep 0.02; done", done=done)
    assert not done.wait(0.2)                    # still running
    gate.touch()
    assert done.wait(3)


def test_spawn_sets_done_under_systemd_run_and_when_it_cannot_start(bindir, tmp_path,
                                                                     monkeypatch):
    import threading
    _fake(bindir, "systemd-run", 'while [ "$1" != "--" ]; do shift; done; shift; exec "$@"\n')
    monkeypatch.setenv("INVOCATION_ID", "abc")
    done = threading.Event()
    launch.spawn("sleep 0.1", done=done)
    assert done.wait(3)
    _fake(bindir, "systemd-run", "exit 1\n")           # falls back to a session
    done = threading.Event()
    launch.spawn("true", done=done)
    assert done.wait(3)
