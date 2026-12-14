"""Key image rendering: gradient backgrounds, real typography, and a set of
clean vector icons drawn at 4x supersampling for smooth antialiased edges.

The public entry point is ``render_key(...)``. Icons are drawn by name; call
``icon_names()`` for the list. Everything is self-contained (no image assets).
"""
from __future__ import annotations

import functools
import math

from PIL import Image, ImageDraw, ImageFont, ImageOps

from .profile import DEFAULT_PROFILE

SS = 4                     # supersample factor
KEY_PX = DEFAULT_PROFILE.key_px
S = KEY_PX * SS            # normalized working canvas size
CENTER = (S - 1) / 2       # geometric center in pixel coordinates
DEFAULT_BG = (46, 49, 57)
LIGHT_FG = (238, 240, 245)
DARK_FG = (28, 30, 36)

# ---------------------------------------------------------------- styles ------
# Keys are only 64px square, so "minimal" cannot mean thin: hairlines and small
# type vanish in the downsample. These styles strip the saturated tile instead
# and spend the contrast budget on one bold element per key.
#
#   vivid  - saturated gradient tile, bold centered word   (original)
#   slate  - near-black face, white content, accent bar underneath
#   neon   - near-black face, content tinted with the accent, no bar
STYLES = ("vivid", "slate", "neon")
DEFAULT_STYLE = "slate"

INK = (240, 242, 248)


def _theme_face():
    """(top, bottom, ink) for the key face, taken from the Omarchy theme.

    The gradient runs lighter_background -> dark_background so each key reads
    as a raised cap against the dock, and the ink is the theme foreground --
    which is what makes the panel look like part of the desktop rather than a
    generic black box. Falls back to the built-in dark tones if the theme is
    unreadable.
    """
    from ._color import parse_color
    from .theme import is_dark, palette
    pal = palette()

    def pick(*names, default):
        for n in names:
            v = pal.get(n)
            if v:
                try:
                    return parse_color(v)
                except ValueError:
                    continue
        return default

    ink = pick("foreground", "bright_foreground", default=INK)
    if is_dark():
        top = pick("lighter_background", "background", default=(38, 41, 49))
        bot = pick("dark_background", "darker_background", default=(20, 22, 27))
    else:
        # On a light theme the cap should still be the lighter surface, so
        # invert which end of the ramp leads.
        top = pick("background", "lighter_background", default=(245, 245, 247))
        bot = pick("lighter_background", "background", default=(225, 226, 230))
    return top, bot, ink


def _accent_ink(rgb, min_luma=168):
    """Lift a tile-weight color until it reads as ink on a near-black face.

    The configured colors were picked as background fills, so several of them
    (navy #1b4f72, olive #7d6608) are far too dark to draw *with*. Scale toward
    the target luminance, preserving hue by keeping channel ratios -- but once
    the strongest channel would clip, blend toward white instead, because
    clipping one channel is what turns a scaled-up red into orange.
    """
    if not rgb:
        return INK
    lum = _luma(rgb)
    if lum >= min_luma:
        return tuple(_c(v) for v in rgb)
    if lum < 1:
        return INK
    f = min_luma / lum
    if max(rgb) * f <= 255:
        return tuple(_c(v * f) for v in rgb)
    t = (min_luma - lum) / max(1.0, 255.0 - lum)
    return tuple(_c(v + (255 - v) * t) for v in rgb)


def _accent_for(rgb, dark_face, min_luma=168, max_luma=118):
    """Accent adjusted for the face it sits on: lifted on dark, deepened on light."""
    if dark_face:
        return _accent_ink(rgb, min_luma)
    if not rgb:
        return DARK_FG
    lum = _luma(rgb)
    if lum <= max_luma:
        return tuple(_c(v) for v in rgb)
    return tuple(_c(v * (max_luma / lum)) for v in rgb)


def _tracked_w(font, text, track):
    if not text:
        return 0.0
    return sum(font.getlength(ch) for ch in text) + track * (len(text) - 1)


def _draw_tracked(d, text, font, cx, cy, fill, track):
    """Draw letter-spaced text centered on (cx, cy).

    PIL has no tracking, so step per character by the font's advance width.
    Vertical centering uses the whole string's ink box rather than per-glyph
    boxes, so 'Term' and 'Shot' sit on the same baseline despite differing
    ascenders/descenders.
    """
    b = d.textbbox((0, 0), text, font=font)
    x = cx - _tracked_w(font, text, track) / 2
    y = cy - (b[1] + b[3]) / 2
    for ch in text:
        d.text((x, y), ch, font=font, fill=fill)
        x += font.getlength(ch) + track

_FONTS = [
    "/System/Library/Fonts/HelveticaNeue.ttc",
    "/System/Library/Fonts/SFNS.ttf",
    "/System/Library/Fonts/SFNSDisplay.ttf",
    "/System/Library/Fonts/Supplemental/Arial.ttf",
    "/Library/Fonts/Arial.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
]


@functools.lru_cache(maxsize=64)   # fc-match costs a process per miss
def _font(px: int):
    for p in _FONTS:
        try:
            return ImageFont.truetype(p, px)
        except Exception:
            continue
    # The list above is macOS paths plus one Debian path, so on other distros
    # every entry misses and the fallback is load_default() -- a tiny fixed
    # bitmap face that renders as an unreadable speck at key size. Ask
    # fontconfig for a real bold sans before giving up.
    try:
        import subprocess
        found = subprocess.run(["fc-match", "-f", "%{file}", "sans:bold"],
                               capture_output=True, text=True,
                               timeout=3).stdout.strip()
        if found:
            return ImageFont.truetype(found, px)
    except Exception:
        pass
    return ImageFont.load_default()


