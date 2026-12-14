"""Tests for animation clips: decoding (GIF via Pillow, video via ffmpeg),
caps, the video cache and the background ClipCache. ffmpeg is a fake script
on PATH; the real one runs only in the optional test at the end."""
import os
import shutil
import subprocess
import threading
import time

import pytest
from PIL import Image

from streamdock import animation as anim
from streamdock.animation import MAX_FRAMES, Clip, ClipCache, FFmpegMissing, load_clip


def _gif(path, colors, durations=None, size=(40, 20)):
    frames = [Image.new("RGB", size, c) for c in colors]
    kw = {"save_all": True, "append_images": frames[1:], "loop": 0}
    if durations is not None:
        kw["duration"] = durations
    frames[0].save(path, **kw)
    return path


RED, GREEN, BLUE = (255, 0, 0), (0, 255, 0), (0, 0, 255)


# ---- Clip.frame_at -----------------------------------------------------------
def _clip(durations):
    return Clip(frames=tuple(Image.new("RGB", (4, 4)) for _ in durations),
                durations=tuple(durations))


def test_frame_at_follows_durations_and_loops():
    c = _clip([0.1, 0.3, 0.2])
    assert [c.frame_at(t) for t in (0, 0.05, 0.1, 0.39, 0.4, 0.59)] == [0, 0, 1, 1, 2, 2]
    assert c.frame_at(0.6) == 0 and c.frame_at(0.75) == 1          # loops over 0.6 s
    assert c.frame_at(60.05) == 0
    assert c.frame_at(-1) == 0


def test_frame_at_single_frame():
    assert _clip([0.1]).frame_at(123.4) == 0


# ---- GIF decoding --------------------------------------------------------------
def test_gif_frames_are_square_rgb_key_size_with_durations(tmp_path):
    p = _gif(tmp_path / "a.gif", [RED, GREEN, BLUE], durations=[50, 200, 10])
    c = load_clip(p, 32, tmp_path / "cache")
    assert len(c.frames) == 3
    assert all(f.size == (32, 32) and f.mode == "RGB" for f in c.frames)
    assert c.durations == (0.05, 0.2, 0.1)              # < 20 ms counts as 100 ms
    assert c.frames[0].getpixel((16, 16))[0] > 200 and c.frames[1].getpixel((16, 16))[1] > 200


def test_gif_without_duration_uses_100ms(tmp_path):
    p = _gif(tmp_path / "a.gif", [RED, GREEN])
    c = load_clip(p, 16, tmp_path / "cache")
    assert c.durations == (0.1, 0.1)


def test_gif_is_centre_cropped(tmp_path):
    im = Image.new("RGB", (60, 20), RED)
    im.paste(GREEN, (20, 0, 40, 20))                   # the centre square is green
    p = tmp_path / "wide.gif"
    im.save(p, save_all=True, append_images=[im.copy()])
    c = load_clip(p, 16, tmp_path / "cache")
    assert c.frames[0].getpixel((0, 8))[1] > 200 and c.frames[0].getpixel((15, 8))[1] > 200


def test_still_png_is_a_one_frame_clip(tmp_path):
    p = tmp_path / "still.png"
    Image.new("RGB", (10, 10), BLUE).save(p)
    c = load_clip(p, 8, tmp_path / "cache")
    assert len(c.frames) == 1 and c.frame_at(5) == 0


def test_long_gif_is_sampled_to_240_frames_keeping_its_length(tmp_path):
    colors = [(i % 256, (i * 7) % 256, 0) for i in range(600)]
    p = _gif(tmp_path / "long.gif", colors, durations=[40] * 600, size=(8, 8))
    c = load_clip(p, 8, tmp_path / "cache")
    assert len(c.frames) == MAX_FRAMES
    assert sum(c.durations) == pytest.approx(24.0)        # 600 x 40 ms


def test_gif_longer_than_30s_is_cut(tmp_path):
    p = _gif(tmp_path / "slow.gif", [RED, GREEN, BLUE, RED], durations=[10000] * 4, size=(8, 8))
    c = load_clip(p, 8, tmp_path / "cache")
    assert len(c.frames) == 3 and sum(c.durations) == pytest.approx(30.0)


