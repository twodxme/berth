"""Animated keys: decode a GIF (or any picture Pillow reads) or a video into
key-sized frames.

Decoding never runs on the pad loop: ``ClipCache.get`` returns a ready clip
or None and loads in one background thread. Every file is capped (size,
frames, length, pixels) and anything wrong raises in ``load_clip``; the cache
logs it once and the key stays still. Videos go through ffmpeg (60 s timeout,
own process group) into a cache folder that is reused while the file is
unchanged. ffmpeg runs niced on two threads.
"""
from __future__ import annotations

import bisect
import hashlib
import logging
import os
import shutil
import signal
import stat
import subprocess
import tempfile
import threading
import time
from collections import OrderedDict, deque
from dataclasses import dataclass
from pathlib import Path

from PIL import Image, ImageSequence

from . import launch

VIDEO_SUFFIXES = {".mp4", ".webm", ".mov", ".mkv", ".m4v", ".avi"}
MAX_ANIMATION_BYTES = 64 * 1024 * 1024
MAX_FRAMES = 240
MAX_CLIP_SECONDS = 30
MAX_FRAME_PIXELS = 4096 * 4096       # the same cap as a set picture (control.MAX_SET_IMAGE_PIXELS)
MIN_FRAME_SECONDS = 0.02             # shorter (or missing) GIF delays count as DEFAULT
DEFAULT_FRAME_SECONDS = 0.1
VIDEO_FPS = 10
FFMPEG_TIMEOUT = 60.0
FIRST_FRAME_TIMEOUT = 15.0           # render-key's one frame: under Berth's 30 s kill
FFMPEG_THREADS = 2                   # ffmpeg runs niced (+10) on at most this many threads
FFMPEG_NICE = 10
MAX_CLIPS = 24                       # clips ClipCache keeps in memory (>= the N1's 18 screens)
MAX_CLIP_BYTES = 64 * 1024 * 1024    # ... and their frames' pixels (w*h*3) at most this
MAX_FAILED = 256                     # failed file versions remembered
DECODE_SECONDS = 30.0                # a picture's decode (each pass) gives up after this
CACHE_KEEP_DAYS = 30                 # video cache dirs unused this long are removed ...
CACHE_KEEP_NEWEST = 64               # ... except the newest this many
DEFAULT_ANIMATION_FPS = 8            # pad.yaml animation_fps: most frames/s per key
MIN_ANIMATION_FPS, MAX_ANIMATION_FPS = 1, 15
ANIMATION_BUDGET = 24                # most animation frames/s across all keys

log = logging.getLogger(__name__)


class FFmpegMissing(RuntimeError):
    """ffmpeg is not installed (not on PATH)."""


@dataclass(frozen=True)
class Clip:
    frames: "tuple[Image.Image, ...]"
    durations: "tuple[float, ...]"       # seconds per frame

    def frame_at(self, t: float) -> int:
        """The frame shown ``t`` seconds after the start, looping."""
        total = sum(self.durations)
        if len(self.frames) <= 1 or total <= 0:
            return 0
        t = max(0.0, t) % total
        ends, acc = [], 0.0
        for d in self.durations:
            acc += d
            ends.append(acc)
        return min(bisect.bisect_right(ends, t), len(self.frames) - 1)


    def next_change(self, t: float) -> float:
        """Seconds from ``t`` until the frame shown changes (inf: never)."""
        total = sum(self.durations)
        if len(self.frames) <= 1 or total <= 0:
            return float("inf")
        t = max(0.0, t) % total
        acc = 0.0
        for d in self.durations:
            acc += d
            if acc > t:
                return acc - t
        return total - t


def default_cache_dir() -> Path:
    base = os.environ.get("XDG_CACHE_HOME") or str(Path.home() / ".cache")
    return Path(base) / "streamdock" / "animations"