def _c(v):
    return 0 if v < 0 else 255 if v > 255 else int(v)


def _shade(rgb, f):
    return tuple(_c(x * f) for x in rgb)


def _luma(rgb):
    return 0.299 * rgb[0] + 0.587 * rgb[1] + 0.114 * rgb[2]


def _auto_fg(bg):
    return DARK_FG if _luma(bg) > 140 else LIGHT_FG


def _vgrad(w, h, top, bot):
    strip = Image.new("RGB", (1, h))
    px = strip.load()
    for y in range(h):
        t = y / (h - 1) if h > 1 else 0
        px[0, y] = tuple(_c(top[i] + (bot[i] - top[i]) * t) for i in range(3))
    return strip.resize((w, h))


def _rounded_mask(size, radius, offset=(0, 0)):
    m = Image.new("L", size, 0)
    ox, oy = offset
    ImageDraw.Draw(m).rounded_rectangle(
        [ox, oy, size[0] - 1 + ox, size[1] - 1 + oy], radius=radius, fill=255)
    return m


def _stroke(d, pts, col, lw):
    """Polyline with round joins/caps (PIL lines are butt-capped)."""
    d.line(pts, fill=col, width=lw, joint="curve")
    r = lw / 2
    for x, y in (pts[0], pts[-1]):
        d.ellipse([x - r, y - r, x + r, y + r], fill=col)


# ---------------------------------------------------------------- icons -------
# each icon: fn(d, cx, cy, r, col, lw, level)  drawing within radius r of (cx,cy)

def _i_power(d, cx, cy, r, col, lw, level):
    d.arc([cx - r, cy - r, cx + r, cy + r], -55, 235, fill=col, width=lw)
    _stroke(d, [(cx, cy - r * 1.15), (cx, cy - r * 0.05)], col, lw)


def _i_sun(d, cx, cy, r, col, lw, level):
    rr = r * 0.5
    d.ellipse([cx - rr, cy - rr, cx + rr, cy + rr], outline=col, width=lw)
    for i in range(8):
        a = math.radians(i * 45)
        i0, i1 = r * 0.72, r * 1.08
        _stroke(d, [(cx + i0 * math.cos(a), cy + i0 * math.sin(a)),
                    (cx + i1 * math.cos(a), cy + i1 * math.sin(a))], col, int(lw * 0.85))


def _i_moon(d, cx, cy, r, col, lw, level):
    layer = Image.new("L", (S, S), 0)
    ld = ImageDraw.Draw(layer)
    ld.ellipse([cx - r, cy - r, cx + r, cy + r], fill=255)
    ld.ellipse([cx - r * 0.35, cy - r * 1.15, cx + r * 1.3, cy + r * 0.85], fill=0)
    d.bitmap((0, 0), layer, fill=col)


def _i_bulb(d, cx, cy, r, col, lw, level):
    rr = r * 0.72
    d.arc([cx - rr, cy - rr - r * 0.15, cx + rr, cy + rr - r * 0.15], 20, 160,
          fill=col, width=lw)
    d.ellipse([cx - rr, cy - rr - r * 0.15, cx + rr, cy + rr - r * 0.15],
              outline=col, width=lw)
    y0 = cy + rr - r * 0.15
    _stroke(d, [(cx - r * 0.34, y0 + r * 0.06), (cx + r * 0.34, y0 + r * 0.06)], col, lw)
    _stroke(d, [(cx - r * 0.24, y0 + r * 0.32), (cx + r * 0.24, y0 + r * 0.32)], col, lw)


def _i_monitor(d, cx, cy, r, col, lw, level):
    w, h = r * 2.05, r * 1.45
    d.rounded_rectangle([cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2 - r * 0.2],
                        radius=r * 0.16, outline=col, width=lw)
    _stroke(d, [(cx, cy + h / 2 - r * 0.2), (cx, cy + h / 2 + r * 0.12)], col, lw)
    _stroke(d, [(cx - r * 0.5, cy + h / 2 + r * 0.18),
                (cx + r * 0.5, cy + h / 2 + r * 0.18)], col, lw)


def _i_droplet(d, cx, cy, r, col, lw, level):
    # filled teardrop — reads as a color swatch
    br = r * 0.62
    bcy = cy + r * 0.28
    d.ellipse([cx - br, bcy - br, cx + br, bcy + br], fill=col)
    d.polygon([(cx, cy - r * 0.95), (cx - br * 0.92, bcy), (cx + br * 0.92, bcy)], fill=col)


def _i_meter(d, cx, cy, r, col, lw, level):
    # progress bar: faint full-width track + solid proportional fill
    w, h = r * 2.3, r * 0.9
    x0, y0 = cx - w / 2, cy - h / 2
    rad = h / 2
    track = (col[0], col[1], col[2], 66)
    d.rounded_rectangle([x0, y0, x0 + w, y0 + h], radius=rad, fill=track)
    lv = 0.5 if level is None else max(0.0, min(1.0, level))
    fw = max(h, w * lv)     # at least one rounded end so it renders
    d.rounded_rectangle([x0, y0, x0 + fw, y0 + h], radius=rad, fill=col)