def test_too_big_file_is_refused_before_decoding(tmp_path, monkeypatch):
    p = _gif(tmp_path / "a.gif", [RED, GREEN])
    monkeypatch.setattr(anim, "MAX_ANIMATION_BYTES", 10)
    opened = []
    monkeypatch.setattr(anim.Image, "open", lambda *a, **k: opened.append(a))
    with pytest.raises(ValueError, match="too large"):
        load_clip(p, 8, tmp_path / "cache")
    assert opened == []


def test_too_many_pixels_is_refused(tmp_path, monkeypatch):
    p = _gif(tmp_path / "a.gif", [RED, GREEN], size=(40, 40))
    monkeypatch.setattr(anim, "MAX_FRAME_PIXELS", 100)
    with pytest.raises(ValueError, match="too large"):
        load_clip(p, 8, tmp_path / "cache")


@pytest.mark.parametrize("name,data", [("notes.gif", b"just some text\n"),
                                        ("cut.gif", None)])
def test_non_image_and_truncated_gif_are_refused(tmp_path, name, data):
    p = tmp_path / name
    if data is None:                                    # a truncated GIF
        full = _gif(tmp_path / "full.gif", [RED, GREEN, BLUE], size=(30, 30)).read_bytes()
        data = full[:len(full) // 3]
    p.write_bytes(data)
    with pytest.raises(Exception):
        load_clip(p, 8, tmp_path / "cache")


def test_not_a_regular_file_is_refused(tmp_path):
    with pytest.raises(ValueError, match="regular"):
        load_clip(tmp_path, 8, tmp_path / "cache")


def test_missing_file_raises(tmp_path):
    with pytest.raises(OSError):
        load_clip(tmp_path / "gone.gif", 8, tmp_path / "cache")


# ---- video via ffmpeg (a fake on PATH) -------------------------------------------
def _fake_ffmpeg(tmp_path, monkeypatch, body):
    """Put a fake ffmpeg first on PATH; it appends its arguments to calls.txt."""
    bindir = tmp_path / "bin"
    bindir.mkdir(exist_ok=True)
    frame = tmp_path / "frame.png"
    Image.new("RGB", (16, 16), GREEN).save(frame)
    calls = tmp_path / "calls.txt"
    exe = bindir / "ffmpeg"
    exe.write_text("#!/bin/sh\n"
                   f'printf "%s\\n" "$*" >> "{calls}"\n'
                   'for a; do last="$a"; done\n'
                   'out=$(dirname "$last")\n'
                   f'FRAME="{frame}"\n' + body)
    exe.chmod(0o755)
    monkeypatch.setenv("PATH", f"{bindir}{os.pathsep}{os.environ['PATH']}")
    return calls


WRITE_3 = 'for i in 0001 0002 0003; do cp "$FRAME" "$out/$i.png"; done\n'


def _video(tmp_path, name="clip.mp4"):
    p = tmp_path / name
    p.write_bytes(b"not really a video")
    return p


def test_video_runs_ffmpeg_with_the_given_arguments(tmp_path, monkeypatch):
    calls = _fake_ffmpeg(tmp_path, monkeypatch, WRITE_3)
    c = load_clip(_video(tmp_path), 16, tmp_path / "cache")
    assert len(c.frames) == 3 and c.durations == (0.1, 0.1, 0.1)
    assert all(f.size == (16, 16) and f.mode == "RGB" for f in c.frames)
    args = calls.read_text().split()
    assert args[:8] == ["-nostdin", "-v", "error", "-t", "30",
                        "-protocol_whitelist", "file,pipe", "-i"]
    assert args[8] == str(tmp_path / "clip.mp4")
    assert args[9:15] == ["-vf", "fps=10,scale=16:16:force_original_aspect_ratio=increase,"
                          "crop=16:16", "-threads", "2", "-frames:v", "240"]
    assert args[15].endswith("/%04d.png")


def test_ffmpeg_runs_niced(tmp_path, monkeypatch):
    seen = tmp_path / "nice.txt"
    _fake_ffmpeg(tmp_path, monkeypatch, f'cut -d" " -f19 /proc/$$/stat > "{seen}"\n' + WRITE_3)
    load_clip(_video(tmp_path), 16, tmp_path / "cache")
    assert int(seen.read_text()) == min(19, os.nice(0) + 10)


def test_video_cache_is_reused_without_running_ffmpeg(tmp_path, monkeypatch):
    calls = _fake_ffmpeg(tmp_path, monkeypatch, WRITE_3)
    v = _video(tmp_path, "clip.webm")
    load_clip(v, 16, tmp_path / "cache")
    c = load_clip(v, 16, tmp_path / "cache")
    assert len(c.frames) == 3 and len(calls.read_text().splitlines()) == 1
    done = [d for d in (tmp_path / "cache").iterdir()]
    assert len(done) == 1 and not done[0].name.startswith(".")      # no temp dir left
    load_clip(v, 24, tmp_path / "cache")                             # other size: new run
    assert len(calls.read_text().splitlines()) == 2


def test_video_ffmpeg_failure_raises_and_leaves_no_cache(tmp_path, monkeypatch):
    _fake_ffmpeg(tmp_path, monkeypatch, 'echo "bad input" >&2\nexit 1\n')
    with pytest.raises(RuntimeError, match="bad input"):
        load_clip(_video(tmp_path), 16, tmp_path / "cache")
    assert list((tmp_path / "cache").iterdir()) == []


def test_video_with_no_frames_raises(tmp_path, monkeypatch):
    _fake_ffmpeg(tmp_path, monkeypatch, "exit 0\n")
    with pytest.raises(RuntimeError):
        load_clip(_video(tmp_path), 16, tmp_path / "cache")


def test_ffmpeg_missing_raises_ffmpeg_missing(tmp_path, monkeypatch):
    empty = tmp_path / "empty-bin"
    empty.mkdir()
    monkeypatch.setenv("PATH", str(empty))
    with pytest.raises(FFmpegMissing):
        load_clip(_video(tmp_path), 16, tmp_path / "cache")


def _gone(pid):
    try:
        with open(f"/proc/{pid}/stat") as f:
            return f.read().split(")")[-1].split()[0] == "Z"
    except (FileNotFoundError, ProcessLookupError):     # gone (or going) mid-read
        return True


def test_timed_out_ffmpeg_is_killed_with_its_children(tmp_path, monkeypatch):
    pids = tmp_path / "pids"
    _fake_ffmpeg(tmp_path, monkeypatch, f'sleep 30 &\necho $! > "{pids}"\nwait\n')
    monkeypatch.setattr(anim, "FFMPEG_TIMEOUT", 0.5)
    start = time.monotonic()
    with pytest.raises(TimeoutError):
        load_clip(_video(tmp_path), 16, tmp_path / "cache")
    assert time.monotonic() - start < 5
    child = int(pids.read_text())
    deadline = time.monotonic() + 3
    while not _gone(child) and time.monotonic() < deadline:
        time.sleep(0.05)
    assert _gone(child)
    assert list((tmp_path / "cache").iterdir()) == []


def test_default_cache_dir(monkeypatch, tmp_path):
    monkeypatch.setenv("XDG_CACHE_HOME", str(tmp_path))
    assert anim.default_cache_dir() == tmp_path / "streamdock" / "animations"
    monkeypatch.delenv("XDG_CACHE_HOME")
    assert anim.default_cache_dir() == \
        anim.Path.home() / ".cache" / "streamdock" / "animations"


# ---- ClipCache -------------------------------------------------------------------
class Loader:
    """A load_clip stand-in that counts calls and can fail or block."""

    def __init__(self, fail=None):
        self.calls = []
        self.fail = fail
        self.gate = threading.Event()
        self.gate.set()

    def __call__(self, path, key_px, cache_dir):
        self.calls.append((path, key_px))
        self.gate.wait(5)
        if self.fail is not None:
            raise self.fail
        return _clip([0.1, 0.1])


def _until(cond, timeout=3):
    deadline = time.monotonic() + timeout
    while not cond():
        if time.monotonic() > deadline:
            raise AssertionError("timed out")
        time.sleep(0.01)


def test_clip_cache_loads_once_in_the_background(tmp_path):
    p = _gif(tmp_path / "a.gif", [RED, GREEN])
    loader = Loader()
    loader.gate.clear()
    cache = ClipCache(tmp_path / "cache", loader=loader)
    assert cache.get(p, 16) is None                      # never waits
    assert cache.get(p, 16) is None
    loader.gate.set()
    cache.wait_idle(3)
    clip = cache.get(p, 16)
    assert isinstance(clip, Clip) and cache.get(p, 16) is clip
    assert len(loader.calls) == 1


def test_clip_cache_logs_a_failure_once_and_retries_a_changed_file(tmp_path, caplog):
    p = _gif(tmp_path / "a.gif", [RED, GREEN])
    loader = Loader(fail=ValueError("broken"))
    cache = ClipCache(tmp_path / "cache", loader=loader)
    for _ in range(5):
        cache.get(p, 16)
        cache.wait_idle(3)
    assert len(loader.calls) == 1
    assert sum("broken" in r.getMessage() for r in caplog.records) == 1
    loader.fail = None
    _gif(p, [RED, GREEN, BLUE])                          # changed: size differs
    os.utime(p, ns=(1, 1))
    assert cache.get(p, 16) is None
    cache.wait_idle(3)
    assert cache.get(p, 16) is not None and len(loader.calls) == 2


def test_clip_cache_logs_ffmpeg_missing_once_in_total(tmp_path, caplog):
    loader = Loader(fail=FFmpegMissing("ffmpeg not found"))
    cache = ClipCache(tmp_path / "cache", loader=loader)
    for name in ("a.mp4", "b.mp4", "c.webm"):
        v = _video(tmp_path, name)
        cache.get(v, 16)
        cache.wait_idle(3)
        cache.get(v, 16)
    assert len(loader.calls) == 3
    assert sum("ffmpeg" in r.getMessage() for r in caplog.records) == 1


def test_clip_cache_missing_file_is_remembered(tmp_path, caplog):
    loader = Loader()
    cache = ClipCache(tmp_path / "cache", loader=loader)
    for _ in range(3):
        assert cache.get(tmp_path / "gone.gif", 16) is None
        cache.wait_idle(3)
    assert loader.calls == []
    assert sum("gone.gif" in r.getMessage() for r in caplog.records) == 1


def test_clip_cache_holds_at_most_max_clips(tmp_path):
    assert anim.MAX_CLIPS >= 18                          # the N1's screens, all animated
    loader = Loader()
    cache = ClipCache(tmp_path / "cache", loader=loader)
    paths = [_gif(tmp_path / f"{i}.gif", [RED, GREEN], size=(4, 4))
             for i in range(anim.MAX_CLIPS + 1)]
    for p in paths:
        cache.get(p, 8)
        cache.wait_idle(3)
        assert cache.get(p, 8) is not None
    assert cache.get(paths[0], 8) is None                # the oldest was dropped
    cache.wait_idle(3)
    assert len(loader.calls) == anim.MAX_CLIPS + 2


def test_clip_cache_never_evicts_a_pinned_clip(tmp_path):
    """18 keys on one page, more than the cache's clip count: the pinned ones
    load once and stay; an unpinned one is what goes."""
    loader = Loader()
    cache = ClipCache(tmp_path / "cache", loader=loader, max_clips=18)
    paths = [_gif(tmp_path / f"k{i}.gif", [RED, GREEN], size=(4, 4)) for i in range(18)]
    extra = _gif(tmp_path / "extra.gif", [RED, GREEN], size=(4, 4))
    cache.get(extra, 8)
    cache.wait_idle(3)
    cache.pin({(p, 8) for p in paths})
    for _ in range(20):                                  # many passes
        got = [cache.get(p, 8) for p in paths]
        cache.wait_idle(3)
    assert all(c is not None for c in got)
    assert sorted(p.name for p, _ in loader.calls) == sorted(
        [p.name for p in paths] + ["extra.gif"])         # each loaded once
    assert cache.get(extra, 8) is None                   # the unpinned one went


def test_clip_cache_refuses_pinned_clips_over_the_byte_cap_once(tmp_path, caplog):
    """Pinned clips that alone pass the byte cap: the extra one is refused,
    logged once and stays still; nothing is evicted and loaded again."""
    loader = Loader()
    cache = ClipCache(tmp_path / "cache", loader=loader, max_bytes=270)   # a clip: 128 B (4 B/px)
    paths = [_gif(tmp_path / f"k{i}.gif", [RED, GREEN], size=(4, 4)) for i in range(3)]
    cache.pin({(p, 8) for p in paths})
    for _ in range(10):
        got = [cache.get(p, 8) for p in paths]
        cache.wait_idle(3)
    got = [cache.get(p, 8) for p in paths]
    assert sum(c is not None for c in got) == 2
    assert len(loader.calls) == 3                        # no reload, ever
    assert sum("memory" in r.getMessage() for r in caplog.records) == 1
    refused = paths[[c is None for c in got].index(True)]
    cache.pin({(refused, 8)})                            # another page: room again
    cache.get(refused, 8)
    cache.wait_idle(3)
    assert cache.get(refused, 8) is not None and len(loader.calls) == 4


def test_clip_cache_drop_pending_skips_queued_loads(tmp_path):
    loader = Loader()
    loader.gate.clear()
    cache = ClipCache(tmp_path / "cache", loader=loader)
    a, b, c = (_gif(tmp_path / f"{n}.gif", [RED, GREEN], size=(4, 4)) for n in "abc")
    cache.get(a, 8)
    _until(lambda: len(loader.calls) == 1)               # a is loading
    cache.get(b, 8)
    cache.get(c, 8)
    cache.drop_pending(keep={(c, 8)})                    # b is no longer wanted
    loader.gate.set()
    cache.wait_idle(3)
    assert [p for p, _ in loader.calls] == [a, c]
    assert cache.get(b, 8) is None                       # asked again: queued again
    cache.wait_idle(3)
    assert [p for p, _ in loader.calls] == [a, c, b]


# ---- the real ffmpeg (optional) ----------------------------------------------------
@pytest.mark.skipif(shutil.which("ffmpeg") is None, reason="ffmpeg not installed")
def test_real_ffmpeg_converts_a_tiny_clip(tmp_path):
    src = tmp_path / "tiny.mp4"
    subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                    "testsrc=size=64x48:rate=10:duration=1", "-pix_fmt", "yuv420p", str(src)],
                   check=True, timeout=60)
    c = load_clip(src, 32, tmp_path / "cache")
    assert 8 <= len(c.frames) <= 11
    assert all(f.size == (32, 32) and f.mode == "RGB" for f in c.frames)


