"""Geometry tests for the key-face renderer (pure Pillow, no hardware).

These lock in the alignment contract: every M18 face is exactly 64px square, each
icon's ink is centered on the key, an icon+caption reads as a centered group,
the masked corners stay background, and the display calibration shifts the whole
face as one registered unit (frame + icon + caption + corner-rounding together).
"""
from streamdock.control import DISPLAY_CAL, Config, KeyConfig, Page, Runner
from streamdock.device import KEY_PX
from streamdock.layout import DEFAULT_LAYOUT
from streamdock.profile import HOTSPOTEK_M18
from streamdock.render import icon_names, render_key

DARK = (30, 30, 30)          # dark bg -> light auto-fg, so ink is high-luma
MID = KEY_PX / 2 - 0.5       # geometric center in pixel coordinates
# proportional-bar icons: their solid fill is level-dependent and left-aligned
# by design (a progress bar), so the visible ink is not meant to be centered.
LEVEL_ICONS = {"meter", "brightness"}


def _centered_icons():
    return [n for n in icon_names() if n not in LEVEL_ICONS]


def _luma(p):
    return 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]


def ink(img, thr=150):
    """Coordinates of foreground (icon/caption) pixels: bright ink over the
    dark gradient. The black masked corners fall well below the threshold."""
    px = img.load()
    return [(x, y) for y in range(img.height) for x in range(img.width)
            if _luma(px[x, y]) > thr]