def _i_contrast(d, cx, cy, r, col, lw, level):
    d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=col, width=lw)
    d.pieslice([cx - r, cy - r, cx + r, cy + r], -90, 90, fill=col)


def _i_refresh(d, cx, cy, r, col, lw, level):
    d.arc([cx - r, cy - r, cx + r, cy + r], 30, 300, fill=col, width=lw)
    a = math.radians(30)
    tx, ty = cx + r * math.cos(a), cy + r * math.sin(a)
    s = r * 0.42
    d.polygon([(tx + s, ty), (tx - s * 0.2, ty - s * 0.9), (tx - s * 0.2, ty + s * 0.9)],
              fill=col)


def _i_plus(d, cx, cy, r, col, lw, level):
    _stroke(d, [(cx - r * 0.8, cy), (cx + r * 0.8, cy)], col, lw)
    _stroke(d, [(cx, cy - r * 0.8), (cx, cy + r * 0.8)], col, lw)


def _i_minus(d, cx, cy, r, col, lw, level):
    _stroke(d, [(cx - r * 0.8, cy), (cx + r * 0.8, cy)], col, lw)


def _i_play(d, cx, cy, r, col, lw, level):
    d.polygon([(cx - r * 0.6, cy - r * 0.85), (cx - r * 0.6, cy + r * 0.85),
               (cx + r * 0.85, cy)], fill=col)


def _i_lock(d, cx, cy, r, col, lw, level):
    bw, bh = r * 1.5, r * 1.15
    top = cy - r * 0.1
    d.rounded_rectangle([cx - bw / 2, top, cx + bw / 2, top + bh],
                        radius=r * 0.2, outline=col, width=lw)
    sr = r * 0.46
    ay = cy - r * 0.52          # center of the shackle arc
    d.arc([cx - sr, ay - sr, cx + sr, ay + sr], 180, 360, fill=col, width=lw)
    # A 180-360 arc ends on its own horizontal diameter, which sits well above
    # the case; without these legs the shackle floats and the glyph reads as an
    # *open* padlock -- the opposite of what a lock key should say.
    for sx in (-sr, sr):
        _stroke(d, [(cx + sx, ay), (cx + sx, top)], col, lw)


def _i_gear(d, cx, cy, r, col, lw, level):
    teeth = 8
    outer, inner = r, r * 0.78
    pts = []
    for i in range(teeth * 2):
        a = math.pi * i / teeth
        rad = outer if i % 2 == 0 else inner
        pts.append((cx + rad * math.cos(a), cy + rad * math.sin(a)))
    d.polygon(pts, outline=col, width=lw)
    hr = r * 0.34
    d.ellipse([cx - hr, cy - hr, cx + hr, cy + hr], outline=col, width=lw)


def _i_dot(d, cx, cy, r, col, lw, level):
    d.ellipse([cx - r * 0.5, cy - r * 0.5, cx + r * 0.5, cy + r * 0.5], fill=col)


# --- app / action glyphs -------------------------------------------------
# Drawn in the same monoline language as the set above so a key that used to
# carry a word ("Term", "Files") can drop to an icon without looking borrowed.

def _i_terminal(d, cx, cy, r, col, lw, level):
    _stroke(d, [(cx - r * 0.78, cy - r * 0.5), (cx - r * 0.18, cy + r * 0.02),
                (cx - r * 0.78, cy + r * 0.54)], col, lw)
    _stroke(d, [(cx + r * 0.08, cy + r * 0.54), (cx + r * 0.8, cy + r * 0.54)], col, lw)


def _i_globe(d, cx, cy, r, col, lw, level):
    d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=col, width=lw)
    # inset so the round caps do not poke through the rim
    _stroke(d, [(cx - r * 0.94, cy), (cx + r * 0.94, cy)], col, lw)
    d.ellipse([cx - r * 0.47, cy - r, cx + r * 0.47, cy + r], outline=col, width=lw)


def _i_folder(d, cx, cy, r, col, lw, level):
    w, h = r * 1.9, r * 1.32
    x0, ytab = cx - w / 2, cy - h / 2
    ybody = ytab + r * 0.3
    _stroke(d, [(x0, ybody), (x0, ytab), (x0 + w * 0.38, ytab),
                (x0 + w * 0.5, ybody)], col, lw)
    d.rounded_rectangle([x0, ybody, x0 + w, cy + h / 2], radius=r * 0.2,
                        outline=col, width=lw)


def _i_next(d, cx, cy, r, col, lw, level):
    t = r * 0.72
    d.polygon([(cx - r * 0.85, cy - t), (cx - r * 0.85, cy + t), (cx + r * 0.22, cy)],
              fill=col)
    _stroke(d, [(cx + r * 0.52, cy - t), (cx + r * 0.52, cy + t)], col, lw)


def _i_prev(d, cx, cy, r, col, lw, level):
    t = r * 0.72
    d.polygon([(cx + r * 0.85, cy - t), (cx + r * 0.85, cy + t), (cx - r * 0.22, cy)],
              fill=col)
    _stroke(d, [(cx - r * 0.52, cy - t), (cx - r * 0.52, cy + t)], col, lw)


def _i_pause(d, cx, cy, r, col, lw, level):
    t, bw = r * 0.78, r * 0.26
    for sx in (-r * 0.42, r * 0.42):
        d.rounded_rectangle([cx + sx - bw / 2, cy - t, cx + sx + bw / 2, cy + t],
                            radius=bw * 0.35, fill=col)