# ---- fix round 1 ------------------------------------------------------------------
def test_picture_decode_has_a_deadline(tmp_path, monkeypatch):
    p = _gif(tmp_path / "a.gif", [RED, GREEN, BLUE])
    monkeypatch.setattr(anim, "DECODE_SECONDS", -1)
    with pytest.raises(TimeoutError):
        load_clip(p, 8, tmp_path / "cache")


def test_ffmpeg_reads_only_files(tmp_path, monkeypatch):
    calls = _fake_ffmpeg(tmp_path, monkeypatch, WRITE_3)
    load_clip(_video(tmp_path), 16, tmp_path / "cache")
    args = calls.read_text().split()
    i = args.index("-i")
    assert args[i - 2:i] == ["-protocol_whitelist", "file,pipe"]


def test_empty_finished_cache_dir_is_redone_once(tmp_path, monkeypatch):
    calls = _fake_ffmpeg(tmp_path, monkeypatch, WRITE_3)
    v = _video(tmp_path)
    done = anim._video_dir(v, os.stat(v), 16, tmp_path / "cache")
    done.mkdir(parents=True)
    c = load_clip(v, 16, tmp_path / "cache")
    assert len(c.frames) == 3 and len(calls.read_text().splitlines()) == 1


def test_a_used_cache_dir_is_touched(tmp_path, monkeypatch):
    _fake_ffmpeg(tmp_path, monkeypatch, WRITE_3)
    v = _video(tmp_path)
    load_clip(v, 16, tmp_path / "cache")
    done = anim._video_dir(v, os.stat(v), 16, tmp_path / "cache")
    os.utime(done, (1, 1))
    load_clip(v, 16, tmp_path / "cache")
    assert done.stat().st_mtime > 1e9