def _shrink(im: Image.Image, key_px: int) -> Image.Image:
    """A frame at least twice the key size, brought cheaply near it (never
    under key_px) so no full-size RGBA copy is made: a JPEG decodes small
    (draft), others are box-reduced; a palette frame, whose indices cannot be
    averaged, is thinned with NEAREST to about twice the key size and left
    to the LANCZOS resize for the rest."""
    factor = min(im.size) // key_px
    if factor < 2:
        return im
    if getattr(im, "format", None) == "JPEG":
        im.draft(im.mode, (im.width // factor, im.height // factor))
        factor = min(im.size) // key_px
        if factor < 2:
            return im
    if im.mode in ("P", "1"):
        step = factor // 2
        if step < 2:
            return im
        return im.resize((im.width // step, im.height // step), Image.NEAREST)
    try:
        return im.reduce(factor)
    except ValueError:              # a mode reduce does not take: leave it whole
        return im


def _square(im: Image.Image, key_px: int) -> Image.Image:
    """Centre-crop to a square, resize to key_px, flatten to RGB on black. A
    frame at least twice the key size is shrunk near it first (_shrink)."""
    if im.width * im.height > MAX_FRAME_PIXELS:
        raise ValueError(f"frame too large ({im.width}x{im.height})")
    im = _shrink(im, key_px).convert("RGBA")
    side = min(im.width, im.height)
    left, top = (im.width - side) // 2, (im.height - side) // 2
    im = im.crop((left, top, left + side, top + side))
    if im.size != (key_px, key_px):
        im = im.resize((key_px, key_px), Image.LANCZOS)
    out = Image.new("RGB", im.size, (0, 0, 0))
    out.paste(im, mask=im.getchannel("A"))
    return out


def _check_file(path: Path) -> os.stat_result:
    st = os.stat(path)
    if not stat.S_ISREG(st.st_mode):
        raise ValueError("not a regular file")
    if st.st_size > MAX_ANIMATION_BYTES:
        raise ValueError(f"file too large ({st.st_size} bytes, at most {MAX_ANIMATION_BYTES})")
    return st


def _sample(durations: "list[float]") -> "tuple[list[int], list[float]]":
    """At most MAX_FRAMES frame indices, evenly over the clip's length, and
    their durations (same total length)."""
    if len(durations) <= MAX_FRAMES:
        return list(range(len(durations))), list(durations)
    total = sum(durations)
    step = total / MAX_FRAMES
    starts, acc = [], 0.0
    for d in durations:
        starts.append(acc)
        acc += d
    picks = [max(0, bisect.bisect_right(starts, k * step) - 1) for k in range(MAX_FRAMES)]
    return picks, [step] * MAX_FRAMES


def _check_deadline(deadline: float) -> None:
    if time.monotonic() > deadline:
        raise TimeoutError(f"decoding took longer than {DECODE_SECONDS:g} s")


def _load_pictures(path: Path, key_px: int) -> Clip:
    with Image.open(path) as im:
        if im.width * im.height > MAX_FRAME_PIXELS:
            raise ValueError(f"picture too large ({im.width}x{im.height})")
        # first pass: the frames' durations, up to MAX_CLIP_SECONDS
        durations: "list[float]" = []
        total = 0.0
        deadline = time.monotonic() + DECODE_SECONDS
        for frame in ImageSequence.Iterator(im):
            _check_deadline(deadline)
            if total >= MAX_CLIP_SECONDS:
                break
            ms = frame.info.get("duration")
            d = ms / 1000.0 if isinstance(ms, (int, float)) and ms >= MIN_FRAME_SECONDS * 1000 \
                else DEFAULT_FRAME_SECONDS
            d = min(d, MAX_CLIP_SECONDS - total)
            durations.append(d)
            total += d
        picks, kept = _sample(durations)
        # second pass: decode only the frames kept
        wanted = set(picks)
        decoded: "dict[int, Image.Image]" = {}
        deadline = time.monotonic() + DECODE_SECONDS
        for i, frame in enumerate(ImageSequence.Iterator(im)):
            _check_deadline(deadline)
            if i > picks[-1]:
                break
            if i in wanted:
                decoded[i] = _square(frame, key_px)
    if not decoded:
        raise ValueError("no frames")
    return Clip(frames=tuple(decoded[i] for i in picks), durations=tuple(kept))


def _video_dir(path: Path, st: os.stat_result, key_px: int, cache_dir: Path) -> Path:
    ident = f"{Path(path).resolve()}\0{st.st_size}\0{st.st_mtime_ns}\0{key_px}"
    return Path(cache_dir) / hashlib.sha256(ident.encode()).hexdigest()


def _run_ffmpeg(path: Path, key_px: int, out_dir: Path, frames: int = MAX_FRAMES,
                timeout: "float | None" = None) -> None:
    """Run ffmpeg niced, on FFMPEG_THREADS threads, in its own process group
    (killed whole on ``timeout``, FFMPEG_TIMEOUT by default). ``nice`` (not a
    preexec_fn: this runs in the loader thread) wraps it when installed."""
    timeout = FFMPEG_TIMEOUT if timeout is None else timeout
    missing = FFmpegMissing("ffmpeg not found (needed for video animations)")
    exe = shutil.which("ffmpeg")
    if exe is None:
        raise missing
    px = key_px
    argv = [exe, "-nostdin", "-v", "error", "-t", str(MAX_CLIP_SECONDS),
            "-protocol_whitelist", "file,pipe", "-i", str(path),
            "-vf", f"fps={VIDEO_FPS},scale={px}:{px}:force_original_aspect_ratio=increase,"
                   f"crop={px}:{px}",
            "-threads", str(FFMPEG_THREADS),
            "-frames:v", str(frames), str(out_dir / "%04d.png")]
    nice = shutil.which("nice")
    if nice is not None:
        argv = [nice, "-n", str(FFMPEG_NICE), *argv]
    try:
        proc = subprocess.Popen(argv, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                stderr=subprocess.PIPE, start_new_session=True)
    except FileNotFoundError as e:
        raise missing from e
    try:
        with launch.tracked(proc):
            _, err = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except OSError:
            pass
        proc.communicate()
        raise TimeoutError(f"ffmpeg took longer than {timeout:g} s") from None
    if proc.returncode != 0:
        msg = (err or b"").decode(errors="replace").strip().splitlines()[-3:]
        raise RuntimeError(f"ffmpeg failed ({proc.returncode}): {' '.join(msg)}")


def _load_video(path: Path, st: os.stat_result, key_px: int, cache_dir: Path) -> Clip:
    done = _video_dir(path, st, key_px, cache_dir)
    if done.is_dir() and not any(done.glob("*.png")):
        shutil.rmtree(done, ignore_errors=True)        # empty: convert again (once)
    if not done.is_dir():
        Path(cache_dir).mkdir(parents=True, exist_ok=True)
        tmp = Path(tempfile.mkdtemp(prefix=".tmp-", dir=cache_dir))
        try:
            _run_ffmpeg(path, key_px, tmp)
            if not any(tmp.glob("*.png")):
                raise RuntimeError("ffmpeg wrote no frames")
            try:
                os.rename(tmp, done)
            except OSError:
                if not done.is_dir():
                    raise
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
    try:
        os.utime(done)                                 # last use, for prune_cache
    except OSError:
        pass
    files = sorted(done.glob("*.png"))[:MAX_FRAMES]
    frames = []
    for f in files:
        with Image.open(f) as im:
            frames.append(_square(im, key_px))
    if not frames:
        raise RuntimeError("no frames in the video cache")
    return Clip(frames=tuple(frames), durations=(1.0 / VIDEO_FPS,) * len(frames))


def load_first_frame(path: Path, key_px: int, cache_dir: Path) -> Image.Image:
    """Only the first frame, as load_clip would give it, for previews: a
    picture's first frame from Pillow; a video's from a finished cache dir if
    there is one, else from ffmpeg asked for one frame (same flags and
    process group, FIRST_FRAME_TIMEOUT: Berth SIGKILLs a render-key after
    30 s, which would orphan ffmpeg, so this gives up and kills it first) into
    a temp dir that is removed. Same caps; raises on anything wrong."""
    path = Path(path)
    st = _check_file(path)
    if path.suffix.lower() not in VIDEO_SUFFIXES:
        with Image.open(path) as im:
            if im.width * im.height > MAX_FRAME_PIXELS:
                raise ValueError(f"picture too large ({im.width}x{im.height})")
            return _square(im, key_px)
    done = _video_dir(path, st, key_px, cache_dir)
    ready = sorted(done.glob("*.png")) if done.is_dir() else []
    if ready:
        try:
            os.utime(done)
        except OSError:
            pass
        with Image.open(ready[0]) as im:
            return _square(im, key_px)
    Path(cache_dir).mkdir(parents=True, exist_ok=True)
    tmp = Path(tempfile.mkdtemp(prefix=".tmp-", dir=cache_dir))
    try:
        _run_ffmpeg(path, key_px, tmp, frames=1, timeout=FIRST_FRAME_TIMEOUT)
        files = sorted(tmp.glob("*.png"))
        if not files:
            raise RuntimeError("ffmpeg wrote no frames")
        with Image.open(files[0]) as im:
            return _square(im, key_px)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def load_clip(path: Path, key_px: int, cache_dir: Path) -> Clip:
    """Decode ``path`` into key_px square RGB frames. Raises on anything wrong
    (missing, not a regular file, too large, not a picture, ffmpeg missing or
    failing or too slow)."""
    path = Path(path)
    st = _check_file(path)
    if path.suffix.lower() in VIDEO_SUFFIXES:
        return _load_video(path, st, key_px, cache_dir)
    return _load_pictures(path, key_px)


def prune_cache(cache_dir: Path, now: "float | None" = None) -> None:
    """Remove leftover ``.tmp-*`` dirs older than FFMPEG_TIMEOUT and finished
    dirs unused for CACHE_KEEP_DAYS, never the newest CACHE_KEEP_NEWEST."""
    now = time.time() if now is None else now
    try:
        entries = [(e, e.stat().st_mtime) for e in Path(cache_dir).iterdir() if e.is_dir()]
    except OSError:
        return
    done = sorted(((e, t) for e, t in entries if not e.name.startswith(".")),
                  key=lambda x: x[1], reverse=True)
    old = [e for e, t in entries
           if e.name.startswith(".tmp-") and now - t > FFMPEG_TIMEOUT]
    old += [e for e, t in done[CACHE_KEEP_NEWEST:] if now - t > CACHE_KEEP_DAYS * 86400]
    for e in old:
        shutil.rmtree(e, ignore_errors=True)


def _clip_bytes(clip: Clip) -> int:
    """Memory a clip holds: Pillow keeps RGB at 4 bytes a pixel."""
    return sum(f.width * f.height * 4 for f in clip.frames)


def _signature(path: Path):
    try:
        st = os.stat(path)
    except OSError:
        return None
    return (st.st_size, st.st_mtime_ns)


class ClipCache:
    """Ready clips by (path, key_px), loaded one at a time in a background
    thread. ``get`` never waits. Failures are remembered per file version and
    logged once (a missing ffmpeg once in total); a changed file is tried
    again. At most ``max_clips`` clips and ``max_bytes`` of frames are kept:
    the least recently used unpinned clips go first, and a pinned clip (the
    active page's, see ``pin``) never goes. If the pinned clips alone are too
    many, the extra one is refused: logged once, its key stays still, and it
    is not loaded again while it stays pinned (no evict-and-reload loop)."""

    def __init__(self, cache_dir: "Path | None" = None, loader=load_clip,
                 max_clips: int = MAX_CLIPS, max_bytes: int = MAX_CLIP_BYTES):
        self.cache_dir = Path(cache_dir) if cache_dir is not None else default_cache_dir()
        self._loader = loader
        self._max = max_clips
        self._max_bytes = max_bytes
        self._clips: "OrderedDict[tuple, tuple]" = OrderedDict()   # ident -> (sig, clip, bytes)
        self._pinned: "set[tuple]" = set()                          # idents never evicted
        self._refused: "set[tuple]" = set()                         # (ident, sig) over the cap
        self._refused_told: "OrderedDict[tuple, None]" = OrderedDict()
        self._failed: "OrderedDict[tuple, None]" = OrderedDict()   # (ident, sig), LRU
        self._pruned = False
        self._queue: "deque[tuple]" = deque()                       # (ident, sig)
        self._busy: "tuple | None" = None
        self._ffmpeg_told = False
        self._cond = threading.Condition()
        self._thread: "threading.Thread | None" = None

    def get(self, path: Path, key_px: int) -> "Clip | None":
        """The clip for this file now, else None (and a load is queued). While
        a changed file reloads, the old clip is still returned; once the file
        is gone or its new version fails, None."""
        ident = (Path(path), key_px)
        sig = _signature(ident[0])
        with self._cond:
            entry = self._clips.get(ident)
            if entry is not None and entry[0] == sig:
                self._clips.move_to_end(ident)
                return entry[1]
            item = (ident, sig)
            if sig is None or item in self._failed:
                if entry is not None:
                    del self._clips[ident]
                if sig is None and item not in self._failed:
                    self._fail(item)
                    log.warning("animation %s: file missing or unreadable", ident[0])
                return None
            if item in self._refused:
                return None
            if item != self._busy and item not in self._queue:
                self._queue.append(item)
                self._start()
                self._cond.notify_all()
            return entry[1] if entry is not None else None

    def _fail(self, item) -> None:
        self._failed[item] = None
        self._failed.move_to_end(item)
        while len(self._failed) > MAX_FAILED:
            self._failed.popitem(last=False)

    def pin(self, keep=()) -> None:
        """The clips the active page shows, a collection of (path, key_px):
        never evicted. Called on every render with the same set it changes
        nothing; a different set (another page) forgets the refusals, so a
        refused clip is tried again once there may be room."""
        pinned = {(Path(p), px) for p, px in keep}
        with self._cond:
            if pinned != self._pinned:
                self._pinned = pinned
                self._refused.clear()
            self._trim()

    def _bytes(self) -> int:
        return sum(n for _, _, n in self._clips.values())

    def _over(self) -> bool:
        return len(self._clips) > self._max or self._bytes() > self._max_bytes

    def _trim(self) -> None:
        """Evict least recently used unpinned clips while over a cap (always
        keeping one clip); if pinned clips alone are over, refuse the most
        recent ones."""
        for ident in [i for i in self._clips if i not in self._pinned]:
            if len(self._clips) <= 1 or not self._over():
                return
            del self._clips[ident]
        while len(self._clips) > 1 and self._over():
            ident, (sig, _, _) = self._clips.popitem(last=True)
            self._refused.add((ident, sig))
            if (ident, sig) not in self._refused_told:
                self._refused_told[(ident, sig)] = None
                while len(self._refused_told) > MAX_FAILED:
                    self._refused_told.popitem(last=False)
                log.warning("animation %s: not kept, this page's animations need more "
                            "memory than %d clips / %d MiB; the key stays still",
                            ident[0], self._max, self._max_bytes // (1024 * 1024))

    def drop_pending(self, keep=()) -> None:
        """Forget queued loads (not the one running) except for ``keep``, a
        collection of (path, key_px)."""
        keep = {(Path(p), px) for p, px in keep}
        with self._cond:
            self._queue = deque(i for i in self._queue if i[0] in keep)
            self._cond.notify_all()

    def wait_idle(self, timeout: float) -> bool:
        """Wait until nothing is queued or loading (tests, the CLI)."""
        with self._cond:
            return self._cond.wait_for(lambda: not self._queue and self._busy is None, timeout)

    def _start(self):
        if self._thread is None or not self._thread.is_alive():
            self._thread = threading.Thread(target=self._work, name="clip-loader", daemon=True)
            self._thread.start()

    def _work(self):
        if not self._pruned:
            self._pruned = True
            prune_cache(self.cache_dir)
        while True:
            with self._cond:
                self._cond.wait_for(lambda: self._queue)
                item = self._busy = self._queue.popleft()
            (path, key_px), sig = item
            clip, err = None, None
            try:
                clip = self._loader(path, key_px, self.cache_dir)
            except Exception as e:      # noqa: BLE001 - incl. DecompressionBombError
                err = e
            with self._cond:
                self._busy = None
                if clip is not None and _signature(path) == sig:
                    self._clips[item[0]] = (sig, clip, _clip_bytes(clip))
                    self._clips.move_to_end(item[0])
                    self._trim()
                elif err is not None:
                    self._fail(item)
                    if isinstance(err, FFmpegMissing):
                        if not self._ffmpeg_told:
                            self._ffmpeg_told = True
                            log.warning("animation: %s; video keys stay still", err)
                    else:
                        log.warning("animation %s: cannot load: %s", path, err)
                self._cond.notify_all()