def _speaker(d, cx, cy, r, col):
    """Shared speaker body: a cone that leaves room for waves or a cross."""
    d.polygon([(cx - r * 0.88, cy - r * 0.3), (cx - r * 0.46, cy - r * 0.3),
               (cx - r * 0.02, cy - r * 0.78), (cx - r * 0.02, cy + r * 0.78),
               (cx - r * 0.46, cy + r * 0.3), (cx - r * 0.88, cy + r * 0.3)], fill=col)


def _i_mute(d, cx, cy, r, col, lw, level):
    _speaker(d, cx, cy, r, col)
    s, ax = r * 0.3, cx + r * 0.52
    _stroke(d, [(ax - s, cy - s), (ax + s, cy + s)], col, lw)
    _stroke(d, [(ax - s, cy + s), (ax + s, cy - s)], col, lw)


def _i_volume(d, cx, cy, r, col, lw, level):
    _speaker(d, cx, cy, r, col)
    for i, rr in enumerate((r * 0.46, r * 0.82)):
        d.arc([cx + r * 0.1 - rr, cy - rr, cx + r * 0.1 + rr, cy + rr],
              -55, 55, fill=col, width=max(1, int(lw * (0.95 - i * 0.12))))


def _i_camera(d, cx, cy, r, col, lw, level):
    w, h = r * 1.95, r * 1.36
    top = cy - h / 2 + r * 0.14
    d.rounded_rectangle([cx - w / 2, top, cx + w / 2, cy + h / 2 + r * 0.14],
                        radius=r * 0.26, outline=col, width=lw)
    _stroke(d, [(cx - r * 0.36, top), (cx - r * 0.24, top - r * 0.26),
                (cx + r * 0.24, top - r * 0.26), (cx + r * 0.36, top)], col, lw)
    rr = r * 0.4
    d.ellipse([cx - rr, cy + r * 0.16 - rr, cx + rr, cy + r * 0.16 + rr],
              outline=col, width=lw)


def _i_crop(d, cx, cy, r, col, lw, level):
    a, t = r * 0.92, r * 0.5
    for sx in (-1, 1):
        for sy in (-1, 1):
            x, y = cx + a * sx, cy + a * sy
            _stroke(d, [(x - t * sx, y), (x, y), (x, y - t * sy)], col, lw)


def _i_bell(d, cx, cy, r, col, lw, level):
    w = r * 1.34
    top, bot = cy - r * 0.82, cy + r * 0.42
    # dome: a 180-360 arc ends on its own horizontal diameter, so the straight
    # sides pick up exactly there and the outline stays continuous
    d.arc([cx - w / 2, top, cx + w / 2, top + w], 180, 360, fill=col, width=lw)
    for sx in (-w / 2, w / 2):
        _stroke(d, [(cx + sx, top + w / 2), (cx + sx, bot)], col, lw)
    _stroke(d, [(cx - r * 0.95, bot), (cx + r * 0.95, bot)], col, lw)
    d.ellipse([cx - r * 0.17, bot + r * 0.1, cx + r * 0.17, bot + r * 0.44], fill=col)


def _i_record(d, cx, cy, r, col, lw, level):
    rr = r * 0.62
    d.ellipse([cx - rr, cy - rr, cx + rr, cy + rr], fill=col)


def _i_menu(d, cx, cy, r, col, lw, level):
    for dy in (-r * 0.58, 0.0, r * 0.58):
        _stroke(d, [(cx - r * 0.82, cy + dy), (cx + r * 0.82, cy + dy)], col, lw)


def _i_mic(d, cx, cy, r, col, lw, level):
    w, top, bot = r * 0.62, cy - r * 0.95, cy + r * 0.2
    d.rounded_rectangle([cx - w / 2, top, cx + w / 2, bot], radius=w / 2, fill=col)
    cr = r * 0.62                       # the holder: a U under the capsule
    d.arc([cx - cr, cy - r * 0.62, cx + cr, cy + r * 0.62], 0, 180, fill=col, width=lw)
    _stroke(d, [(cx, cy + r * 0.62), (cx, cy + r * 0.92)], col, lw)
    _stroke(d, [(cx - r * 0.38, cy + r * 0.92), (cx + r * 0.38, cy + r * 0.92)], col, lw)


def _i_stop(d, cx, cy, r, col, lw, level):
    s = r * 0.72
    d.rounded_rectangle([cx - s, cy - s, cx + s, cy + s], radius=s * 0.22, fill=col)


ICONS = {
    "power": _i_power, "sun": _i_sun, "moon": _i_moon, "bulb": _i_bulb,
    "monitor": _i_monitor, "droplet": _i_droplet, "meter": _i_meter,
    "brightness": _i_meter, "contrast": _i_contrast, "refresh": _i_refresh,
    "cycle": _i_refresh, "plus": _i_plus, "minus": _i_minus, "play": _i_play,
    "lock": _i_lock, "gear": _i_gear, "dot": _i_dot,
    "terminal": _i_terminal, "globe": _i_globe, "folder": _i_folder,
    "next": _i_next, "prev": _i_prev, "pause": _i_pause, "mute": _i_mute,
    "volume": _i_volume, "camera": _i_camera, "crop": _i_crop, "menu": _i_menu,
    "bell": _i_bell, "record": _i_record, "mic": _i_mic, "stop": _i_stop,
}


def icon_names():
    return sorted(ICONS)