def _aged_dir(root, name, age, now):
    d = root / name
    d.mkdir(parents=True)
    os.utime(d, (now - age, now - age))
    return d


def test_prune_cache_drops_old_temp_and_unused_dirs(tmp_path):
    now = time.time()
    day = 86400
    old_tmp = _aged_dir(tmp_path, ".tmp-old", anim.FFMPEG_TIMEOUT + 5, now)
    new_tmp = _aged_dir(tmp_path, ".tmp-new", 1, now)
    fresh = [_aged_dir(tmp_path, f"f{i}", i, now) for i in range(70)]      # newest 70
    stale = _aged_dir(tmp_path, "stale", 40 * day, now)
    anim.prune_cache(tmp_path, now=now)
    assert not old_tmp.exists() and new_tmp.exists()
    assert not stale.exists() and all(d.exists() for d in fresh)       # < 30 days: kept
    for d in fresh[60:]:
        os.utime(d, (now - 40 * day, now - 40 * day))
    anim.prune_cache(tmp_path, now=now)
    kept = sorted(p.name for p in tmp_path.iterdir() if not p.name.startswith("."))
    assert len(kept) == 64 and all(d.exists() for d in fresh[:60])    # the newest 64 stay


def test_clip_cache_prunes_the_disk_cache_on_its_first_load(tmp_path):
    cache_dir = tmp_path / "cache"
    old = _aged_dir(cache_dir, ".tmp-left", anim.FFMPEG_TIMEOUT + 5, time.time())
    cache = ClipCache(cache_dir, loader=Loader())
    cache.get(_gif(tmp_path / "a.gif", [RED, GREEN]), 8)
    cache.wait_idle(3)
    assert not old.exists()