def bbox_center(pts):
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    return (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2


# ---- basic output contract -------------------------------------------------
def test_output_is_key_sized_rgb():
    img = render_key(icon="power", color=DARK)
    # Literal hardware contract: do not derive this assertion from KEY_PX.
    assert KEY_PX == 64
    assert HOTSPOTEK_M18.key_px == 64
    assert img.size == (64, 64)
    assert img.mode == "RGB"


def test_blank_face_still_key_sized():
    img = render_key(color=DARK)
    assert img.size == (KEY_PX, KEY_PX)


# ---- horizontal centering --------------------------------------------------
def test_every_icon_bbox_horizontally_centered():
    for name in _centered_icons():
        pts = ink(render_key(icon=name, color=DARK))
        assert pts, name
        cx, _ = bbox_center(pts)
        assert abs(cx - MID) <= 0.5, (name, cx)


def test_symmetric_icons_have_balanced_ink_mass():
    # symmetric-by-design glyphs: the ink centroid sits on the vertical midline
    for name in ("power", "sun", "plus", "minus", "gear", "dot", "monitor"):
        pts = ink(render_key(icon=name, color=DARK))
        centroid_x = sum(x for x, _ in pts) / len(pts)
        assert abs(centroid_x - MID) <= 0.5, (name, centroid_x)


def test_full_meter_bar_is_centered():
    # at level 1.0 the fill spans the whole track, so the ink is centered
    pts = ink(render_key(icon="meter", color=DARK, level=1.0))
    cx, _ = bbox_center(pts)
    assert abs(cx - MID) <= 0.5


# ---- vertical centering ----------------------------------------------------
def test_iconless_icon_bbox_vertically_centered():
    # with no caption the icon owns the whole face and sits dead-center. The
    # default "slate" look deliberately lifts the icon above an accent bar, so
    # the dead-center contract belongs to the full-bleed "vivid" look.
    for name in _centered_icons():
        pts = ink(render_key(icon=name, color=DARK, style="vivid"))
        _, cy = bbox_center(pts)
        assert abs(cy - MID) <= 0.5, (name, cy)


# ---- icon + caption group --------------------------------------------------
def test_icon_and_caption_form_a_centered_group():
    pts = ink(render_key(icon="bulb", label="Lights", color=DARK))
    _, cy = bbox_center(pts)
    # the whole group sits in the middle band of the key
    assert 0.30 * KEY_PX <= cy <= 0.66 * KEY_PX
    # icon ink above the middle, caption ink below it
    assert any(y < 0.5 * KEY_PX for _, y in pts)
    assert any(y > 0.66 * KEY_PX for _, y in pts)


def test_caption_stays_off_the_masked_corners():
    # a wide caption must not bleed into the rounded corners / bottom edge
    img = render_key(icon="meter", label="MMMMMM", color=DARK)
    corner = int(KEY_PX * 0.16) + 1
    for x, y in ink(img):
        near_l, near_r = x < corner, x > KEY_PX - 1 - corner
        near_t, near_b = y < corner, y > KEY_PX - 1 - corner
        assert not ((near_l or near_r) and (near_t or near_b)), (x, y)


# ---- masked corners are background ----------------------------------------
def test_corners_are_black_background():
    img = render_key(icon="gear", label="Test", color=DARK)
    px = img.load()
    for x, y in ((0, 0), (KEY_PX - 1, 0), (0, KEY_PX - 1), (KEY_PX - 1, KEY_PX - 1)):
        assert px[x, y] == (0, 0, 0), (x, y, px[x, y])


# ---- whole-face calibration is a registered translation --------------------
def test_default_render_is_deterministic():
    a = render_key(icon="sun", label="Sun", color=DARK)
    b = render_key(icon="sun", label="Sun", color=DARK)
    assert a.tobytes() == b.tobytes()


def test_nudge_translates_the_icon_by_the_expected_amount():
    base = bbox_center(ink(render_key(icon="dot", color=DARK)))
    dn = 0.10
    shifted = bbox_center(ink(render_key(icon="dot", color=DARK, nudge_x=dn, nudge_y=dn)))
    assert abs((shifted[0] - base[0]) - dn * KEY_PX) <= 1.5
    assert abs((shifted[1] - base[1]) - dn * KEY_PX) <= 1.5


def test_nudge_keeps_icon_and_caption_registered():
    # the icon->caption spacing is a property of the group, invariant under nudge
    def spacing(**kw):
        img = render_key(icon="bulb", label="Lights", color=DARK, **kw)
        pts = ink(img)
        top = [p for p in pts if p[1] < 0.55 * KEY_PX]      # icon
        bot = [p for p in pts if p[1] > 0.62 * KEY_PX]      # caption
        return bbox_center(bot)[1] - bbox_center(top)[1]
    assert abs(spacing() - spacing(nudge_y=0.06)) <= 1.0


def test_nudge_moves_the_frame_with_the_content():
    # at rest the bottom-right corner is rounded (black); shifting the whole face
    # down-right moves the rounding off-canvas, filling that corner -> registered
    rest = render_key(icon="gear", color=DARK).load()[KEY_PX - 1, KEY_PX - 1]
    moved = render_key(icon="gear", color=DARK, nudge_x=0.12, nudge_y=0.12) \
        .load()[KEY_PX - 1, KEY_PX - 1]
    assert rest == (0, 0, 0)
    assert moved != (0, 0, 0)


# ---- calibration is uniform across rows (no per-row hack) -------------------
def test_calibration_is_a_single_uniform_offset():
    assert isinstance(DISPLAY_CAL, tuple) and len(DISPLAY_CAL) == 2


class _FakeDock:
    """Just enough of StreamDock for Runner.render_all, capturing per-position
    images so we can compare what each row would receive."""
    def __init__(self):
        self.layout = DEFAULT_LAYOUT
        self.profile = HOTSPOTEK_M18
        self.sent = {}

    def clear_all(self):
        self.sent.clear()

    def has_screen(self, pos):
        return self.layout.has_screen(pos)

    def set_position_image(self, pos, img):
        self.sent[pos] = img


def test_same_icon_renders_identically_on_every_row():
    # positions 0, 5, 10 are top/middle/bottom row; uniform calibration => same
    keys = [KeyConfig(position=p, icon="power", label="Go") for p in (0, 5, 10)]
    cfg = Config(pages=[Page(name="main", keys=keys)])
    dock = _FakeDock()
    Runner(cfg, verbose=False).render_all(dock)
    imgs = [dock.sent[p].tobytes() for p in (0, 5, 10)]
    assert imgs[0] == imgs[1] == imgs[2]


# ---- icon_image ------------------------------------------------------------
import logging  # noqa: E402

from PIL import Image  # noqa: E402

from streamdock.control import key_image  # noqa: E402


def _red_icon(tmp_path, size=128):
    p = tmp_path / "icons" / "app.png"
    p.parent.mkdir(exist_ok=True)
    Image.new("RGBA", (size, size), (255, 0, 0, 255)).save(p)
    return "icons/app.png"


def _is_red(p):
    return p[0] > 200 and p[1] < 60 and p[2] < 60


def _red_pixels(img):
    px = img.load()
    return [(x, y) for y in range(img.height) for x in range(img.width) if _is_red(px[x, y])]


def test_icon_image_draws_red_in_icon_area_and_keeps_label_area(tmp_path):
    rel = _red_icon(tmp_path)
    with_pic = key_image(KeyConfig(position=0, label="Hi", icon_image=rel), tmp_path, "slate", 128)
    ref = key_image(KeyConfig(position=0, label="Hi", icon="gear"), tmp_path, "slate", 128)
    red = _red_pixels(with_pic)
    assert len(red) > 500
    assert all(y < 128 * 0.52 for _, y in red)          # inside the icon area
    assert all(abs(x - 63.5) < 128 * 0.17 for x, _ in red)
    strip = (0, int(128 * 0.62), 128, 128)              # label + bar area
    assert with_pic.crop(strip).tobytes() == ref.crop(strip).tobytes()


def test_icon_image_respects_alpha(tmp_path):
    p = tmp_path / "half.png"
    im = Image.new("RGBA", (128, 128), (255, 0, 0, 0))
    im.paste((255, 0, 0, 255), (0, 0, 64, 128))         # left half opaque only
    im.save(p)
    img = key_image(KeyConfig(position=0, icon_image="half.png"), tmp_path, "slate", 128)
    xs = [x for x, _ in _red_pixels(img)]
    assert xs and max(xs) < 64 + 2


def test_missing_icon_image_renders_like_no_icon_and_logs(tmp_path, caplog):
    with caplog.at_level(logging.WARNING):
        got = key_image(KeyConfig(position=0, label="Hi", icon_image="icons/nope.png"),
                        tmp_path, "slate", 128)
    plain = key_image(KeyConfig(position=0, label="Hi"), tmp_path, "slate", 128)
    assert got.tobytes() == plain.tobytes()
    assert "icon_image" in caplog.text


def test_missing_icon_image_alone_is_blank(tmp_path):
    assert key_image(KeyConfig(position=0, icon_image="nope.png"), tmp_path, "slate", 128) is None


def test_image_wins_over_icon_image(tmp_path):
    rel = _red_icon(tmp_path)
    Image.new("RGB", (128, 128), (0, 0, 255)).save(tmp_path / "bg.png")
    img = key_image(KeyConfig(position=0, image="bg.png", icon_image=rel), tmp_path, "slate", 128)
    assert img.getpixel((64, 64)) == (0, 0, 255) and not _red_pixels(img)


def test_icon_image_fits_the_vector_icon_box(tmp_path):
    rel = _red_icon(tmp_path)
    for style, lone in (("slate", 0.44), ("neon", 0.50), ("vivid", 0.50)):
        img = key_image(KeyConfig(position=0, icon_image=rel), tmp_path, style, 128)
        cx, cy = bbox_center(_red_pixels(img))
        assert abs(cx - 63.5) < 1.5 and abs(cy - lone * 128) < 1.5, style


def test_slate_lone_icon_sits_at_0_44_with_accent_bar():
    img = render_key(icon="power", color=(60, 120, 200), style="slate", key_px=128)
    px = img.load()
    face = px[64, 5]                                    # theme-independent: diff from the face
    pts = [(x, y) for y in range(92) for x in range(20, 108)
           if sum(abs(a - b) for a, b in zip(px[x, y], face)) > 150]
    _, cy = bbox_center(pts)
    assert abs(cy - 0.44 * 128) < 2.5
    # accent bar below the icon, in the key's colour
    bar_y = int(128 * 0.775 + 128 * 0.0225)
    assert px[64, bar_y][2] > 150 and px[64, bar_y][0] < 140


def test_oversized_picture_is_refused_not_decoded(tmp_path, monkeypatch, caplog):
    import streamdock.control as c
    rel = _red_icon(tmp_path)
    Image.new("RGB", (64, 64), (0, 0, 255)).save(tmp_path / "bg.png")
    monkeypatch.setattr(c, "MAX_SET_IMAGE_PIXELS", 100)
    with caplog.at_level(logging.WARNING):
        assert key_image(KeyConfig(position=0, image="bg.png"), tmp_path, "slate", 128) is None
        plain = key_image(KeyConfig(position=0, label="Hi"), tmp_path, "slate", 128)
        got = key_image(KeyConfig(position=0, label="Hi", icon_image=rel), tmp_path, "slate", 128)
    assert got.tobytes() == plain.tobytes() and "too large" in caplog.text


def test_decompression_bomb_error_is_caught(tmp_path, monkeypatch):
    rel = _red_icon(tmp_path)
    monkeypatch.setattr(Image, "MAX_IMAGE_PIXELS", 100)     # > 2x -> DecompressionBombError
    assert key_image(KeyConfig(position=0, image=rel), tmp_path, "slate", 128) is None
    assert key_image(KeyConfig(position=0, icon_image=rel), tmp_path, "slate", 128) is None


def test_fifo_picture_is_skipped_without_blocking(tmp_path):
    import os
    os.mkfifo(tmp_path / "pipe.png")
    assert key_image(KeyConfig(position=0, image="pipe.png"), tmp_path, "slate", 128) is None
    assert key_image(KeyConfig(position=0, icon_image="pipe.png"), tmp_path, "slate", 128) is None


def test_wide_icon_image_keeps_aspect_ratio(tmp_path):
    Image.new("RGBA", (200, 100), (255, 0, 0, 255)).save(tmp_path / "w.png")
    img = key_image(KeyConfig(position=0, icon_image="w.png"), tmp_path, "slate", 128)
    pts = _red_pixels(img)
    w = max(x for x, _ in pts) - min(x for x, _ in pts) + 1
    h = max(y for _, y in pts) - min(y for _, y in pts) + 1
    assert abs(w / h - 2) < 0.15
    assert abs(bbox_center(pts)[0] - 63.5) < 1.5