def _draw_icon(img, name, cx, cy, r, fg, lw, level):
    """Draw an icon with its ink bounding box centered on (cx, cy).

    The glyph functions are authored with assorted internal offsets (e.g. the
    bulb's glass sits above its anchor, the lock's body below), so drawing them
    raw leaves each icon optically off-center by a different amount. Rendering
    to a scratch layer, measuring the ink extents, and re-anchoring by the
    bbox center makes every icon sit centered on the same (cx, cy) — the key to
    icon+caption groups that line up across keys.
    """
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    ICONS[name](ImageDraw.Draw(layer, "RGBA"), cx, cy, r, fg, lw, level)
    bb = layer.getbbox()
    if bb:
        # Pillow bbox right/bottom edges are exclusive, so the final ink pixel
        # is at edge - 1.  Use pixel centers throughout to avoid a half-pixel
        # bias on an even-sized key face.
        dx = int(round(cx - (bb[0] + bb[2] - 1) / 2))
        dy = int(round(cy - (bb[1] + bb[3] - 1) / 2))
        if dx or dy:
            centered = Image.new("RGBA", img.size, (0, 0, 0, 0))
            centered.paste(layer, (dx, dy))
            layer = centered
    img.paste(layer, (0, 0), layer)


# ---------------------------------------------------------------- label -------
def _draw_label(d, text, fg, has_icon, ox=0.0, oy=0.0):
    if has_icon:
        # small caption, kept inside the safe area (physical keys crop the edges)
        size = int(S * 0.145)
        f = _font(size)
        b = d.textbbox((0, 0), text, font=f)
        while b[2] - b[0] > S * 0.66 and size > 10:
            size -= 2
            f = _font(size)
            b = d.textbbox((0, 0), text, font=f)
        w, h = b[2] - b[0], b[3] - b[1]
        d.text((CENTER + ox - w / 2 - b[0], S * 0.76 + oy - h / 2 - b[1]), text, font=f, fill=fg)
    else:
        size = int(S * 0.30)
        f = _font(size)
        b = d.textbbox((0, 0), text, font=f)
        # The bezel hides the outer edge of each key, so text laid out to
        # 82% of the image width gets its first and last letters cropped on
        # hardware. Fit to a narrower safe area, and step down finely so a
        # word that only just overflows does not drop a whole size band.
        while b[2] - b[0] > S * 0.66 and size > 12:
            size -= 2
            f = _font(size)
            b = d.textbbox((0, 0), text, font=f)
        w, h = b[2] - b[0], b[3] - b[1]
        d.text((CENTER + ox - w / 2 - b[0], CENTER + oy - h / 2 - b[1]), text, font=f, fill=fg)


def _draw_label_min(d, text, fg, has_icon, cy, ox=0.0, cap=0.64):
    """Uppercase, letter-spaced label for the minimal styles.

    Caps + tracking is what makes a four-letter word read as a deliberate
    label rather than a cramped one at this size, and caps also removes
    descenders so the optical center matches the geometric one.
    """
    text = str(text).upper()
    size = int(S * (0.15 if has_icon else 0.26))
    track = S * 0.022
    f = _font(size)
    # Same safe-area rule as the vivid style: the bezel crops the outer edge,
    # so fit to 64% of the face, stepping finely to avoid dropping a whole band.
    while _tracked_w(f, text, track) > S * cap and size > 10:
        size -= 2
        f = _font(size)
    _draw_tracked(d, text, f, CENTER + ox, cy, fg, track)


def _paste_icon_image(img, pic, cx, cy, r):
    """Alpha-composite ``pic`` onto ``img`` in the square a vector icon of
    radius ``r`` would occupy, centred on (cx, cy)."""
    side = max(1, int(round(2 * r)))
    pic = ImageOps.contain(pic.convert("RGBA"), (side, side), Image.LANCZOS)
    img.paste(pic, (int(round(cx - pic.width / 2)), int(round(cy - pic.height / 2))), pic)


def _minimal_face(base, ox, oy, style):
    """The empty slate/neon face: (img, draw, content ink, accent, has_bar)."""
    face_top, face_bot, ink = _theme_face()
    img = _vgrad(S, S, face_top, face_bot).convert("RGB")
    d = ImageDraw.Draw(img, "RGBA")

    # On a light theme the accent must go darker, not brighter, to stay legible.
    from .theme import is_dark
    dark = is_dark()
    accent = _accent_for(base, dark)
    bar = style == "slate"
    content = ink if bar else accent

    # Soft top edge: catches the light like a physical keycap without adding a
    # visible outline. Drawn inside the corner radius so it never clips.
    sheen = (255, 255, 255, 20) if dark else (0, 0, 0, 24)
    d.rounded_rectangle([S * 0.04 + ox, S * 0.04 + oy, S * 0.96 + ox, S * 0.96 + oy],
                        radius=S * 0.13, outline=sheen,
                        width=max(1, int(S * 0.008)))
    return img, d, content, accent, bar


def _vivid_face(base, ox, oy):
    """The empty vivid face (gradient tile with a faint inset border)."""
    img = _vgrad(S, S, _shade(base, 1.30), _shade(base, 0.66)).convert("RGB")
    d = ImageDraw.Draw(img, "RGBA")

    # faint inset border for depth (shifts with the content so the whole face
    # stays registered under the panel's crop)
    sheen = (255, 255, 255, 30) if _luma(base) <= 140 else (0, 0, 0, 30)
    d.rounded_rectangle([S * 0.05 + ox, S * 0.05 + oy, S * 0.95 + ox, S * 0.95 + oy],
                        radius=S * 0.12, outline=sheen, width=max(1, int(S * 0.006)))
    return img, d