def test_clip_cache_memory_is_capped_in_bytes(tmp_path):
    cache = ClipCache(tmp_path / "cache", loader=Loader(), max_bytes=270)   # a clip: 128 B (4 B/px)
    paths = [_gif(tmp_path / f"{i}.gif", [RED, GREEN], size=(4, 4)) for i in range(3)]
    for p in paths:
        cache.get(p, 8)
        cache.wait_idle(3)
    assert cache.get(paths[1], 8) is not None and cache.get(paths[2], 8) is not None
    assert cache.get(paths[0], 8) is None                # the oldest went for the bytes


def test_clip_cache_remembers_at_most_256_failures(tmp_path, monkeypatch):
    monkeypatch.setattr(anim, "MAX_FAILED", 3)
    cache = ClipCache(tmp_path / "cache", loader=Loader())
    for i in range(6):
        cache.get(tmp_path / f"gone{i}.gif", 8)
    assert len(cache._failed) == 3


def test_clip_cache_keeps_the_old_clip_while_a_changed_file_reloads(tmp_path):
    p = _gif(tmp_path / "a.gif", [RED, GREEN])
    loader = Loader()
    cache = ClipCache(tmp_path / "cache", loader=loader)
    cache.get(p, 8)
    cache.wait_idle(3)
    old = cache.get(p, 8)
    loader.gate.clear()
    _gif(p, [RED, GREEN, BLUE])
    os.utime(p, ns=(1, 1))
    assert cache.get(p, 8) is old                        # still the old frames
    loader.fail = ValueError("broken now")
    loader.gate.set()
    cache.wait_idle(3)
    assert cache.get(p, 8) is None                       # the new version is broken: still
    p.unlink()
    assert cache.get(p, 8) is None


