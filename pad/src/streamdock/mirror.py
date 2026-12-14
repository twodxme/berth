"""Live mirror of what the pad is showing.

The service writes every drawn key image and a small ``state.json`` into
``$XDG_RUNTIME_DIR/streamdock/live/`` so a window can show the pad without
touching the device. Every write is atomic (temp file + ``os.replace``) and
a failing mirror is logged once and then ignored: it must never stop the pad.
"""
from __future__ import annotations

import json
import os
import sys
import time
from pathlib import Path

from PIL import Image

SLOT_COUNT = 18


def default_live_dir() -> "Path | None":
    base = os.environ.get("XDG_RUNTIME_DIR") or f"/run/user/{os.getuid()}"
    return Path(base) / "streamdock" / "live"


class LiveMirror:
    def __init__(self, dir: "Path | None" = None):
        self.dir = Path(dir) if dir is not None else default_live_dir()
        self._state: dict = {}
        self._warned = False

    def slot_path(self, slot: int) -> Path:
        return self.dir / f"slot-{slot:02d}.png"

    def _fail(self, e: Exception):
        if not self._warned:
            self._warned = True
            print(f"live mirror disabled ({e}); the pad is unaffected", file=sys.stderr,
                  flush=True)

    def _atomic(self, path: Path, write) -> None:
        tmp = path.with_name(path.name + ".tmp")
        try:
            write(tmp)
            os.replace(tmp, path)
        except BaseException:
            tmp.unlink(missing_ok=True)
            raise

    def show(self, slot: int, img: Image.Image) -> None:
        if self.dir is None:
            return
        try:
            self.dir.mkdir(parents=True, exist_ok=True)
            self._atomic(self.slot_path(slot), lambda t: img.convert("RGB").save(t, format="PNG"))
        except OSError as e:
            self._fail(e)

    def fill(self, slot: int, rgb: "tuple[int, int, int]", px: int) -> None:
        self.show(slot, Image.new("RGB", (px, px), tuple(rgb)))

    def clear(self, slot: int) -> None:
        if self.dir is None:
            return
        try:
            self.slot_path(slot).unlink(missing_ok=True)
        except OSError as e:
            self._fail(e)

    def clear_all(self) -> None:
        for slot in range(1, SLOT_COUNT + 1):
            self.clear(slot)

    def state(self, **fields) -> None:
        self._state.update(fields)
        self._state["updated"] = time.time()
        if self.dir is None:
            return
        try:
            self.dir.mkdir(parents=True, exist_ok=True)
            data = json.dumps(self._state)
            self._atomic(self.dir / "state.json", lambda t: t.write_text(data, encoding="utf-8"))
        except OSError as e:
            self._fail(e)