def _finish(img, key_px, nudge_x, nudge_y):
    """Downsample the working canvas to the key and round its corners."""
    key_px = int(key_px)
    img = img.resize((key_px, key_px), Image.LANCZOS)
    out = Image.new("RGB", (key_px, key_px), (0, 0, 0))
    off = (int(round(nudge_x * key_px)), int(round(nudge_y * key_px)))
    out.paste(img, (0, 0), _rounded_mask((key_px, key_px), int(key_px * 0.16), off))
    return out


# ---------------------------------------------------------------- live faces ----
# Building blocks for live screens (see live.py): the same faces, type and
# accent as render_key, with room for a value that changes.

def live_face(color, style, nudge_x, nudge_y):
    """An empty face in ``style``: (img, draw, ink, accent, slate_bar, line_width)."""
    base = tuple(color) if color else DEFAULT_BG
    ox, oy = nudge_x * S, nudge_y * S
    if style in ("slate", "neon"):
        img, d, content, accent, bar = _minimal_face(base, ox, oy, style)
        return img, d, content, accent, bar, max(2, int(S * 0.052))
    fg = _auto_fg(base)
    img, d = _vivid_face(base, ox, oy)
    return img, d, fg, fg, False, max(2, int(S * 0.048))


def _fit_text(d, text, frac, cap, upper):
    """(font, text) for one line at ``frac`` of the face, shrunk to fit ``cap``
    of its width (never below 70 % of the size), then cut with an ellipsis."""
    text = str(text).upper() if upper else str(text)
    size = max(10, int(S * frac))
    floor = max(10, int(size * 0.7))

    def width(f, t):
        return _tracked_w(f, t, getattr(f, "size", size) * 0.15 if upper else 0.0)
    f = _font(size)
    while width(f, text) > S * cap and size > floor:
        size -= 2
        f = _font(size)
    if width(f, text) > S * cap:
        while len(text) > 1 and width(f, text.rstrip() + "…") > S * cap:
            text = text[:-1]
        text = text.rstrip() + "…"
    return f, text


def _live_text(d, text, frac, cx, cy, fill, *, upper, cap=0.66):
    """One centred line of live text (caps and letter-spaced when ``upper``)."""
    f, shown = _fit_text(d, text, frac, cap, upper)
    track = getattr(f, "size", S * frac) * 0.15 if upper else 0.0
    _draw_tracked(d, shown, f, cx, cy, fill, track)


def _level_bar(d, col, level, cx, cy, width=0.5):
    """A faint track with a solid fill for ``level`` (0..1); track only for None."""
    w, h = S * width, S * 0.045
    x0, y0 = cx - w / 2, cy - h / 2
    d.rounded_rectangle([x0, y0, x0 + w, y0 + h], radius=h / 2, fill=(*col[:3], 70))
    if level is not None:
        fw = max(h, w * max(0.0, min(1.0, level)))
        d.rounded_rectangle([x0, y0, x0 + fw, y0 + h], radius=h / 2, fill=col)


def _slate_bar(d, accent, ox, oy):
    """The accent bar under a slate face. Kept inside the same safe area as the
    type: the bezel crops the outer edge of the face, and a bar flush to the
    bottom loses its bottom half."""
    bw, bh = S * 0.28, S * 0.045
    by = S * 0.775 + oy
    d.rounded_rectangle([CENTER + ox - bw / 2, by, CENTER + ox + bw / 2, by + bh],
                        radius=bh / 2, fill=accent)


def _render_minimal(base, label, icon, level, ox, oy, style, icon_image=None):
    """Near-black face with a single high-contrast element.

    ``slate`` keeps content white and carries the key's color as a bar beneath
    it; ``neon`` drops the bar and tints the content instead. Both read as one
    cohesive panel because the face color no longer varies per key.
    """
    img, d, content, accent, bar = _minimal_face(base, ox, oy, style)
    has_icon = bool(icon_image is not None or (icon and icon in ICONS))
    lw = max(2, int(S * 0.052))

    def put_icon(cy, r):
        if icon_image is not None:
            _paste_icon_image(img, icon_image, CENTER + ox, cy, r)
        else:
            _draw_icon(img, icon, CENTER + ox, cy, r, content, lw, level)

    if has_icon and label:
        put_icon(S * 0.35 + oy, S * 0.155)
        _draw_label_min(d, label, content, True, S * 0.70 + oy, ox=ox)
    elif has_icon:
        put_icon((S * 0.44 if bar else S * 0.50) + oy, S * 0.215)
    elif label is not None:
        cy = (S * 0.43 if bar else S * 0.50) + oy
        _draw_label_min(d, label, content, False, cy, ox=ox)

    if bar:
        _slate_bar(d, accent, ox, oy)
    return img