def test_clip_cache_deleted_file_drops_its_clip(tmp_path):
    p = _gif(tmp_path / "a.gif", [RED, GREEN])
    cache = ClipCache(tmp_path / "cache", loader=Loader())
    cache.get(p, 8)
    cache.wait_idle(3)
    assert cache.get(p, 8) is not None
    p.unlink()
    assert cache.get(p, 8) is None


# ---- fix round 2: first frame only (render-key) ---------------------------------------
from typer.testing import CliRunner  # noqa: E402

from streamdock.cli import app  # noqa: E402


def test_first_frame_of_a_gif_decodes_only_frame_one(tmp_path, monkeypatch):
    p = _gif(tmp_path / "a.gif", [RED, GREEN, BLUE])
    monkeypatch.setattr(anim, "_load_pictures", lambda *a: pytest.fail("whole clip decoded"))
    f = anim.load_first_frame(p, 16, tmp_path / "cache")
    assert f.size == (16, 16) and f.getpixel((8, 8))[0] > 200


def test_first_frame_of_a_video_asks_ffmpeg_for_one_frame(tmp_path, monkeypatch):
    calls = _fake_ffmpeg(tmp_path, monkeypatch, 'cp "$FRAME" "$out/0001.png"\n')
    f = anim.load_first_frame(_video(tmp_path), 16, tmp_path / "cache")
    assert f.size == (16, 16) and f.getpixel((8, 8))[1] > 200
    args = calls.read_text().split()
    assert args[args.index("-frames:v") + 1] == "1"
    i = args.index("-i")
    assert args[i - 2:i] == ["-protocol_whitelist", "file,pipe"]
    assert not any(d.name.startswith(".") for d in (tmp_path / "cache").iterdir()) \
        if (tmp_path / "cache").exists() else True                 # no temp dir left


