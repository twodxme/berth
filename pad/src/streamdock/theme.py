"""Read the active Omarchy theme palette.

The dock sits next to the screen, so a fixed palette looks wrong the moment the
desktop theme changes. Key colors are therefore written as palette *names*
("blue", "accent") and resolved here against whatever theme is current, rather
than frozen as hex in the config.

Omarchy records the active theme as a slug in
``~/.local/state/omarchy/current/theme.name`` and keeps each theme's palette in
``colors.toml``; user themes shadow the stock ones of the same name.
"""
from __future__ import annotations

from pathlib import Path

import tomllib

STATE = Path.home() / ".local/state/omarchy/current/theme.name"
SEARCH = (
    Path.home() / ".config/omarchy/themes",
    Path("/usr/share/omarchy/themes"),
)

# Used only when no theme is readable, so rendering degrades to something
# coherent instead of raising. Mirrors Omarchy's dark defaults.
FALLBACK = {
    "mode": "dark",
    "accent": "#7fbbb3",
    "background": "#2d353b",
    "dark_background": "#21272c",
    "darker_background": "#181d20",
    "lighter_background": "#343f44",
    "foreground": "#d3c6aa",
    "light_foreground": "#9da9a0",
    "dark_foreground": "#4f585e",
    "muted": "#475258",
    "selection": "#3d484d",
    "red": "#e67e80", "yellow": "#dbbc7f", "orange": "#e09d7f",
    "green": "#a7c080", "cyan": "#83c092", "blue": "#7fbbb3",
    "magenta": "#d699b6", "brown": "#704e3f",
}

_cache: "tuple[tuple, dict] | None" = None


def theme_name() -> str:
    try:
        return STATE.read_text().strip()
    except OSError:
        return ""


def colors_path(name: str = "") -> "Path | None":
    name = name or theme_name()
    if not name:
        return None
    for base in SEARCH:
        p = base / name / "colors.toml"
        if p.is_file():
            return p
    return None


def theme_signature(state: Path = STATE, search: "tuple[Path, ...]" = SEARCH) -> tuple:
    """What identifies the active theme right now: its slug plus the resolved
    path and mtime of its colors.toml. Cheap enough to poll; any error gives
    ``("unreadable",)``. A fresh stat each call follows a theme switch that
    replaced files or symlinks."""
    try:
        name = state.read_text().strip()
        if not name:
            return ("unreadable",)
        for base in search:
            p = base / name / "colors.toml"
            if p.is_file():
                return (name, str(p.resolve()), p.stat().st_mtime_ns)
    except OSError:
        pass
    return ("unreadable",)


def palette() -> dict:
    """The current theme's colors, cached until the file or theme changes."""
    global _cache
    p = colors_path()
    try:
        stamp = (str(p), p.stat().st_mtime_ns) if p else ("", 0)
    except OSError:
        stamp = ("", 0)
    if _cache and _cache[0] == stamp:
        return _cache[1]

    colors = dict(FALLBACK)
    if p:
        try:
            loaded = tomllib.loads(p.read_text())
            # Keep only scalars: some themes carry nested tables that would
            # otherwise land in the palette and blow up color parsing.
            colors.update({k: v for k, v in loaded.items() if isinstance(v, str)})
        except (OSError, tomllib.TOMLDecodeError):
            pass
    _cache = (stamp, colors)
    return colors


def is_dark() -> bool:
    return str(palette().get("mode", "dark")).lower() != "light"


def lookup(name: str) -> "str | None":
    """Resolve a palette name to its hex string, or None if it isn't one."""
    return palette().get(str(name).strip().lower().replace("-", "_"))