def render_key(label=None, icon=None, color=None, fg=None, level=None,
               nudge_y=0.0, nudge_x=0.0, key_px=KEY_PX, style=DEFAULT_STYLE,
               icon_image=None):
    """Render a professional-looking key face.

    label   : text (centered, or a caption under the icon)
    icon    : icon name (see icon_names())
    color   : base background color (r,g,b); a subtle gradient is derived from it
    fg      : foreground; auto-picked for contrast if omitted
    level   : 0..1 fill for the 'brightness'/'meter'/'contrast' icons
    icon_image : PIL image drawn in the icon's place, at the vector icon's
              size, alpha respected (wins over ``icon``)
    style   : one of STYLES -- 'vivid' colors the whole tile, 'slate'/'neon'
              use a near-black face and treat ``color`` as an accent only
    nudge_x : shift the whole face right by this fraction of the key width
    nudge_y : shift the whole face down by this fraction of the key height

    ``nudge_x`` / ``nudge_y`` calibrate for a physical panel that crops an edge:
    the inset border, icon, caption and corner-rounding all shift together, so
    the content stays registered with its frame (the background gradient fills
    the whole face and needs no shift). Leave at 0 when the render size matches
    the panel's native resolution.
    """
    base = tuple(color) if color else DEFAULT_BG
    ox, oy = nudge_x * S, nudge_y * S

    if style in ("slate", "neon"):
        img = _render_minimal(base, label, icon, level, ox, oy, style, icon_image)
        return _finish(img, key_px, nudge_x, nudge_y)

    fg = tuple(fg) if fg else _auto_fg(base)
    img, d = _vivid_face(base, ox, oy)

    lw = max(2, int(S * 0.048))
    has_icon = bool(icon_image is not None or (icon and icon in ICONS))
    if has_icon:
        cy = (S * 0.39 if label else S * 0.5) + oy
        # A lone glyph was drawn much larger than one paired with a
        # caption, which overwhelms a physically small key. Keep the
        # icon-only case only slightly bigger than the captioned one.
        r = S * (0.15 if label else 0.17)
        if icon_image is not None:
            _paste_icon_image(img, icon_image, CENTER + ox, cy, r)
        else:
            _draw_icon(img, icon, CENTER + ox, cy, r, fg, lw, level)
    if label:
        _draw_label(d, label, fg, has_icon=has_icon, ox=ox, oy=oy)
    return _finish(img, key_px, nudge_x, nudge_y)


DIM_FACTOR = 0.4    # a toggle key whose feature is off is drawn at this brightness
RING_PX = 3         # a toggle key with toggle_dim: false shows "on" with this ring


def ring(image: Image.Image, color) -> Image.Image:
    """A copy of ``image`` with a RING_PX border in ``color`` (a toggle key
    with ``toggle_dim: false`` whose feature is on). Alpha is kept."""
    out = image.copy()
    d = ImageDraw.Draw(out)
    w, h = out.size
    fill = tuple(color) + ((255,) if out.mode == "RGBA" else ())
    d.rectangle([0, 0, w - 1, h - 1], outline=fill, width=RING_PX)
    return out


def dim(image: Image.Image) -> Image.Image:
    """The same picture darkened to DIM_FACTOR of its brightness (a toggle key
    whose feature is off). The same for every style; alpha is kept."""
    lut = [int(v * DIM_FACTOR + 0.5) for v in range(256)]
    if image.mode in ("RGB", "L"):
        return image.point(lut * len(image.getbands()))
    rgba = image.convert("RGBA")
    out = rgba.convert("RGB").point(lut * 3)
    out.putalpha(rgba.getchannel("A"))
    return out


# ---------------------------------------------------------------- text tiles ----
# The answer page (control.py) shows one picture across several keys: a
# header, the question, a status line. Every key is a cell of its own and a
# word never crosses the gap between two keys: a line of text runs across a
# row of keys cell by cell, each cell holding whole words, and the lines of a
# key row stay inside that row.

_TILE_SS = 2                         # supersampling of the text layer
_TILE_HMARGIN = 0.10                 # of a key, kept clear at each side of a cell
_TILE_VMARGIN = 0.10                 # ... and at its top and bottom
_TILE_LEADING = 1.22                 # line height, of the text size
# text sizes tried, of a key, largest first: the largest the text fits in
_TILE_SIZES = (0.40, 0.36, 0.32, 0.29, 0.26, 0.23, 0.21, 0.19, 0.17, 0.15)


def _ellipsis(text: str, font, width: float) -> str:
    """``text`` ending in an ellipsis, cut to fit ``width``."""
    text = text.rstrip()
    while text and font.getlength(text + "\u2026") > width:
        text = text[:-1].rstrip()
    return text + "\u2026"


_BREAK_AFTER = "=/-_.,:;"             # a word too long for a key is cut after one of these


def _pieces(word: str, font, width: float) -> "list[str]":
    """``word`` cut into pieces no wider than ``width`` (itself if it fits):
    after a ``=/-_.,:;`` when one is in reach, else anywhere with a hyphen."""
    out = []
    while font.getlength(word) > width and len(word) > 1:
        cut = len(word) - 1
        while cut > 1 and font.getlength(word[:cut]) > width:
            cut -= 1
        soft = max((i + 1 for i, ch in enumerate(word[:cut]) if ch in _BREAK_AFTER
                    and 0 < i + 1 < len(word)), default=0)
        if soft:
            out.append(word[:soft])
            word = word[soft:]
            continue
        while cut > 1 and font.getlength(word[:cut] + "-") > width:
            cut -= 1
        out.append(word[:cut] + "-")
        word = word[cut:]
    return out + [word]