def test_first_frame_reuses_a_ready_video_cache(tmp_path, monkeypatch):
    calls = _fake_ffmpeg(tmp_path, monkeypatch, WRITE_3)
    v = _video(tmp_path)
    load_clip(v, 16, tmp_path / "cache")                             # the full clip, once
    anim.load_first_frame(v, 16, tmp_path / "cache")
    assert len(calls.read_text().splitlines()) == 1


def test_first_frame_gives_up_before_berth_kills_render_key():
    """Berth kills a hung render-key after 30 s with SIGKILL, which would leave
    ffmpeg (in its own process group) running: the first frame's own timeout
    must fire first, so render-key kills ffmpeg's group itself."""
    assert anim.FIRST_FRAME_TIMEOUT <= 20


def test_first_frame_timeout_kills_ffmpeg(tmp_path, monkeypatch):
    pids = tmp_path / "pids"
    _fake_ffmpeg(tmp_path, monkeypatch, f'sleep 30 &\necho $! > "{pids}"\nwait\n')
    monkeypatch.setattr(anim, "FIRST_FRAME_TIMEOUT", 0.5)     # FFMPEG_TIMEOUT stays 60
    start = time.monotonic()
    with pytest.raises(TimeoutError):
        anim.load_first_frame(_video(tmp_path), 16, tmp_path / "cache")
    assert time.monotonic() - start < 5
    child = int(pids.read_text())
    deadline = time.monotonic() + 3
    while not _gone(child) and time.monotonic() < deadline:
        time.sleep(0.05)
    assert _gone(child)


def _render_video_key(tmp_path, monkeypatch):
    monkeypatch.setenv("XDG_CACHE_HOME", str(tmp_path / "xdg-cache"))
    d = tmp_path / "sets" / "daily"
    d.mkdir(parents=True, exist_ok=True)
    if not (d / "clip.mp4").exists():
        (d / "clip.mp4").write_bytes(b"not really a video")
    out = tmp_path / "k.png"
    r = CliRunner().invoke(app, ["render-key", "--json", '{"position":0,"animation":"clip.mp4"}',
                                 "--out", str(out), "--sets", str(tmp_path), "--set", "daily"])
    assert r.exit_code == 0, r.output
    return Image.open(out).convert("RGB").getpixel((64, 64)), d / "clip.mp4"


def test_render_key_on_a_video_asks_ffmpeg_for_one_frame_only(tmp_path, monkeypatch):
    calls = _fake_ffmpeg(tmp_path, monkeypatch, 'cp "$FRAME" "$out/0001.png"\n')
    px, _ = _render_video_key(tmp_path, monkeypatch)
    assert px[1] > 200
    for line in calls.read_text().splitlines():
        args = line.split()
        assert args[args.index("-frames:v") + 1] == "1"


def test_render_key_on_a_video_reuses_a_ready_cache(tmp_path, monkeypatch):
    calls = _fake_ffmpeg(tmp_path, monkeypatch, WRITE_3)
    monkeypatch.setenv("XDG_CACHE_HOME", str(tmp_path / "xdg-cache"))
    d = tmp_path / "sets" / "daily"
    d.mkdir(parents=True)
    v = d / "clip.mp4"
    v.write_bytes(b"not really a video")
    load_clip(v, 128, anim.default_cache_dir())                       # the pad converted it
    n = len(calls.read_text().splitlines())
    px, _ = _render_video_key(tmp_path, monkeypatch)
    assert px[1] > 200 and len(calls.read_text().splitlines()) == n


