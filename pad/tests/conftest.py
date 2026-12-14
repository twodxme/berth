import os

import pytest


@pytest.fixture(autouse=True)
def _private_runtime_dir(tmp_path_factory, monkeypatch):
    """A default LiveMirror must never write into the real runtime dir."""
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path_factory.mktemp("xdg-runtime")))


@pytest.fixture(autouse=True)
def _no_real_herdr(tmp_path_factory, monkeypatch):
    """A test must never reach the real herdr (or bring a terminal up): stand-ins
    that fail at once come first on PATH."""
    stubs = tmp_path_factory.mktemp("stub-bin")
    for name in ("herdr", "omarchy-launch-or-focus"):
        exe = stubs / name
        exe.write_text("#!/bin/sh\nexit 1\n")
        exe.chmod(0o755)
    for name in ("notify-send", "wtype"):         # nothing pops up or types
        exe = stubs / name
        exe.write_text("#!/bin/sh\nexit 0\n")
        exe.chmod(0o755)
    monkeypatch.setenv("PATH", f"{stubs}{os.pathsep}{os.environ.get('PATH', '')}")