def _flow(paragraphs, font, cell_w: float, cells, lines: int, row_lines: int = 0):
    """Lay ``paragraphs`` ((text, colour) each, every one on a new line) out
    in cells: ``cells(line)`` keys on each of ``lines`` lines; with
    ``row_lines`` (lines per key row) each paragraph starts a new key row.
    Returns (placed [(line, cell, text, colour)], overflowed, splits) where
    ``splits`` counts the words cut to fit a cell. An overflow ends the last
    cell shown with an ellipsis."""
    placed: "list[list]" = []
    split = 0
    line = 0
    for text, colour in paragraphs:
        words = str(text).split()
        if not words:
            continue
        if row_lines and line % row_lines:
            line += row_lines - line % row_lines
        if line >= lines:                   # no line left for this paragraph
            if placed:
                placed[-1][2] = _ellipsis(placed[-1][2], font, cell_w)
            return [tuple(p) for p in placed], True, split
        cell, buf = 0, ""
        for word in words:
            parts = _pieces(word, font, cell_w)
            split += len(parts) > 1
            for part in parts:
                trial = f"{buf} {part}" if buf else part
                if font.getlength(trial) <= cell_w:
                    buf = trial
                    continue
                placed.append([line, cell, buf, colour])
                cell += 1
                if cell >= cells(line):
                    line, cell = line + 1, 0
                if line >= lines:
                    break
                buf = part
            if line >= lines:
                break
        if line >= lines:
            if placed:
                placed[-1][2] = _ellipsis(placed[-1][2], font, cell_w)
            return [tuple(p) for p in placed], True, split
        placed.append([line, cell, buf, colour])
        line += 1
    return [tuple(p) for p in placed], False, split


def text_tiles(header: str, lines, status: "str | None", cols: int, rows: int,
               key_px: int = KEY_PX, *, header_rgb=None, status_rgb=None,
               keep_last: bool = True, nudge_x: float = 0.0,
               nudge_y: float = 0.0) -> "list[Image.Image]":
    """One text picture over ``cols`` x ``rows`` keys, cut into key faces
    (reading order). First ``header`` (in ``header_rgb``), then each of
    ``lines`` from a new line, at the largest size that fits without cutting
    a word (cut with an ellipsis at the smallest when it never fits); the last
    line of the last key row is ``status`` (blank when None). No word crosses
    from one key to the next (one too long for a key is cut, as few as
    possible); when there is room each paragraph starts a new key row. With ``keep_last`` the bottom row's last key
    holds no text (a button is drawn there). Each face has the theme's key
    gradient and rounded corners, and the text shifts by ``nudge_x`` /
    ``nudge_y`` like any face."""
    kp, ss = int(key_px), _TILE_SS
    top, bot, ink = _theme_face()
    header_rgb = tuple(header_rgb) if header_rgb else ink
    status_rgb = tuple(status_rgb) if status_rgb else ink
    cell_w = kp * (1 - 2 * _TILE_HMARGIN) * ss
    usable_h = kp * (1 - 2 * _TILE_VMARGIN) * ss
    paragraphs = [(header, header_rgb)] + [(t.strip(), ink) for t in lines if t and t.strip()]

    def layout(frac, per_row, by_rows):
        font = _font(max(8, int(kp * frac * ss)))

        def cells(line):
            short = keep_last and cols > 1 and line // per_row == rows - 1
            return cols - 1 if short else cols
        # the last line of the last key row is the status line
        placed, over, splits = _flow(paragraphs, font, cell_w, cells, rows * per_row - 1,
                                     per_row if by_rows else 0)
        used = len({line // per_row for line, *_ in placed})
        # fitting first, then the fewest cut words, then the largest text,
        # then the most key rows used (no row left empty), then a key row per
        # paragraph, then the widest line spacing
        rank = (over, splits, -frac, -used, not by_rows, per_row)
        return rank, (font, per_row, cells, placed)

    tries = []
    for frac in _TILE_SIZES:
        most = max(1, int(usable_h // (kp * frac * ss * _TILE_LEADING)))
        tries += [layout(frac, n, by_rows) for n in range(most, 0, -1)
                  for by_rows in (True, False)]
    font, per_row, cells, placed = min(tries, key=lambda t: t[0])[1]
    if status:
        last = rows * per_row - 1
        st, _, _ = _flow([(status, status_rgb)], font, cell_w,
                         lambda line: cells(last), 1)
        placed += [(last, c, t, col) for _, c, t, col in st]
    layer = Image.new("RGBA", (cols * kp * ss, rows * kp * ss), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    step = usable_h / per_row
    for line, cell, text, colour in placed:
        row, k = divmod(line, per_row)
        cy = row * kp * ss + kp * _TILE_VMARGIN * ss + (k + 0.5) * step
        b = d.textbbox((0, 0), text, font=font)
        x = cell * kp * ss + kp * _TILE_HMARGIN * ss
        d.text((x, cy - (b[1] + b[3]) / 2), text, font=font, fill=colour)
    layer = layer.resize((cols * kp, rows * kp), Image.LANCZOS)
    off = (int(round(nudge_x * kp)), int(round(nudge_y * kp)))
    mask = _rounded_mask((kp, kp), int(kp * 0.16), off)
    face = _vgrad(kp, kp, top, bot)
    tiles = []
    for r in range(rows):
        for c in range(cols):
            x, y = c * kp - off[0], r * kp - off[1]
            part = layer.crop((x, y, x + kp, y + kp))
            tile = face.copy()
            tile.paste(part, (0, 0), part)
            out = Image.new("RGB", (kp, kp), (0, 0, 0))
            out.paste(tile, (0, 0), mask)
            tiles.append(out)
    return tiles