def test_clip_cache_at_the_real_caps_refuses_past_64_mib_once(tmp_path, caplog):
    """N1-sized clips (240 frames of 128 px, about 15.7 MB each at 4 B/px)
    on one page: four fit in 64 MiB; the other three are refused once each
    and never loaded again, while the four keep playing."""
    one = Image.new("RGB", (128, 128))
    calls = []

    def loader(path, key_px, cache_dir):
        calls.append(path.name)
        return Clip(frames=(one,) * MAX_FRAMES, durations=(0.1,) * MAX_FRAMES)

    cache = ClipCache(tmp_path / "cache", loader=loader)
    paths = [_gif(tmp_path / f"k{i}.gif", [RED, GREEN], size=(4, 4)) for i in range(7)]
    keep = {(p, 128) for p in paths}
    for _ in range(15):
        cache.pin(keep)
        for p in paths:
            cache.get(p, 128)
        cache.wait_idle(3)
    got = [cache.get(p, 128) for p in paths]
    assert sum(c is not None for c in got) == 4
    assert sorted(calls) == sorted(p.name for p in paths)          # each loaded once
    assert sum("memory" in r.getMessage() for r in caplog.records) == 3


# ---- memory: 4 bytes a pixel, big GIF frames shrunk before the crop -----------------
def test_clip_memory_counts_four_bytes_a_pixel():
    clip = Clip(frames=tuple(Image.new("RGB", (112, 112)) for _ in range(3)),
                durations=(0.1,) * 3)
    assert anim._clip_bytes(clip) == 3 * 112 * 112 * 4


def _big_gif(path, side=900, mode="RGB"):
    frames = [Image.new("RGB", (side, side // 2 * 2), c) for c in ((200, 0, 0), (0, 200, 0))]
    if mode == "P":
        frames = [f.convert("P") for f in frames]
    frames[0].save(path, save_all=True, append_images=frames[1:], duration=100, loop=0)


def test_big_gif_frames_are_reduced_near_key_size_before_cropping(tmp_path, monkeypatch):
    path = tmp_path / "big.gif"
    _big_gif(path)
    seen = {"shrunk": [], "lanczos": [], "full_rgba": 0}
    real = {n: getattr(Image.Image, n) for n in ("reduce", "resize", "convert")}

    def reduce(self, factor, *a, **kw):
        seen["shrunk"].append(self.size)
        return real["reduce"](self, factor, *a, **kw)

    def resize(self, size, resample=None, *a, **kw):
        if resample == Image.LANCZOS:
            seen["lanczos"].append(self.size)
        elif resample == Image.NEAREST:
            seen["shrunk"].append(self.size)
        return real["resize"](self, size, resample, *a, **kw)

    def convert(self, mode=None, *a, **kw):
        if mode == "RGBA" and min(self.size) >= 900:
            seen["full_rgba"] += 1
        return real["convert"](self, mode, *a, **kw)
    for name, fn in (("reduce", reduce), ("resize", resize), ("convert", convert)):
        monkeypatch.setattr(Image.Image, name, fn)
    clip = load_clip(path, 112, tmp_path / "cache")
    assert [f.size for f in clip.frames] == [(112, 112), (112, 112)]
    assert clip.frames[0].getpixel((56, 56))[0] > 150 and clip.frames[1].getpixel((56, 56))[1] > 150
    assert len(seen["shrunk"]) == 2 and all(min(s) >= 900 for s in seen["shrunk"])
    assert all(max(s) <= 4 * 112 for s in seen["lanczos"])     # LANCZOS only near key size
    assert seen["full_rgba"] == 0                              # no 4 B/px copy at full size


def test_a_palette_gif_frame_shrinks_too():
    im = Image.new("RGB", (900, 900), (0, 0, 200)).convert("P")
    out = anim._square(im, 112)
    assert out.size == (112, 112) and out.getpixel((56, 56))[2] > 150


def test_small_frames_are_not_reduced(tmp_path, monkeypatch):
    called = []
    monkeypatch.setattr(Image.Image, "reduce", lambda self, *a, **k: called.append(1))
    out = anim._square(Image.new("RGB", (200, 150), (1, 2, 3)), 112)
    assert out.size == (112, 112) and not called
