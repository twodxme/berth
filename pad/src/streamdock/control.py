"""Persistent control loop.

Renders a configured button layout, dispatches presses to actions, and sends a
periodic keep-alive so the device stays in software mode instead of reverting
to its onboard kiosk/screensaver image. Auto-reconnects if the device is
unplugged. Drive it from a YAML (or legacy TOML) config via ``streamdock run``.
"""
from __future__ import annotations

import logging
import math
import os
import re
import shlex
import stat
import tempfile
import threading
import time
from collections import OrderedDict, deque
from dataclasses import dataclass, field, replace
from pathlib import Path

import yaml
from PIL import Image

from . import launch
from ._color import parse_color
from .animation import ANIMATION_BUDGET, DEFAULT_ANIMATION_FPS, MAX_FRAME_PIXELS, Clip, ClipCache
from .desktop import DesktopState, DesktopWatcher, app_matches, effective_brightness, pick_folder
from .device import CONTROL_IDS, KEY_PX, PID, ROTARY, VID, DeviceNotFound, StreamDock, find_device
from .live import (
    AGENT_SLOTS,
    AGENT_STEPS,
    LIVE_KINDS,
    REMOTE_TIMEOUT,
    Ask,
    AskReadError,
    LiveSources,
    LiveValues,
    agent_motion,
    agent_slot_target,
    agents_motion,
    find_agent,
    live_fields,
    next_agent,
    peek_text,
    render_live,
    slot_agent,
    split_target,
)
from .mirror import LiveMirror
from .render import DEFAULT_STYLE, STYLES, dim, render_key, ring, text_tiles
from .theme import theme_signature
from .timers import Timers, TimerState, clamp_timer_seconds, notify_done
from .toggles import ToggleSources, file_kind, toggle_for

_LOG = logging.getLogger("streamdock")
STOP_STEP_SECONDS = 1.5         # most a stop step may take (three steps: under 5 s)

try:
    import tomllib as _toml
except ModuleNotFoundError:      # Python < 3.11
    import tomli as _toml


@dataclass
class KeyConfig:
    position: int
    label: "str | None" = None
    icon: "str | None" = None
    image: "str | None" = None
    icon_image: "str | None" = None    # PNG drawn as the icon (set-relative)
    live: "str | None" = None          # live screen: volume/media/clock/system/timer/agents/agent/agent_warnings
    color: "tuple[int, int, int] | None" = None
    level: "float | None" = None       # 0..1 fill for brightness/meter icons
    app: "str | None" = None           # macOS app name; sugar for `open -a <app>`
    command: "str | None" = None
    action: "str | None" = None        # built-in action: "sleep", "page:..."
    color_name: "str | None" = None    # palette name as written ("muted"); kept on save
    timer_seconds: "int | None" = None  # a timer key's length (unset: TIMER_DEFAULT_SECONDS)
    hold_command: "str | None" = None  # runs once the key is held HOLD_SECONDS ...
    hold_action: "str | None" = None   # ... as does this built-in action; command/action become the tap
    agent_slot: "int | None" = None    # the agent a `live: agent` key shows (1..AGENT_SLOTS)
    toggle_file: "str | None" = None   # lit while this file exists, dimmed while not (raw: ~ and $VARS expand on read)
    animation: "str | None" = None     # GIF/picture/video played on the key (set-relative); wins over all
    only_if_app: "tuple[str, ...] | None" = None   # window class globs the key runs for (lowercase)
    toggle_dim: bool = True            # False: a toggle off keeps its face, on gets a ring


@dataclass
class Page:
    name: str = "main"
    keys: "list[KeyConfig]" = field(default_factory=list)


@dataclass
class Config:
    brightness: int = 80
    keepalive_seconds: float = 2.0
    clear_on_exit: bool = True
    style: str = DEFAULT_STYLE   # key face look; see render.STYLES
    # Knob and circular buttons, keyed by the names in device.CONTROL_IDS.
    controls: "dict[str, KeyConfig]" = field(default_factory=dict)
    env_file: "str | None" = None      # KEY=VALUE file loaded into the command env
    base_dir: Path = field(default_factory=Path.cwd)
    pages: "list[Page]" = field(default_factory=list)


def timer_clock() -> float:
    """The clock timers count on: CLOCK_BOOTTIME, which keeps running while
    the computer is suspended (CLOCK_MONOTONIC stops), else monotonic.
    Only timers use it; loop and keep-alive timing stay on monotonic."""
    gettime = getattr(time, "clock_gettime", None)
    boot = getattr(time, "CLOCK_BOOTTIME", None)
    if gettime is not None and boot is not None:
        return gettime(boot)
    return time.monotonic()


def timer_length(key: KeyConfig) -> int:
    """A timer key's length in seconds (the default when unset)."""
    return clamp_timer_seconds(key.timer_seconds)


def effective_command(key: KeyConfig) -> "str | None":
    """The shell command a key runs on press: raw ``command`` wins, else the
    ``app`` sugar expands to ``open -a <name>``."""
    if key.command:
        return key.command
    if key.app:
        return "open -a " + shlex.quote(key.app)
    return None


# ---- config (de)serialization ----------------------------------------------
# The dict shape below is the YAML representation used for configuration:
# {"settings": {...}, "pages": [{"name": ..., "keys": [{...}, ...]}]}.

def _opt_str(v) -> "str | None":
    return None if v is None else str(v)


def _agent_slot(k: dict) -> "int | None":
    """``agent_slot`` as written if it is 1..AGENT_SLOTS; otherwise 1 on a
    ``live: agent`` key and unset elsewhere."""
    v = k.get("agent_slot")
    if isinstance(v, int) and not isinstance(v, bool) and 1 <= v <= AGENT_SLOTS:
        return v
    return 1 if k.get("live") == "agent" else None


def _app_globs(v) -> "tuple[str, ...] | None":
    """``only_if_app`` as written (one glob or a list of them) -> lowercase
    globs; None when unset or holding no usable glob."""
    items = [v] if isinstance(v, str) else v if isinstance(v, (list, tuple)) else []
    globs = tuple(str(g).strip().lower() for g in items
                  if isinstance(g, str) and str(g).strip())
    return globs or None


def key_from_dict(k: dict) -> KeyConfig:
    if "position" not in k:
        raise ValueError(f"key entry missing 'position': {k!r}")
    color = k.get("color")
    color_name = None
    if isinstance(color, (list, tuple)):
        color = tuple(int(c) for c in color)
        if len(color) != 3:
            raise ValueError(f"color must have 3 components: {k.get('color')!r}")
    elif color:
        color = parse_color(str(color))
        if not str(k["color"]).startswith("#"):
            color_name = str(k["color"])
    else:
        color = None
    return KeyConfig(
        position=int(k["position"]),
        label=_opt_str(k.get("label")),
        icon=_opt_str(k.get("icon")),
        image=_opt_str(k.get("image")),
        animation=_opt_str(k.get("animation")) or None,
        icon_image=_opt_str(k.get("icon_image")),
        live=_opt_str(k.get("live")),
        color=color,
        level=float(k["level"]) if k.get("level") is not None else None,
        app=k.get("app"),
        command=k.get("command"),
        action=k.get("action"),
        hold_command=k.get("hold_command"),
        hold_action=k.get("hold_action"),
        agent_slot=_agent_slot(k),
        toggle_file=_opt_str(k.get("toggle_file")) or None,
        color_name=color_name,
        timer_seconds=(clamp_timer_seconds(k["timer_seconds"])
                       if k.get("timer_seconds") is not None else None),
        only_if_app=_app_globs(k.get("only_if_app")),
        toggle_dim=k.get("toggle_dim") is not False,
    )


def key_to_dict(key: KeyConfig, include_position: bool = True) -> dict:
    """Serialize one key, omitting unset fields, in a stable order."""
    d: dict = {"position": key.position} if include_position else {}
    for name in ("label", "icon", "icon_image", "image", "animation", "live"):
        v = getattr(key, name)
        if v is not None:
            d[name] = v
    if key.color is not None:
        d["color"] = key.color_name or "#%02x%02x%02x" % tuple(key.color)
    if key.level is not None:
        d["level"] = key.level
    if key.timer_seconds is not None:
        d["timer_seconds"] = key.timer_seconds
    if key.agent_slot is not None:
        d["agent_slot"] = key.agent_slot
    for name in ("app", "command", "action", "hold_command", "hold_action", "toggle_file"):
        v = getattr(key, name)
        if v is not None:
            d[name] = v
    if key.toggle_dim is False:
        d["toggle_dim"] = False
    if key.only_if_app:
        d["only_if_app"] = key.only_if_app[0] if len(key.only_if_app) == 1 \
            else list(key.only_if_app)
    return d


def config_from_dict(data: dict, base_dir: "str | Path | None" = None) -> Config:
    settings = data.get("settings") or {}
    pages = []
    for i, p in enumerate(data.get("pages") or []):
        name = str(p.get("name") or "").strip() or f"page{i + 1}"
        pages.append(Page(name=name, keys=[key_from_dict(k) for k in (p.get("keys") or [])]))
    if not pages:
        pages = [Page(name="main")]

    controls = {}
    for c in data.get("controls") or []:
        name = str(c.get("name") or "").strip().lower()
        if name not in CONTROL_IDS.values():
            continue
        # position is meaningless for a control (it has no screen); reuse
        # KeyConfig purely so _dispatch/effective_command work unchanged.
        controls[name] = key_from_dict({**c, "position": -1})
    return Config(
        brightness=int(settings.get("brightness", 80)),
        keepalive_seconds=float(settings.get("keepalive_seconds", 2.0)),
        clear_on_exit=bool(settings.get("clear_on_exit", True)),
        style=(str(settings.get("style", DEFAULT_STYLE)).lower()
               if str(settings.get("style", DEFAULT_STYLE)).lower() in STYLES
               else DEFAULT_STYLE),
        controls=controls,
        env_file=settings.get("env_file"),
        base_dir=Path(base_dir) if base_dir else Path.cwd(),
        pages=pages,
    )


def config_to_dict(cfg: Config) -> dict:
    settings: dict = {
        "brightness": cfg.brightness,
        "keepalive_seconds": cfg.keepalive_seconds,
        "clear_on_exit": cfg.clear_on_exit,
        "style": cfg.style,
    }
    if cfg.env_file:
        settings["env_file"] = cfg.env_file
    out: dict = {"settings": settings}
    if cfg.controls:
        out["controls"] = [
            {"name": name, **key_to_dict(cfg.controls[name], include_position=False)}
            for name in sorted(cfg.controls)
        ]
    out["pages"] = [{"name": p.name, "keys": [key_to_dict(k) for k in p.keys]}
                    for p in cfg.pages]
    return out


def _load_toml_config(path: Path) -> Config:
    """Legacy flat TOML: a [[keys]] list, loaded as a single page named 'main'."""
    with open(path, "rb") as f:
        data = _toml.load(f)
    keys = [key_from_dict(k) for k in data.get("keys", [])]
    cfg = config_from_dict({"settings": data.get("settings", {}),
                            "controls": data.get("controls", []),
                            "pages": [{"name": "main"}]},
                           base_dir=path.resolve().parent)
    cfg.pages[0].keys = keys
    return cfg


def _load_yaml_config(path: Path) -> Config:
    with open(path, encoding="utf-8") as f:
        data = yaml.safe_load(f)
    if data is None:
        data = {}
    if not isinstance(data, dict):
        raise ValueError(f"config root must be a mapping, got {type(data).__name__}")
    return config_from_dict(data, base_dir=path.resolve().parent)


def load_config(path: "str | Path") -> Config:
    """Load a config file: .yaml/.yml -> paged schema, anything else -> legacy
    flat TOML (kept working so existing streamdock.toml users are unaffected)."""
    path = Path(path)
    if path.suffix.lower() in (".yaml", ".yml"):
        return _load_yaml_config(path)
    return _load_toml_config(path)


def save_config(cfg: Config, path: "str | Path") -> None:
    """Write the config as clean YAML. Atomic: writes a temp file in the same
    directory then os.replace()s it, so a concurrently-running control loop's
    hot-reload never sees a torn file."""
    text = yaml.safe_dump(config_to_dict(cfg), sort_keys=False,
                          default_flow_style=None, allow_unicode=True, width=120)
    atomic_write_text(path, text)


def atomic_write_text(path: "str | Path", text: str) -> None:
    """Write text to path via a temp file in the same directory + os.replace()."""
    path = Path(path)
    fd, tmp = tempfile.mkstemp(dir=str(path.parent or Path(".")),
                               prefix=f".{path.name}.", suffix=".tmp")
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            f.write(text)
        os.replace(tmp, path)
    except BaseException:
        try:
            os.unlink(tmp)
        except OSError:
            pass
        raise


# ---- paging ------------------------------------------------------------------

def resolve_page(names: "list[str]", current: int, action: "str | None",
                 folders: "set[str] | frozenset[str]" = frozenset()) -> "int | None":
    """Pure paging decision: map a 'page:next' / 'page:prev' / 'page:first' /
    'page:<name>' action to a new page index, or None for a no-op (unknown
    action/name). next/prev wrap around and step over the pages named in
    ``folders`` (those are opened by folder keys only)."""
    if not action or not action.startswith("page:") or not names:
        return None
    spec = action[len("page:"):].strip()
    if spec in ("next", "prev"):
        real = [i for i, n in enumerate(names) if n not in folders] or list(range(len(names)))
        if spec == "next":
            return next((i for i in real if i > current), real[0])
        return next((i for i in reversed(real) if i < current), real[-1])
    if spec == "first":
        return 0
    if spec in names:
        return names.index(spec)
    return None


def folder_target(action: "str | None") -> "str | None":
    """The page a ``folder:<name>`` action opens, else None."""
    if not action or not action.startswith("folder:"):
        return None
    return action[len("folder:"):].strip() or None


def folder_back_target(pages: "list[Page]", folder: str) -> int:
    """Index of the page the back key inside ``folder`` returns to: the page
    holding a ``folder:<folder>`` key, found outward from the main page (so
    main wins, and back always leads to main in the end), else 0 (main).
    Inside a folder, position 0 is the back key, so a key there does not count."""
    if not pages:
        return 0
    names = [p.name for p in pages]
    holder: "dict[str, int]" = {names[0]: 0}
    queue = [0]
    while queue:
        i = queue.pop(0)
        for k in sorted(pages[i].keys, key=lambda k: k.position):
            if i != 0 and k.position == 0:
                continue
            target = folder_target(k.action)
            if target in names and target not in holder:
                holder[target] = i
                queue.append(names.index(target))
    return holder.get(folder, 0)


BACK_ACTION = "back"     # the action of the back key drawn inside a folder
AGENTS_ACTION = "agents:next"   # jump to the next herdr agent waiting on you
PEEK_ACTION = "agents:peek"     # notify the last lines of the agent a slot key shows
ANSWER_ACTION = "agents:answer"  # open the answer page when the slot's agent asks yes/no
ANSWER_IDLE_SECONDS = 30.0      # the answer page closes after this long without a press
ANSWER_GONE_SECONDS = 1.5       # "Already answered" shows this long, then the page closes
ANSWER_ARM_SECONDS = 1.0        # Yes/No work (and stop looking dimmed) this long after a page opens
AGENT_TITLE_PREFIX = "agent:"   # agent:<machine label>:<title glob> jumps to that pane
COMMAND_FIRST_SECONDS = 1.0     # a jump waits at most this long for the key's command to end
DENY_RGB = (255, 0, 0)          # an only_if_app key pressed in another app flashes this ...
DENY_SECONDS = 0.3              # ... for this long, and runs nothing
RING_DEFAULT = (255, 255, 255)  # the "on" ring of a toggle_dim: false key without a colour
AGENT_FOCUS_TIMEOUT = 1     # seconds herdr gets to focus a pane
REMOTE_KILL_AFTER = 1       # seconds after the remote focus times out before SIGKILL
AGENT_TERMINAL = ["omarchy-launch-or-focus", "ghostty", "omarchy-launch-terminal-herdr"]


REMOTE_APP_PREFIX = "herdr-"   # app id of the window attached to another machine's herdr


def remote_terminal_cmd(label: str) -> str:
    """Shell text that brings up the window attached to ``label``'s herdr:
    focused if one is open (found by its app id), else launched with
    ``herdr --remote`` to the ssh target herdr saved for that label (the label
    itself when herdr lists none). The local herdr cannot show another
    machine's pane, so a remote agent is reached in that machine's own window.
    Labels are already limited to [A-Za-z0-9._-]; the target is %q-quoted
    because omarchy-launch-or-focus evals its launch command."""
    app = REMOTE_APP_PREFIX + label
    q = shlex.quote(label)
    return (f"t=$(herdr machine list 2>/dev/null | awk -v l={q} '$2==l{{print $3; exit}}'); "
            f"launch=\"uwsm-app -- xdg-terminal-exec --app-id={app} herdr --remote "
            f"$(printf %q \"${{t:-{label}}}\")\"; "
            f"exec omarchy-launch-or-focus {shlex.quote(app)} \"$launch\"")


def agent_jump_argv(target: "str | None") -> "list[str]":
    """One detached shell that focuses ``target`` (a ``live.target_id``) in
    herdr (if any, given at most AGENT_FOCUS_TIMEOUT, or REMOTE_TIMEOUT on
    another machine), then brings the herdr terminal up (for another machine,
    that machine's own window: remote_terminal_cmd): in that order,
    without the pad loop waiting. On another machine ``timeout`` signals its
    whole process group (herdr and its ssh child), with SIGKILL a second
    after SIGTERM, so no ssh outlives the jump."""
    terminal = "exec " + " ".join(AGENT_TERMINAL)
    if not target:
        return ["sh", "-c", terminal]
    label, pane = split_target(target)
    if label == "local":
        focus = f"timeout {AGENT_FOCUS_TIMEOUT} herdr agent focus"
    else:
        focus = (f"timeout --kill-after={REMOTE_KILL_AFTER:g} {REMOTE_TIMEOUT:g} "
                 f"herdr --machine {shlex.quote(label)} agent focus")
        terminal = remote_terminal_cmd(label)
    return ["sh", "-c", f"{focus} {shlex.quote(pane)} >/dev/null 2>&1; {terminal}"]


def _launch_detached(argv: "list[str]") -> None:
    """Start ``argv`` outside the service (own scope or session), never waited for."""
    if len(argv) == 3 and argv[:2] == ["sh", "-c"]:
        launch.spawn(argv[2])
    else:
        launch.spawn(shlex.join(argv))


@dataclass(frozen=True)
class AnswerSpots:
    """Where the answer page puts its parts on a pad's grid (positions)."""
    yes: int
    no: int
    open: int
    back: int
    area: "tuple[int, ...]"     # the text picture's keys (Back is drawn over its last)
    blank: "tuple[int, ...]"    # the bottom row's keys after Open: drawn blank
    cells: int                  # every grid position the page covers


def answer_positions(layout) -> AnswerSpots:
    """The answer page on ``layout``'s grid: Yes / No / Open are the first
    three keys of the last row, Back the last key of the row above, the text
    the rows above the last; the strip and screenless buttons stay as they
    are."""
    rows, cols = layout.rows, layout.cols
    last = (rows - 1) * cols
    return AnswerSpots(yes=last, no=last + 1, open=last + 2, back=last - 1,
                       area=tuple(range(last - 1)),
                       blank=tuple(range(last + 3, rows * cols)), cells=rows * cols)


@dataclass(eq=False)
class AnswerPage:
    """The answer page while it is open: the agent asked (a ``target_id``),
    the menu it showed, and what the page says. A Yes/No press reads the pane
    again in ``thread``, which leaves its outcome in ``result`` for the loop."""
    target: str
    ask: Ask
    header: str
    cells: int                          # grid positions the page covers
    last_press: float                   # loop time of the opening tap or the last press
    armed_at: float                     # loop time from which Yes/No work
    armed: bool = False                 # drawn with Yes/No live (not dimmed)
    status: "str | None" = None         # None, "sending", "answered" or "unreachable"
    close_at: "float | None" = None     # loop time the page closes by itself
    thread: "threading.Thread | None" = None
    result: "str | None" = None         # "sent", "answered", "unreachable", "cancelled"
    cancelled: threading.Event = field(default_factory=threading.Event)


ANSWER_STATUS = {"sending": "Sending\u2026", "answered": "Already answered",
                 "unreachable": "Couldn't reach"}


def _palette_rgb(name: str) -> "tuple[int, int, int] | None":
    """A theme colour by name ("green", "accent"), None if it cannot be read."""
    try:
        return parse_color(name)
    except ValueError:
        return None


def back_key() -> KeyConfig:
    """The key drawn at position 0 inside a folder."""
    return key_from_dict({"position": 0, "label": "Back", "icon": "prev",
                          "color": "muted", "action": BACK_ACTION})


def bottom_button_defaults(layout) -> "dict[int, KeyConfig]":
    """Built-in paging for the three screenless buttons under the screen:
    left/middle/right -> previous page / first page / next page. A configured
    key at the same position overrides the built-in."""
    if len(layout.extra_button_key_ids) != 3:
        return {}
    base = len(layout.position_to_slot)
    actions = ("page:prev", "page:first", "page:next")
    return {base + i: KeyConfig(position=base + i, action=a)
            for i, a in enumerate(actions)}


def preserve_page_index(old_pages: "list[Page]", old_index: int,
                        new_pages: "list[Page]") -> int:
    """After a config reload, keep the active page by *name* when possible,
    else fall back to the first page."""
    if 0 <= old_index < len(old_pages):
        name = old_pages[old_index].name
        for i, p in enumerate(new_pages):
            if p.name == name:
                return i
    return 0


def reload_config(path: "str | Path", old_cfg: Config) -> Config:
    """Reload the config file; on *any* error (half-written file, parse error,
    vanished file) return the old config unchanged."""
    try:
        return load_config(path)
    except Exception:  # noqa: BLE001
        return old_cfg


# Whole-face display calibration: (dx, dy) as a fraction of key width / height.
# The physical panel can crop a few pixels off an edge; this shifts the *entire*
# rendered face — frame, icon and caption together — so the composition lands
# centered after that crop. Applied uniformly to every key (the crop is the same
# for all of them). (0, 0) = no shift, which is correct when KEY_PX matches the
# panel's native size; tune on hardware only if the faces sit off-center.
# Calibrated for the VSD Inside N1: its panel crops more off the left of
# each key than the right, so a centred face renders hard against the
# right bezel. Shift the whole composition back left.
DISPLAY_CAL = (-0.06, 0.0)

_LEVEL_ICONS = {"brightness", "meter", "contrast"}

# The N1's strip screens and the control each sits under: a strip screen with
# no command of its own shows the on/off state of that control's command.
STRIP_CONTROLS = {15: "circle_1", 16: "circle_2", 17: "knob_press"}


def _auto_level(key: KeyConfig):
    """Fill level for meter-style icons: explicit `level`, else a number in the
    label (e.g. '75%' -> 0.75)."""
    if key.level is not None:
        return key.level if key.level <= 1 else key.level / 100
    if key.icon in _LEVEL_ICONS and key.label:
        m = re.search(r"\d+", key.label)
        if m:
            return min(1.0, int(m.group()) / 100)
    return None


def plan_event(asleep, key, down, has_render):
    """Pure decision for a key event. Returns (new_asleep, effects) where
    effects is an ordered list drawn from: 'wake', 'sleep', 'dispatch', 'flash',
    'restore', 'page', 'folder', 'back', 'set', 'pad', 'timer_down', 'timer',
    'agents', 'agent', 'warnings', 'peek', 'agent_title', 'hold_down', 'tap'.
    Kept pure so the
    sleep/wake/press behavior is unit-testable without any hardware.

    - while asleep, any key *press* wakes the deck and is otherwise consumed
    - a key whose action == 'sleep' puts the display to sleep (running its
      command first, if it has one)
    - a key whose action is 'page:...' switches the active page (running its
      command first, if it has one); no flash — the whole deck re-renders
    - a key whose action is 'folder:...' opens that folder page (running its
      command first, if it has one); the back key ('back') returns from it
    - a key whose action is 'set:...' switches the live set (running its
      command first, if it has one)
    - a key whose action is 'pad:...' turns the pad brighter/dimmer (running
      its command first, if it has one); the brightness change is the feedback
    - a key whose action is 'agents:next', or an agents screen ('live:
      agents') with no command and no action, flashes (running its command
      first, if it has one) and jumps to the next waiting agent ('agents')
    - an agent screen ('live: agent') with no command and no action flashes
      and jumps to the agent it shows ('agent')
    - a warnings screen ('live: agent_warnings') with no command and no
      action flashes and jumps to the first agent that warns ('warnings')
    - 'agents:answer' on an agent screen flashes and opens the answer page
      when the agent it shows waits on a yes/no menu, else jumps to it as a
      plain agent key does ('answer'; on any other key it is logged and
      ignored)
    - 'agents:peek' notifies the last lines of the key's slot agent ('peek');
      'agent:<label>:<glob>' jumps to the first pane matching ('agent_title').
      Either runs the key's command first, as 'agents:next' does
    - a timer key ('live: timer') never runs its command or action: its press
      flashes and is timed ('timer_down'); the release taps or holds the
      timer ('timer') and restores the image
    - a key with a hold action (``hold_command``/``hold_action``; never a timer
      key or a strip screen) is timed instead: its press flashes and starts the
      hold ('hold_down'); the release taps ('tap': the key's own command or
      action, unless the hold already fired) and restores the image
    - a normal press flashes (if it has a rendered image) then dispatches its
      command; release restores the image
    """
    if asleep:
        return (False, ["wake"]) if down else (True, [])
    if key is None:
        return (asleep, [])
    if key.live == "timer":
        shown = ["flash" if down else "restore"] if has_render else []
        return (False, (["timer_down"] if down else ["timer"]) + shown)
    if (key.hold_command or key.hold_action) and key.position not in STRIP_CONTROLS:
        shown = ["flash" if down else "restore"] if has_render else []
        return (False, (["hold_down"] if down else ["tap"]) + shown)
    if down:
        has_cmd = bool(key.command or key.app)
        if key.action == "sleep":
            return (True, (["dispatch"] if has_cmd else []) + ["sleep"])
        if key.action and key.action.startswith("page:"):
            return (False, (["dispatch"] if has_cmd else []) + ["page"])
        if key.action and key.action.startswith("folder:"):
            return (False, (["dispatch"] if has_cmd else []) + ["folder"])
        if key.action == BACK_ACTION:
            return (False, ["back"])
        if key.action and key.action.startswith("set:"):
            return (False, (["dispatch"] if has_cmd else []) + ["set"])
        if key.action and key.action.startswith("pad:"):
            return (False, (["dispatch"] if has_cmd else []) + ["pad"])
        effects = []
        if has_render:
            effects.append("flash")
        if has_cmd:
            effects.append("dispatch")
        if key.action == AGENTS_ACTION or (key.live == "agents" and not has_cmd
                                           and not key.action):
            effects.append("agents")
        if key.live == "agent" and not has_cmd and not key.action:
            effects.append("agent")
        if key.live == "agent_warnings" and not has_cmd and not key.action:
            effects.append("warnings")
        if key.action == PEEK_ACTION:
            effects.append("peek")
        if key.action == ANSWER_ACTION:
            effects.append("answer")
        if key.action and key.action.startswith(AGENT_TITLE_PREFIX):
            effects.append("agent_title")
        return (False, effects)
    return (asleep, ["restore"] if has_render else [])   # key release


MAX_SET_IMAGE_PIXELS = MAX_FRAME_PIXELS   # larger pictures are refused, not decoded
_LOAD_SIDE = 512                     # decode no larger than this before resizing


SET_IMAGE_CACHE = 64                 # decoded set pictures kept (least recently used go)
_SET_IMAGES: "OrderedDict[tuple, Image.Image]" = OrderedDict()
_SET_IMAGES_LOCK = threading.Lock()


def _load_set_image(path: Path, mode: str, side: int = _LOAD_SIDE) -> "Image.Image":
    """Open a set picture safely: regular files only, a pixel cap checked from
    the header before any decode, and a JPEG draft/thumbnail so huge files never
    decode at full size. Raises on anything wrong; callers log and fall back.
    Decoded pictures are kept (SET_IMAGE_CACHE of them, keyed on path, size,
    mtime, side and mode), so a re-render does not decode again until the file
    changes; each caller gets its own copy."""
    st = os.stat(path)
    if not stat.S_ISREG(st.st_mode):
        raise ValueError("not a regular file")
    key = (str(path), st.st_size, st.st_mtime_ns, side, mode)
    with _SET_IMAGES_LOCK:
        im = _SET_IMAGES.get(key)
        if im is not None:
            _SET_IMAGES.move_to_end(key)
            return im.copy()
    im = _decode_set_image(path, mode, side)
    with _SET_IMAGES_LOCK:
        _SET_IMAGES[key] = im
        _SET_IMAGES.move_to_end(key)
        while len(_SET_IMAGES) > SET_IMAGE_CACHE:
            _SET_IMAGES.popitem(last=False)
    return im.copy()


def _decode_set_image(path: Path, mode: str, side: int) -> "Image.Image":
    with Image.open(path) as im:
        if im.width * im.height > MAX_SET_IMAGE_PIXELS:
            raise ValueError(f"picture too large ({im.width}x{im.height})")
        im.draft(mode if mode in ("L", "RGB") else "RGB", (side, side))
        im = im.convert(mode)
        im.thumbnail((side, side), Image.LANCZOS)
        return im


def key_image(key: KeyConfig, base_dir: Path, style: str, key_px: int = KEY_PX,
              nudge_x: float = 0.0, nudge_y: float = 0.0,
              live: "LiveValues | None" = None,
              timer: "TimerState | None" = None,
              clip_frame: "Image.Image | None" = None) -> "Image.Image | None":
    """The picture for one key, or None for a blank key. A missing or unreadable
    image file is logged and drawn blank (or without its icon) rather than
    raised. An ``animation`` key with a ``clip_frame`` shows that frame;
    without one (not decoded yet, or broken) it is drawn as if it had no
    animation. Then ``image`` wins over everything; a ``live`` kind wins over
    label and icons and is drawn from ``live`` (fallback faces when it is
    None). A timer key shows ``timer``, else its own length idle, else
    ``live``'s sample."""
    log = logging.getLogger(__name__)

    if key.animation and clip_frame is not None:
        im = clip_frame.convert("RGB")
        return im if im.size == (key_px, key_px) else im.resize((key_px, key_px))

    def load(name: str, rel: str, mode: str, side: int):
        p = Path(rel)
        if not p.is_absolute():
            p = Path(base_dir) / p
        try:
            return _load_set_image(p, mode, side)
        except Exception as e:      # incl. DecompressionBombError, which is not OSError
            log.warning("key %s: cannot read %s %s: %s", key.position, name, p, e)
            return None

    if key.image:
        im = load("image", key.image, "RGB", max(key_px, 256))
        return im.resize((key_px, key_px)) if im is not None else None
    if key.live in LIVE_KINDS:
        live = live if live is not None else LiveValues()
        if key.live == "timer" and timer is None and key.timer_seconds is not None:
            timer = TimerState.idle(timer_length(key))
        if timer is not None:
            live = replace(live, timer=timer)
        return render_live(key.live, live,
                           color=key.color, style=style, key_px=key_px,
                           nudge_x=nudge_x, nudge_y=nudge_y, slot=key.agent_slot or 1)
    icon_img = load("icon_image", key.icon_image, "RGBA", 256) if key.icon_image else None
    if key.label or key.icon or key.color or icon_img is not None:
        return render_key(label=key.label, icon=key.icon, color=key.color,
                          level=_auto_level(key), nudge_x=nudge_x, nudge_y=nudge_y,
                          key_px=key_px, style=style, icon_image=icon_img)
    return None


TERM_RECEIVED = False      # set once SIGTERM has been taken as a stop request


def install_sigterm_handler() -> None:
    """Turn SIGTERM (systemd stop) into the Ctrl-C path so the Runner's cleanup
    (state.json connected=false, clear_on_exit) runs. Main thread only."""
    import signal
    global TERM_RECEIVED
    TERM_RECEIVED = False

    def _term(signum, frame):
        # systemd (and uv, when it is the main process) may each send one:
        # only the first stops us, the rest must not cut the cleanup short.
        global TERM_RECEIVED
        TERM_RECEIVED = True
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        raise KeyboardInterrupt

    signal.signal(signal.SIGTERM, _term)


def _same_picture(a: "Image.Image | None", b: Image.Image) -> bool:
    return a is not None and a.size == b.size and a.mode == b.mode \
        and a.tobytes() == b.tobytes()


_sleep = time.sleep          # the reconnect wait; tests replace it
_FRAME_NOW = object()        # Runner._key_image: look the animation frame up


class NoPadFound(DeviceNotFound):
    """No known pad is attached (only raised while searching for one)."""


class Runner:
    RETRY_SECONDS = 2.0                 # wait between attempts to open the pad
    RELOAD_CHECK_SECONDS = 2.0          # how often to poll the config's mtime
    APP_SETTLE_SECONDS = 0.3            # focused class must hold this long to switch sets
    PAD_SAVE_QUIET_SECONDS = 1.0        # pad: steps are saved to pad.yaml after this quiet
    PAD_STEPS = {"pad:brighter": 10, "pad:dimmer": -10}
    TIMER_HOLD_SECONDS = 1.0            # a timer key held this long resets
    HOLD_SECONDS = 0.5                  # a key with a hold action fires it at this
    FRAME_SECONDS = 0.25                # at most 4 frames/s per animating key
    ANSWER_POLL_SECONDS = 0.1           # a Yes/No being sent is looked at this often
    FLASH_HALF_SECONDS = 0.5            # a done timer flashes about once a second
    AGENT_JUMP_SECONDS = 2.0            # a pane jumped to this recently counts as focused
    ANIMATION_BUDGET = ANIMATION_BUDGET  # animation frames/s across all keys (agents, timers apart)
    MIRROR_ANIMATION_SECONDS = 0.5      # an animated key's mirror slot is written at most this often
    LOOP_WAIT_MS = 1000                 # the loop waits for input at most this long ...
    INPUT_FOLLOW_SECONDS = 2.0          # ... but for this long after any input
    INPUT_FOLLOW_MS = 200               # at most this long (live faces follow the press)

    def __init__(self, config: Config, vid: "int | None" = VID, pid: "int | None" = PID,
                 verbose: bool = True,
                 config_path: "str | Path | None" = None,
                 *, sets_root: "Path | None" = None,
                 mirror: "LiveMirror | None" = None,
                 watcher: "DesktopWatcher | None" = None,
                 live: "LiveSources | None" = None,
                 toggles: "ToggleSources | None" = None,
                 clips: "ClipCache | None" = None):
        self.cfg = config
        self.mirror = mirror if mirror is not None else LiveMirror()
        self._last_input = float("-inf")
        self.connected = False
        self.asleep = False
        self.firmware = ""
        self.service_started = time.time()             # wall clock, for "running since"
        self.connected_since: "float | None" = None    # wall clock; None while disconnected
        # vid and pid both None: search for a known pad on every attempt
        # (device.find_device), so any pad plugged in later is found.
        self._search = vid is None and pid is None
        self._told_no_pad = False
        self.vid = VID if vid is None else vid
        self.pid = PID if pid is None else pid
        self.verbose = verbose
        self.config_path = Path(config_path) if config_path else None
        self.sets_root = Path(sets_root) if sets_root else None
        self.active_folder: "str | None" = None
        self.last_error: "str | None" = None
        self.last_warning: "str | None" = None
        if self.sets_root is not None:
            # imported lazily: sets imports this module
            from .sets import SetError, resolve_startup
            try:
                start = resolve_startup(self.sets_root)
            except SetError as e:
                self.last_error = str(e)
            else:
                self.cfg = start.config
                self.active_folder = start.folder
                self.last_warning = start.warning
                self.last_error = start.error
        # Desktop following (sets mode only): pad.yaml's away/night/app settings,
        # the set picked in `current`, and which focused app chose the set shown.
        self.pad = self._read_pad() if self.sets_root is not None else None
        self.watcher = (watcher or DesktopWatcher()) if self.sets_root is not None else None
        self.picked = self.active_folder
        self.by_app: "str | None" = None
        # a set picked by hand (set: key, CLI, Berth) wins over app rules
        # while the focused class is still the one it was picked under:
        # (that class,) or None; a set: key asks for it before the reload
        self._manual_app: "tuple[str | None] | None" = None
        self._pick_pending = False
        # page name each set was last on, restored when it is shown again
        self._page_by_folder: "dict[str, str]" = {}
        self.away = False
        self._desk = DesktopState()
        self._app: "str | None" = None          # the settled focused class
        self._seen_app: "str | None" = None     # the latest class, waiting to settle
        self._seen_since = 0.0
        self._sent_brightness: "int | None" = None
        # pad: steps change pad.brightness at once; pad.yaml is saved once they
        # have been quiet for PAD_SAVE_QUIET_SECONDS (time of the last step)
        self._pad_step_at: "float | None" = None
        self.page_index = 0
        # the answer page (agents:answer) while it is open over the grid
        self._answer: "AnswerPage | None" = None
        self._answer_tiles: "tuple[tuple | None, list]" = (None, [])   # (what, text faces)
        self.by_pos = self._active_by_pos()
        self._rendered: "dict[int, Image.Image]" = {}
        # live screens: the sources' threads, the values last drawn from, what
        # each live position's picture shows, and the keys held down (flashed)
        self.live = live if live is not None else LiveSources()
        if self.pad is not None:
            self.live.set_machines(self.pad.agent_machines)
            self.live.set_ignore(self.pad.agent_ignore)
        self._live_values = LiveValues()
        self._live_shown: "dict[int, object]" = {}
        self._held: "set[int]" = set()
        # toggle keys: the states' sources and whether each toggle position's
        # picture shows its feature on (normal) or off (dimmed)
        self.toggles = toggles if toggles is not None else ToggleSources()
        self._toggle_shown: "dict[int, bool | None]" = {}   # the state each was drawn with
        # animated keys (timers, agents screens): the frame each position
        # shows and when it was last sent
        self._frame_shown: "dict[int, tuple]" = {}
        self._frame_sent_at: "dict[int, float]" = {}     # loop (monotonic) time
        # animation keys: clips decoded off the loop, when each position's
        # clip started (with what it showed then), animation frames sent in
        # the last second and the smoothing bucket for the global budget, and
        # when each mirror slot was last written
        self.clips = clips if clips is not None else ClipCache()
        self._anim_start: "dict[int, tuple[tuple, float]]" = {}
        self._anim_sent: "deque[float]" = deque()
        self._anim_tokens = float(self.ANIMATION_BUDGET) / 4
        self._anim_tokens_at: "float | None" = None
        self._mirror_at: "dict[int, float]" = {}
        self._mirror_pending: "dict[int, Image.Image]" = {}    # frames the throttle held back
        self._anim_next: "dict[int, float]" = {}               # when each key next wants a pass
        # timer keys: the service-wide table (kept across set switches and
        # reconnects), each timer's label for its notification, and presses
        # being timed
        self.timers = Timers()
        self._timer_labels: "dict[tuple, str | None]" = {}
        self._timer_down: "dict[int, float]" = {}        # timer_clock() time
        self._strip_timer_logged: "set[tuple]" = set()
        # presses of keys/controls with a hold action: id (a position, or a
        # control's name) -> [loop time of the press, the key, hold fired]
        self._hold_down: "dict[int | str, list]" = {}
        self._sync_timers()
        # only_if_app keys pressed in another app: position -> when its red
        # flash began (the key stays held until DENY_SECONDS later)
        self._denied: "dict[int, float]" = {}
        # agents: the pane last jumped to (and when), the latest jump's thread
        self._agent_jump: "tuple[str, float] | None" = None
        self._agent_thread: "threading.Thread | None" = None
        # agent keys: the pane each position showed when last drawn (None: empty)
        self._agent_shown: "dict[int, str | None]" = {}
        self._cfg_mtime = self._config_mtime()
        self._last_reload_check = 0.0
        self._theme_sig = theme_signature()
        self._last_theme_check = 0.0
        self._last_ka = 0.0                     # loop time of the last keep-alive
        self._last_event_at = float("-inf")     # loop time of the last input read
        self.status = "starting"        # human-readable state for the menu bar

    def _log(self, *a):
        if self.verbose:
            _LOG.info(" ".join(str(x) for x in a))

    def _debug(self, *a):
        if self.verbose:
            _LOG.debug(" ".join(str(x) for x in a))

    # ---- pages -------------------------------------------------------------
    def _folder_names(self) -> "set[str]":
        """Pages that are folders. In a sets folder every page after the main
        one is; in a single config file, the pages a folder key opens."""
        pages = self.cfg.pages
        if not pages:
            return set()
        if self.sets_root is not None:
            names = {p.name for p in pages[1:]}
        else:
            names = {folder_target(k.action) for p in pages for k in p.keys} - {None}
        return names - {pages[0].name}

    def _in_folder(self) -> bool:
        pages = self.cfg.pages
        return 0 < self.page_index < len(pages) \
            and pages[self.page_index].name in self._folder_names()

    def _active_by_pos(self) -> "dict[int, KeyConfig]":
        """Position -> key map for the active page (clamping the index). Inside
        a folder, position 0 is the back key and the strip screens the folder
        has no entry for show the main page's."""
        if not self.cfg.pages:
            return {}
        self.page_index = max(0, min(self.page_index, len(self.cfg.pages) - 1))
        by_pos = {k.position: k for k in self.cfg.pages[self.page_index].keys}
        if self._in_folder():
            main = {k.position: k for k in self.cfg.pages[0].keys}
            for pos in STRIP_CONTROLS:
                if pos not in by_pos and pos in main:
                    by_pos[pos] = main[pos]
            by_pos[0] = back_key()
        if self._answer is not None:        # the answer page covers the grid
            by_pos = {pos: k for pos, k in by_pos.items() if pos >= self._answer.cells}
        return by_pos

    def _show_page(self, idx: int) -> bool:
        """Make page ``idx`` the active one; False if it already is. The
        caller draws it."""
        if idx == self.page_index:
            return False
        self._drop_answer("page change")
        self.page_index = idx
        self.by_pos = self._active_by_pos()
        self._hold_down.clear()         # a held key is gone from the new page
        self._write_state()
        self._log(f"page -> {self.cfg.pages[self.page_index].name}")
        return True

    def _switch_page(self, sd: StreamDock, action: "str | None"):
        names = [p.name for p in self.cfg.pages]
        idx = resolve_page(names, self.page_index, action, self._folder_names())
        if idx is not None and self._show_page(idx):
            self.render_all(sd)         # only the keys that differ; no blink

    def _open_folder(self, name: str) -> bool:
        """Open the folder page ``name`` (any page but the main one). False,
        changing nothing, for a missing page, main, or the page already shown."""
        names = [p.name for p in self.cfg.pages]
        if name not in names or names.index(name) == 0:
            self._log(f"  !! folder ignored: no folder page {name!r}")
            return False
        return self._show_page(names.index(name))

    def _back(self) -> bool:
        """Leave the folder shown for the page holding its folder key (else
        main). False outside a folder."""
        if not self._in_folder():
            return False
        return self._show_page(folder_back_target(self.cfg.pages,
                                                  self.cfg.pages[self.page_index].name))

    # ---- config hot-reload ---------------------------------------------------
    def _watch_signature(self):
        """Sets mode: (mtime_ns, size) of every watched file, None if missing."""
        from .sets import _folders, read_current, watched_files
        paths = watched_files(self.sets_root, self.active_folder or "")
        if self.active_folder is None:
            # nothing loaded yet: a fix to any set (or a new one) should be noticed
            paths += [self.sets_root / "sets" / f / "set.yaml" for f in _folders(self.sets_root)]
        target = read_current(self.sets_root)
        if target and target != self.active_folder:
            # a broken or not-yet-created target set must be noticed when fixed
            paths.append(self.sets_root / "sets" / target / "set.yaml")
        sig = []
        for p in paths:
            try:
                st = os.stat(p)
                sig.append((st.st_mtime_ns, st.st_size))
            except OSError:
                sig.append(None)
        return tuple(sig)

    def _config_mtime(self):
        if self.sets_root is not None:
            return self._watch_signature()
        if self.config_path is None:
            return None
        try:
            return os.stat(self.config_path).st_mtime
        except OSError:
            return None

    def _maybe_reload_config(self, sd: StreamDock, now: float, asleep: bool):
        """Poll the config file's mtime (at most every RELOAD_CHECK_SECONDS) and
        hot-apply changes. A file that fails to parse keeps the previous
        config. In sets mode the watched files are pad.yaml, current and the
        live set's set.yaml, and a bad set keeps the old config and sets
        ``last_error``."""
        if self.sets_root is not None:
            self._reload_from_sets(sd, now, asleep)
            return
        if self.config_path is None or now - self._last_reload_check < self.RELOAD_CHECK_SECONDS:
            return
        self._last_reload_check = now
        mtime = self._config_mtime()
        if mtime is None or mtime == self._cfg_mtime:
            return
        self._cfg_mtime = mtime
        new_cfg = reload_config(self.config_path, self.cfg)
        if new_cfg is self.cfg:
            self._log(f"config change ignored (parse error): {self.config_path}")
            return
        old_pages, old_index = self.cfg.pages, self.page_index
        self.cfg = new_cfg
        self._drop_answer("config reload")
        self._sync_timers()
        self.page_index = preserve_page_index(old_pages, old_index, new_cfg.pages)
        self.by_pos = self._active_by_pos()
        if not asleep:
            sd.set_brightness(self.cfg.brightness)
            self.render_all(sd)         # while asleep, the wake path re-renders
        self._write_state()
        self._log(f"config reloaded: {self.config_path}")

    def _maybe_check_theme(self, sd: StreamDock, now: float, asleep: bool):
        """Re-render when the Omarchy theme changes (polled at most every
        RELOAD_CHECK_SECONDS). While asleep the new signature is only
        remembered, because waking re-renders anyway. theme.palette() keys its
        own cache on the colors file, so there is nothing to clear here."""
        if now - self._last_theme_check < self.RELOAD_CHECK_SECONDS:
            return
        self._last_theme_check = now
        sig = theme_signature()
        if sig == self._theme_sig:
            return
        self._theme_sig = sig
        if not asleep:
            self.render_all(sd)
        self._log("theme changed")

    def _reload_from_sets(self, sd: StreamDock, now: float, asleep: bool):
        if now - self._last_reload_check < self.RELOAD_CHECK_SECONDS:
            return
        from .sets import SetError, resolve_active
        self._last_reload_check = now
        sig = self._watch_signature()
        if sig == self._cfg_mtime:
            return
        old, self._cfg_mtime = self._cfg_mtime, sig
        # watched_files lists `current` second: rewritten means picked by hand
        manual = self._pick_pending or (isinstance(old, tuple) and len(old) > 1
                                        and len(sig) > 1 and old[1] != sig[1])
        pending = self.pad.brightness if self.pad is not None and self._pad_step_at is not None \
            else None
        self.pad = self._read_pad() or self.pad
        if pending is not None and self.pad is not None:
            self.pad.brightness = pending       # a knob step not saved yet wins
        if self.pad is not None:
            self.live.set_machines(self.pad.agent_machines)
            self.live.set_ignore(self.pad.agent_ignore)
        try:
            active = resolve_active(self.sets_root)
        except SetError as e:
            self.last_error = str(e)
            self._write_state()
            self._log(f"set change ignored: {e}")
            return
        self.last_error = None
        self.last_warning = active.warning
        self.picked = active.folder
        if manual:
            self._pick_pending = False
            self._manual_app = (self._app,)
        folder, cfg, by_app = self._target_set(active.config)
        self._install_set(sd, folder, cfg, by_app, asleep)

    def _read_pad(self):
        """pad.yaml's settings, or None when it cannot be read as valid."""
        from .sets import SetError, load_pad
        try:
            return load_pad(self.sets_root)
        except SetError as e:
            self.last_error = str(e)
            _LOG.warning("%s; keeping the previous pad settings", e)
            return None

    def _target_set(self, picked_cfg: "Config | None" = None):
        """(folder, config, by_app) the pad should show: an app rule's set while
        its app has focus, else the picked set. A rule whose set is missing or
        fails to load is ignored. Raises SetError if the picked set fails."""
        from .sets import SetError, _folders, resolve_folder
        folder, by_app = pick_folder(self._rules(), self._app, self.picked,
                                     _folders(self.sets_root))
        if folder != self.picked:
            try:
                return folder, resolve_folder(self.sets_root, folder), by_app
            except SetError as e:
                self._log(f"app rule ignored: {e}")
        if picked_cfg is None:
            picked_cfg = resolve_folder(self.sets_root, self.picked)
        return self.picked, picked_cfg, None

    def _rules(self) -> "list[dict]":
        """The app rules in force: none while a set picked by hand still has
        the focused class it was picked under."""
        if self.pad is None:
            return []
        if self._manual_app is not None and self._manual_app[0] == self._app:
            return []
        return self.pad.app_rules

    def _install_set(self, sd: StreamDock, folder: str, cfg: Config,
                     by_app: "str | None", asleep: bool):
        old_pages, old_index = self.cfg.pages, self.page_index
        if self.active_folder is not None and 0 <= old_index < len(old_pages):
            self._page_by_folder[self.active_folder] = old_pages[old_index].name
        self.cfg = cfg
        self.active_folder = folder
        self.by_app = by_app
        self._drop_answer("set loaded")
        self._timer_down.clear()    # a hold across a switch must not reset the new key
        self._hold_down.clear()     # nor fire (or tap) the new set's key
        self._sync_timers()
        self._cfg_mtime = self._watch_signature()   # the watched files may differ now
        remembered = self._remembered_page(folder)
        self.page_index = remembered if remembered is not None \
            else preserve_page_index(old_pages, old_index, self.cfg.pages)
        self.by_pos = self._active_by_pos()
        if not asleep:
            self._send_brightness(sd, force=True)
            self.render_all(sd)
        self._write_state()
        self._log(f"set loaded: {folder}" + (f" (for {by_app})" if by_app else ""))

    def _remembered_page(self, folder: str) -> "int | None":
        """Index in the new config of the page <folder> was last on, if any."""
        name = self._page_by_folder.get(folder)
        for i, p in enumerate(self.cfg.pages):
            if p.name == name:
                return i
        return None

    # ---- desktop (lock, screens, night light, focused app) ---------------------
    def _brightness_target(self) -> "int | None":
        """Brightness the pad should have now; None while away (panel off)."""
        if self.pad is None:
            return self.cfg.brightness
        return effective_brightness(self.pad, self._desk)

    def _send_brightness(self, sd: StreamDock, force: bool = False):
        target = self._brightness_target()
        if target is not None and (force or target != self._sent_brightness):
            sd.set_brightness(target)
            self._sent_brightness = target

    def _follow_app(self, sd: StreamDock, asleep: bool):
        """The settled focused class changed: show its rule's set or the picked one."""
        from .sets import SetError, _folders
        if self.picked is None:
            return                  # nothing loads at all; the reload path recovers
        if self._manual_app is not None and self._manual_app[0] != self._app:
            self._manual_app = None     # focus moved: the app rules are back
        folder, by_app = pick_folder(self._rules(), self._app, self.picked,
                                     _folders(self.sets_root))
        if folder == self.active_folder and by_app == self.by_app:
            return
        try:
            folder, cfg, by_app = self._target_set()
        except SetError as e:
            self.last_error = str(e)
            self._write_state()
            return
        if folder == self.active_folder:
            self.by_app = by_app
            self._write_state()
            return
        self._install_set(sd, folder, cfg, by_app, asleep)

    def _input_blocked(self) -> bool:
        """Presses run nothing while the computer is locked (whatever away_off
        says) or while the panel is off for away."""
        return self.away or self._desk.locked

    def _stop_polling(self):
        """The pad went dark (sleep, away, lock): nothing is drawn, so nothing
        is polled; render_all wants the shown kinds again on wake."""
        self.live.want(())
        self.toggles.want(())
        self.clips.drop_pending()          # no decoding for a dark pad

    def _apply_desktop(self, sd: StreamDock, now: float):
        """Apply the watcher's latest view: away (panel off, presses ignored),
        night brightness and the app-chosen set. Never raises for desktop reasons."""
        if self.watcher is None:
            return
        st = self.watcher.snapshot()
        changed = (st.available, st.night) != (self._desk.available, self._desk.night)
        self._desk = st
        if st.app != self._seen_app:
            self._seen_app, self._seen_since = st.app, now
        away = self._brightness_target() is None
        if away:
            if not self.away:
                self.away = True
                self._hold_down.clear()
                sd.sleep_display()
                self._stop_polling()          # back re-wants (render_all)
                self._sent_brightness = None
                changed = True
                self._log("away: pad off")
            if changed:
                self._write_state()
            return
        woke = self.away
        if woke:
            # Waking from away also ends a key-press sleep: the pad comes back fully.
            self.away = False
            self.asleep = False
            self.status = self.status.replace("asleep — ", "")
            sd.wake()
            changed = True
            self._log("back: pad on")
        if self._seen_app != self._app and now - self._seen_since >= self.APP_SETTLE_SECONDS:
            self._app = self._seen_app
            self._follow_app(sd, asleep=woke or self.asleep)
        if woke:
            self._send_brightness(sd, force=True)
            self.render_all(sd, full=True)
        elif not self.asleep:
            self._send_brightness(sd)
        if changed:
            self._write_state()

    # ---- press and hold ------------------------------------------------------
    @staticmethod
    def _hold_stand_in(key: KeyConfig) -> KeyConfig:
        """The key as a press of its hold: the hold fields stand in for the
        command and action (and no hold, screen or app sugar remains)."""
        return replace(key, command=key.hold_command, action=key.hold_action,
                                   app=None, live=None, hold_command=None, hold_action=None)

    @staticmethod
    def _tap_stand_in(key: KeyConfig) -> KeyConfig:
        return replace(key, hold_command=None, hold_action=None)

    def _hold_sleep_check(self, blocked: bool):
        """Pending holds die when input is blocked or away; while the pad
        sleeps only key holds die (controls still work asleep)."""
        if not self._hold_down:
            return
        if self.away or blocked:
            self._hold_down.clear()
        elif self.asleep:
            for ident in [i for i in self._hold_down if not isinstance(i, str)]:
                del self._hold_down[ident]

    def _hold_wait_ms(self, now: float, default_ms: int) -> int:
        """How long the loop may wait for input: not past the next hold."""
        due = [e[0] + self.HOLD_SECONDS - now for e in self._hold_down.values() if not e[2]]
        if not due:
            return default_ms
        return max(1, min(default_ms, int(max(0.0, min(due)) * 1000) + 1))

    def _check_holds(self, sd: StreamDock, now: float):
        """Fire each pending hold that has been down HOLD_SECONDS, once."""
        for ident, entry in list(self._hold_down.items()):
            if entry[2] or now - entry[0] < self.HOLD_SECONDS:
                continue
            entry[2] = True
            key = entry[1]
            stand_in = self._hold_stand_in(key)
            if not self._app_allows(key):       # focus moved away during the press
                if not isinstance(ident, str):
                    self._deny(sd, ident)
                continue
            if isinstance(ident, str):          # a control: no screen, no flash
                self._handle_control(stand_in)
                if not self.asleep:
                    self._send_brightness(sd)
                continue
            self.asleep, effects = plan_event(self.asleep, stand_in, True, False)
            if ident in self._rendered:
                # the press made the key white; the face coming back is the cue
                self._held.discard(ident)
                effects = effects + ["restore"]
            self._apply_effects(sd, ident, stand_in, effects)

    def _handle_control(self, ctl: KeyConfig):
        """Run a knob/round-button's command, then honour a ``set:`` or ``pad:``
        action. A ``pad:`` step reaches the device when the loop next sends
        the brightness."""
        ran = self._dispatch(ctl)
        self._refresh_toggle(ctl)
        if ctl.action and ctl.action.startswith("set:"):
            self._switch_set(ctl.action)
        elif ctl.action and ctl.action.startswith("pad:"):
            self._pad_action(ctl.action)
        elif ctl.action == AGENTS_ACTION:
            self._agents_next(after=ran)
        elif ctl.action == PEEK_ACTION:
            self._agent_peek(-1, ctl)
        elif ctl.action == ANSWER_ACTION:
            self._log(f"  !! {ANSWER_ACTION} ignored: only on a live: agent key")
        elif ctl.action and ctl.action.startswith(AGENT_TITLE_PREFIX):
            self._agent_by_title(ctl.action, after=ran)

    # ---- pad brightness from a key or the knob --------------------------------
    def _pad_action(self, action: str):
        delta = self.PAD_STEPS.get(action.strip())
        if delta is None:
            self._log(f"  !! unknown action: {action}")
            return
        self._pad_step(delta)

    def _pad_step(self, delta: int):
        """Change the pad's normal brightness by ``delta`` (clamped 0-100) in
        memory; pad.yaml is saved later by _maybe_save_pad. While night-dimmed
        the device keeps the night level, as for a brightness edit."""
        if self.pad is None:
            self._log("pad: action ignored (not running from a sets folder)")
            return
        level = max(0, min(100, self.pad.brightness + delta))
        if level == self.pad.brightness:
            return
        self.pad.brightness = level
        self.cfg.brightness = level
        self._pad_step_at = time.monotonic()

    def _maybe_save_pad(self, now: "float | None" = None):
        """Save pad: steps to pad.yaml once quiet (``now`` None: save now).
        Only the brightness changes; the rest is read back from the file so an
        outside edit is kept. The service's own write does not trigger a
        reload: the remembered signature takes the written pad.yaml, unless
        pad.yaml had changed on disk since it was last read, in which case
        the reload still happens."""
        from .sets import SetError, load_pad, save_pad
        if self._pad_step_at is None or self.pad is None:
            return
        if now is not None and now - self._pad_step_at < self.PAD_SAVE_QUIET_SECONDS:
            return
        self._pad_step_at = None
        known = self._cfg_mtime
        before = self._watch_signature()
        try:
            on_disk = load_pad(self.sets_root)
            on_disk.brightness = self.pad.brightness
            save_pad(self.sets_root, on_disk)
        except (SetError, OSError) as e:
            self._log(f"  !! cannot save pad brightness: {e}")
            return
        if isinstance(known, tuple) and known and before[0] == known[0]:
            # watched_files lists pad.yaml first
            self._cfg_mtime = (self._watch_signature()[0],) + known[1:]
        self._log(f"pad brightness saved: {self.pad.brightness}")

    def _switch_set(self, action: str):
        from .sets import _FOLDER_RE, write_current
        if self.sets_root is None:
            self._log("set: action ignored (not running from a sets folder)")
            return
        folder = action[len("set:"):].strip()
        if not (_FOLDER_RE.fullmatch(folder)
                and (self.sets_root / "sets" / folder / "set.yaml").is_file()):
            self.last_error = f"no such set: {folder}"
            self._log(f"  !! {self.last_error}")
            self._write_state()
            return
        try:
            write_current(self.sets_root, folder)
        except OSError as e:
            self.last_error = f"cannot switch set: {e}"
            self._log(f"  !! {self.last_error}")
            return
        self._pick_pending = True           # picked by hand: wins over app rules
        self._last_reload_check = 0.0       # reload now, not at the next poll
        self._cfg_mtime = None

    # ---- rendering ---------------------------------------------------------
    def _key_image(self, key: KeyConfig, key_px: int = KEY_PX,
                   nudge_x: float = 0.0, nudge_y: float = 0.0,
                   timer: "TimerState | None" = None, agents_phase: int = 0,
                   clip_frame=_FRAME_NOW):
        """One key's picture as the loop draws it. An animation key shows
        ``clip_frame``; left out, the frame it should show now (if decoded)."""
        if clip_frame is _FRAME_NOW:
            clip_frame = self._anim_frame(key.position, key, key_px, time.monotonic())[1] \
                if key.animation else None
        if key.live == "timer" and key.position in STRIP_CONTROLS:
            key = self._strip_timer_as_face(key)
        live = self._live_values
        if key.live in ("agents", "agent"):
            live = replace(live, agents_phase=agents_phase)
        return key_image(key, self.cfg.base_dir, self.cfg.style, key_px, nudge_x, nudge_y,
                         live=live, timer=timer, clip_frame=clip_frame)

    def render_all(self, sd: StreamDock, full: bool = False):
        """Draw the active page. ``full`` clears the whole pad first (first
        start, wake). Otherwise only positions whose picture differs from what
        is already on the pad are sent, and positions that became blank are
        cleared one by one, so a set or page change does not blink."""
        old = {} if full else self._rendered
        self._live_values = self.live.snapshot()
        toggle_keys = self._toggle_keys(sd)
        states = self._toggle_states()
        timer_keys = self._timer_keys(sd)
        agents_keys = self._agents_keys(sd)
        frames: "dict[int, tuple]" = {}
        now, tnow = time.monotonic(), timer_clock()
        anim_keys = self._anim_keys(sd)
        self._restart_clips(anim_keys, now)
        shown = {(self._anim_path(k), sd.profile.key_px) for k in anim_keys.values()}
        self.clips.pin(shown)               # the page's clips are never evicted
        self.clips.drop_pending(keep=shown)
        if full:
            sd.clear_all()
            self.mirror.clear_all()
            self._mirror_pending.clear()
            self._held.clear()          # the flash is gone; a missed release must not stick
            self._denied.clear()
        cal_x, cal_y = DISPLAY_CAL
        key_px = sd.profile.key_px
        new: "dict[int, Image.Image]" = {}
        for pos, key in sorted(self.by_pos.items()):
            if not sd.has_screen(pos):
                continue      # screenless buttons can still have a command
            timer = self._timer_state(pos, key, tnow) if pos in timer_keys else None
            agents = self._agents_frame(now, key) if pos in agents_keys else None
            anim = self._anim_frame(pos, key, key_px, now) if pos in anim_keys else None
            img = self._key_image(key, key_px=key_px, nudge_x=cal_x, nudge_y=cal_y,
                                  timer=timer, agents_phase=agents[-1] if agents else 0,
                                  clip_frame=anim[1] if anim else _FRAME_NOW)
            if anim is not None:
                frames[pos] = anim[0]
            if img is None:
                continue
            if timer is not None:
                frames[pos] = self._timer_frame(timer)
            elif agents is not None:
                frames[pos] = agents
                self._note_agent_shown(pos, key)
            if pos in toggle_keys:
                img = self._toggle_face(img, key, states.get(toggle_keys[pos]))
            new[pos] = img
            if not _same_picture(old.get(pos), img) and pos not in self._held:
                self._show(sd, pos, img)        # a held key gets it on release
                if pos in frames:
                    self._frame_sent_at[pos] = now
        for pos, img in self._answer_faces(sd).items():
            new[pos] = img
            if not _same_picture(old.get(pos), img) and pos not in self._held:
                self._show(sd, pos, img)
        for pos in sorted(set(old) - set(new)):
            self._clear(sd, pos)
        self._rendered = new
        self._frame_shown = frames
        self._agent_shown = {pos: pane for pos, pane in self._agent_shown.items()
                             if pos in new and pos in self.by_pos
                             and self.by_pos[pos].live == "agent"}
        self._live_shown = {pos: live_fields(key.live, self._live_values)
                            for pos, key in self._live_keys(sd).items() if pos in new}
        self._toggle_shown = {pos: states.get(kind)
                              for pos, kind in toggle_keys.items() if pos in new}
        wanted = {toggle_keys[pos] for pos in self._toggle_shown}
        self.toggles.want(wanted)
        live_kinds = {key.live for key in self._live_keys(sd).values()}
        if "mute" in wanted:
            live_kinds.add("volume")        # mute comes from the volume listener
        if self._answer is not None or self._set_answers():
            live_kinds.add("agent_asks")    # the yes/no menus an answer key opens
        self.live.want(live_kinds)

    def _live_keys(self, sd: StreamDock) -> "dict[int, KeyConfig]":
        """Positions on the active page drawn as live screens from the live
        sources (timers are drawn by _animate, agents screens are redrawn by
        it too)."""
        return {pos: key for pos, key in self.by_pos.items()
                if key.live in LIVE_KINDS and key.live != "timer" and not key.image and not key.animation
                and sd.has_screen(pos)}

    def _update_live(self, sd: StreamDock):
        """Redraw the live screens whose value changed since their last picture.
        Only changed pictures are sent; a key held down keeps its flash and gets
        the new picture on release."""
        live_keys = self._live_keys(sd)
        if not live_keys:
            return
        self._live_values = values = self.live.snapshot()
        cal_x, cal_y = DISPLAY_CAL
        for pos, key in sorted(live_keys.items()):
            if key.live in ("agents", "agent"):
                continue            # animated: drawn by _animate
            fields = live_fields(key.live, values)
            if pos in self._live_shown and self._live_shown[pos] == fields:
                continue
            self._live_shown[pos] = fields
            img = self._key_image(key, key_px=sd.profile.key_px, nudge_x=cal_x, nudge_y=cal_y)
            if img is None or _same_picture(self._rendered.get(pos), img):
                continue
            self._rendered[pos] = img
            if pos not in self._held:
                self._show(sd, pos, img)

    # ---- timer keys ------------------------------------------------------------
    def _timer_keys(self, sd: StreamDock) -> "dict[int, KeyConfig]":
        """Positions on the active page drawn as timers. Strip screens cannot
        be pressed, so a timer there is ignored (drawn as a plain face)."""
        return {pos: key for pos, key in self.by_pos.items()
                if key.live == "timer" and not key.image and not key.animation and sd.has_screen(pos)
                and pos not in STRIP_CONTROLS}

    def _strip_timer_as_face(self, key: KeyConfig) -> KeyConfig:
        """A ``live: timer`` on a strip screen, drawn as if it had no live
        kind (logged once per set and position)."""
        mark = (self.active_folder, key.position)
        if mark not in self._strip_timer_logged:
            self._strip_timer_logged.add(mark)
            self._log(f"  !! timer ignored on strip screen {key.position} "
                      "(it cannot be pressed)")
        return replace(key, live=None)

    def _timer_id(self, pos: int, key: KeyConfig) -> tuple:
        """The timer table's id for a shown key: (set folder, page, position).
        A main-page strip screen shown inside a folder keeps the main page's."""
        pages = self.cfg.pages
        if not pages:
            return (self.active_folder or "", "", pos)
        page = pages[self.page_index]
        if not any(k is key for k in page.keys):
            page = pages[0]
        return (self.active_folder or "", page.name, pos)

    def _sync_timers(self):
        """The active set was (re)loaded: forget its timers whose key is gone,
        is no timer any more or has a new length, and note every timer's label."""
        folder = self.active_folder or ""
        lengths = {}
        for page in self.cfg.pages:
            for k in page.keys:
                if k.live == "timer" and k.position not in STRIP_CONTROLS:
                    kid = (folder, page.name, k.position)
                    lengths[kid] = timer_length(k)
                    self._timer_labels[kid] = k.label
        self.timers.sync(folder, lengths)

    def _timer_state(self, pos: int, key: KeyConfig, now: float) -> TimerState:
        """What a timer key shows now, with a done timer's flash phase."""
        st = self.timers.state(self._timer_id(pos, key), now) \
            or TimerState.idle(timer_length(key))
        if st.done:
            st = replace(st, flash_on=int(now / self.FLASH_HALF_SECONDS) % 2 == 0)
        return st

    @staticmethod
    def _timer_frame(st: TimerState) -> tuple:
        """Everything a timer face is drawn from: equal frames, equal pictures."""
        return (math.ceil(st.remaining - 1e-9), st.remaining < st.total, st.running,
                st.done, st.flash_on, st.total)

    def _check_timers(self):
        """Notify for every timer that just ended, wherever its key is (another
        page or set, or the pad asleep). Its flash shows when it is drawn."""
        for kid in self.timers.due(timer_clock()):
            label = self._timer_labels.get(kid)
            self._log(f"timer done: {'/'.join(map(str, kid))}")
            notify_done(label)

    def _animate(self, sd: StreamDock, now: float) -> "list[int]":
        """Redraw the animated keys whose frame changed: a running timer once
        a second, a done one's flash, an agents screen's spinner or pulse (or
        new counts). At most one frame per FRAME_SECONDS per key, only
        pictures that differ, never over a held key's flash. ``now`` is loop
        (monotonic) time; timer states use timer_clock(). Returns the
        positions sent."""
        sent = []
        cal_x, cal_y = DISPLAY_CAL
        tnow = timer_clock()
        keys = {pos: (key, self._timer_state(pos, key, tnow))
                for pos, key in self._timer_keys(sd).items()}
        agents_keys = self._agents_keys(sd)
        if agents_keys:
            self._live_values = self.live.snapshot()
            keys.update({pos: (key, self._agents_frame(now, key))
                         for pos, key in agents_keys.items()})
        for pos, (key, st) in sorted(keys.items()):
            if pos in self._held:
                continue            # drawn once released
            is_timer = isinstance(st, TimerState)
            frame = self._timer_frame(st) if is_timer else st
            if self._frame_shown.get(pos) == frame \
                    or now - self._frame_sent_at.get(pos, float("-inf")) < self.FRAME_SECONDS:
                continue
            self._frame_shown[pos] = frame
            img = self._key_image(key, key_px=sd.profile.key_px, nudge_x=cal_x,
                                  nudge_y=cal_y, timer=st if is_timer else None,
                                  agents_phase=0 if is_timer else frame[-1])
            if not is_timer:
                self._note_agent_shown(pos, key)
            if img is None or _same_picture(self._rendered.get(pos), img):
                continue
            self._rendered[pos] = img
            self._frame_sent_at[pos] = now
            self._show(sd, pos, img)
            sent.append(pos)
        sent += self._animate_clips(sd, now)
        self._flush_mirror(now)
        return sent

    # ---- animation keys --------------------------------------------------------
    def _animation_fps(self) -> int:
        return self.pad.animation_fps if self.pad is not None else DEFAULT_ANIMATION_FPS

    def _anim_keys(self, sd: StreamDock) -> "dict[int, KeyConfig]":
        """Positions on the active page that play an animation."""
        return {pos: key for pos, key in self.by_pos.items()
                if key.animation and sd.has_screen(pos)}

    def _anim_path(self, key: KeyConfig) -> Path:
        p = Path(key.animation)
        return p if p.is_absolute() else Path(self.cfg.base_dir) / p

    def _restart_clips(self, anim_keys: "dict[int, KeyConfig]", now: float):
        """A clip plays from when its key was first drawn on this page: keep
        the start of positions that still show the same animation."""
        starts = {}
        for pos, key in anim_keys.items():
            mark = (self.active_folder, self.page_index, key.animation)
            old = self._anim_start.get(pos)
            starts[pos] = old if old is not None and old[0] == mark else (mark, now)
        self._anim_start = starts

    def _anim_frame(self, pos: int, key: KeyConfig, key_px: int,
                    now: float) -> "tuple[tuple, Image.Image | None]":
        """(frame id, frame picture) an animation key shows now; the picture
        is None (and the id ("still",)) until its clip is decoded."""
        clip: "Clip | None" = self.clips.get(self._anim_path(key), key_px)
        if clip is None:
            return ("still",), None
        start = self._anim_start.get(pos)
        idx = clip.frame_at(now - (start[1] if start is not None else now))
        return ("anim", key.animation, idx), clip.frames[idx]

    def _anim_allowance(self, now: float) -> int:
        """How many animation frames may go out now: at most ANIMATION_BUDGET
        in any second, and spread out (a bucket refilled at the same rate)."""
        budget = self.ANIMATION_BUDGET
        while self._anim_sent and now - self._anim_sent[0] >= 1.0:
            self._anim_sent.popleft()
        if self._anim_tokens_at is not None:
            self._anim_tokens = min(budget / 4,
                                    self._anim_tokens + (now - self._anim_tokens_at) * budget)
        self._anim_tokens_at = now
        return max(0, min(int(self._anim_tokens + 1e-9), budget - len(self._anim_sent)))

    def _animate_clips(self, sd: StreamDock, now: float) -> "list[int]":
        """Send the animation keys' next frames: per key at most one per
        1/animation_fps, only when the frame changed, never over a held key's
        flash; overall within the budget, the keys that waited longest first.
        A key whose clip went away (file deleted or newly broken) gets its
        still face back, once. Notes in _anim_next when each key next wants
        a pass, for the loop's read wait."""
        anim_keys = self._anim_keys(sd)
        self._anim_next = {}
        if not anim_keys:
            return []
        key_px = sd.profile.key_px
        interval = 1.0 / self._animation_fps()
        cal_x, cal_y = DISPLAY_CAL
        sent: "list[int]" = []
        due = []
        for pos, key in anim_keys.items():
            last = self._frame_sent_at.get(pos, float("-inf"))
            if pos in self._held:
                self._anim_next[pos] = now + interval     # drawn once released
                continue
            if now - last < interval - 1e-9:
                self._anim_next[pos] = last + interval
                continue
            frame, pic = self._anim_frame(pos, key, key_px, now)
            if pic is None:
                self._anim_next[pos] = now + interval     # look again for the clip
                shown = self._frame_shown.get(pos)
                if shown is not None and shown[0] == "anim":
                    self._frame_shown[pos] = ("still",)
                    self._draw_anim(sd, pos, key, None, now, cal_x, cal_y)
                    sent.append(pos)
                continue
            if self._frame_shown.get(pos) == frame:
                start = self._anim_start.get(pos)
                clip = self.clips.get(self._anim_path(key), key_px)
                wait = clip.next_change(now - start[1]) if clip and start else interval
                self._anim_next[pos] = max(last + interval, now + min(wait, 1.0))
                continue
            due.append((last, pos, key, frame, pic))
        if not due:
            return sent
        due.sort(key=lambda d: (d[0], d[1]))
        allowed = self._anim_allowance(now)
        n = 0
        for _, pos, key, frame, pic in due:
            if n >= allowed:
                self._anim_next[pos] = now + self._anim_budget_wait(now)
                continue
            self._frame_shown[pos] = frame
            self._anim_next[pos] = now + interval
            if self._draw_anim(sd, pos, key, pic, now, cal_x, cal_y):
                self._anim_sent.append(now)
                self._anim_tokens -= 1
                n += 1
                sent.append(pos)
        return sent

    def _draw_anim(self, sd: StreamDock, pos: int, key: KeyConfig,
                   pic: "Image.Image | None", now: float, cal_x: float, cal_y: float) -> bool:
        """Draw an animation key with frame ``pic`` (None: its still face),
        dimmed while its toggle is off. True if something was sent."""
        img = self._key_image(key, key_px=sd.profile.key_px, nudge_x=cal_x,
                              nudge_y=cal_y, clip_frame=pic)
        if img is None:
            if pos in self._rendered:
                del self._rendered[pos]
                self._clear(sd, pos)
                return True
            return False
        img = self._toggle_face(img, key, self._toggle_shown.get(pos))
        if _same_picture(self._rendered.get(pos), img):
            return False
        self._rendered[pos] = img
        self._frame_sent_at[pos] = now
        self._show(sd, pos, img, animated=pic is not None)
        return True

    def _anim_budget_wait(self, now: float) -> float:
        """Seconds until the budget allows another animation frame."""
        wait = max(0.0, 1.0 - self._anim_tokens) / self.ANIMATION_BUDGET
        if len(self._anim_sent) >= self.ANIMATION_BUDGET:
            wait = max(wait, self._anim_sent[0] + 1.0 - now)
        return max(wait, 0.001)

    def _loop_wait_ms(self, sd: StreamDock, now: float, default_ms: "int | None" = None) -> int:
        """How long the loop may wait for input: until the next real deadline
        (a hold, the keep-alive, the reload and theme checks, a pad.yaml save,
        a focused app settling; while awake also the next animation, timer or
        agents frame and mirror catch-up), at most LOOP_WAIT_MS, and at most
        INPUT_FOLLOW_MS for INPUT_FOLLOW_SECONDS after any input."""
        if default_ms is None:
            default_ms = self.LOOP_WAIT_MS
            if now - self._last_event_at < self.INPUT_FOLLOW_SECONDS:
                default_ms = self.INPUT_FOLLOW_MS
        wait_ms = self._hold_wait_ms(now, default_ms)
        times = [self._last_ka + self.cfg.keepalive_seconds,
                 self._last_reload_check + self.RELOAD_CHECK_SECONDS,
                 self._last_theme_check + self.RELOAD_CHECK_SECONDS]
        if self._pad_step_at is not None and self.pad is not None:   # as _maybe_save_pad
            times.append(self._pad_step_at + self.PAD_SAVE_QUIET_SECONDS)
        times += [at + DENY_SECONDS for at in self._denied.values()]
        page = self._answer
        if page is not None:
            if not page.armed:
                times.append(page.armed_at)
            if page.status == "sending":
                times.append(now + self.ANSWER_POLL_SECONDS)    # its outcome, soon
            elif page.close_at is not None:
                times.append(page.close_at)
            else:
                times.append(page.last_press + ANSWER_IDLE_SECONDS)
        if self._seen_app != self._app and not self.away:
            # settled on the next pass; away, nothing follows the app, so a
            # past deadline must not cut every wait to 1 ms
            times.append(self._seen_since + self.APP_SETTLE_SECONDS)
        if not (self.asleep or self.away):
            if self._anim_keys(sd):
                times.append(min(self._anim_next.values(), default=now))
            times += [self._mirror_at.get(slot, now) + self.MIRROR_ANIMATION_SECONDS
                      for slot in self._mirror_pending]
            frame = self._frame_wait(sd, now)
            if frame is not None:
                times.append(now + frame)
        ms = math.ceil((min(times) - now) * 1000 - 1e-6)
        return max(1, min(wait_ms, ms))

    def _frame_wait(self, sd: StreamDock, now: float) -> "float | None":
        """Seconds until a timer or agents face shown changes by itself: a
        running timer's next whole second, a done one's flash, a moving agents
        face's next step. None when none of them moves."""
        waits = []
        tnow = timer_clock()
        for pos, key in self._timer_keys(sd).items():
            st = self._timer_state(pos, key, tnow)
            if st.done:
                waits.append(self.FLASH_HALF_SECONDS - tnow % self.FLASH_HALF_SECONDS)
            elif st.running:
                waits.append(st.remaining - math.ceil(st.remaining - 1e-9) + 1 + 0.005)
        for key in self._agents_keys(sd).values():
            if self._agents_frame(now, key)[1]:
                waits.append(self.FRAME_SECONDS - now % self.FRAME_SECONDS)
        return min(waits) if waits else None

    def _timer_release(self, sd: StreamDock, pos: int, key: KeyConfig):
        """A timer key was released: a press held TIMER_HOLD_SECONDS resets it,
        a shorter one starts or pauses it; either one stops a done timer's
        flash. The new face is what the release restores."""
        down_at = self._timer_down.pop(pos, None)
        if down_at is None:
            return                  # its press woke the pad (or was not seen)
        kid, seconds = self._timer_id(pos, key), timer_length(key)
        self._timer_labels[kid] = key.label
        self._check_timers()        # a timer that just hit zero is done (and notified)
        tnow = timer_clock()
        st = self.timers.state(kid, tnow)
        if st is not None and st.done:
            self.timers.ack(kid)
        elif tnow - down_at >= self.TIMER_HOLD_SECONDS:
            self.timers.hold(kid, seconds, tnow)
        else:
            self.timers.press(kid, seconds, tnow)
        if pos not in self._rendered:
            return
        st = self._timer_state(pos, key, tnow)
        cal_x, cal_y = DISPLAY_CAL
        img = self._key_image(key, key_px=sd.profile.key_px, nudge_x=cal_x, nudge_y=cal_y,
                              timer=st)
        if img is not None:
            self._rendered[pos] = img
            self._frame_shown[pos] = self._timer_frame(st)
            self._frame_sent_at[pos] = time.monotonic()

    # ---- agents screens --------------------------------------------------------
    def _agents_keys(self, sd: StreamDock) -> "dict[int, KeyConfig]":
        """Positions on the active page drawn as agents or agent screens."""
        return {pos: key for pos, key in self.by_pos.items()
                if key.live in ("agents", "agent") and not key.image and not key.animation
                and sd.has_screen(pos)}

    def _agents_frame(self, now: float, key: KeyConfig) -> tuple:
        """Everything an agents (or agent) face is drawn from (equal frames,
        equal pictures): the counts (the slot's agent), how it moves, and its
        animation phase, which steps once per FRAME_SECONDS while it moves and
        stays 0 while still."""
        values = self._live_values
        if key.live == "agent":
            info = slot_agent(values.agent_list, key.agent_slot or 1)
            motion = agent_motion(info)
            asking = bool(info and values.asks and info.pane in values.asks)   # the "?" badge
            shows = (values.agent_list is None, info, asking)    # "--" and "—" differ; info has its machine tag
        else:
            motion = agents_motion(values.agents)
            shows = live_fields("agents", values)
        phase = int(now / self.FRAME_SECONDS) % AGENT_STEPS if motion else 0
        return (shows, motion, phase)

    def _note_agent_shown(self, pos: int, key: KeyConfig) -> None:
        """Remember the pane an agent key at ``pos`` is drawn with."""
        if key.live == "agent":
            info = slot_agent(self._live_values.agent_list, key.agent_slot or 1)
            self._agent_shown[pos] = (info.pane or None) if info else None

    def _agent_press(self, pos: int, key: KeyConfig) -> "threading.Thread | None":
        """Jump to the agent an agent key shows: the pane it was last drawn
        with while herdr still has it, else its slot's agent in a fresh
        snapshot (asked for in a thread when the latest reply is stale).
        herdr focuses the pane, then the herdr terminal comes up. An empty
        slot (or herdr unreadable) jumps nowhere; a press while a jump is
        still running is dropped."""
        busy = self._agent_thread
        if busy is not None and busy.is_alive():
            logging.getLogger(__name__).debug(
                "agent press ignored: the previous jump is still running")
            return busy
        shown = self._agent_shown.get(pos)
        text = self.live.agents_text()
        slot = key.agent_slot or 1

        def jump():
            pane = agent_slot_target(text if text is not None else self.live.read_agents(),
                                     shown, slot)
            if not pane:
                self._log(f"  agent slot {slot}: no agent")
                return
            self._agent_jump = (pane, time.monotonic())
            argv = agent_jump_argv(pane)
            self._debug(f"  -> {argv[-1]}")
            try:
                _launch_detached(argv)
            except OSError as e:
                self._log(f"  !! agent jump failed: {e}")
        thread = threading.Thread(target=jump, name="agent-press", daemon=True)
        self._agent_thread = thread
        thread.start()
        return thread

    def _warnings_press(self) -> None:
        """Jump to the first agent the warnings screen counts (herdr focuses
        it, then the herdr terminal comes up); none warning: nothing happens."""
        warnings = self.live.snapshot().warnings
        if not warnings:
            self._log("  warnings: none")
            return
        argv = agent_jump_argv(warnings[0])
        self._debug(f"  -> {argv[-1]}")
        try:
            _launch_detached(argv)
        except OSError as e:
            self._log(f"  !! agent jump failed: {e}")

    def _agents_next(self, after: "threading.Event | None" = None) -> threading.Thread:
        """Jump to the next agent waiting on you: herdr focuses its pane, then
        the herdr terminal comes up (just the terminal when none is waiting
        or herdr cannot be read). Uses the live source's latest herdr reply;
        without a fresh one herdr is asked, in a thread, so the pad loop never
        waits. A pane jumped to moments ago counts as focused, so quick
        presses step through the panes before herdr's reply catches up.
        A press while the previous jump is still running is dropped. With
        ``after`` (the key's command) the jump waits for it to end, at most
        COMMAND_FIRST_SECONDS, so what it types lands in the pane it was for."""
        busy = self._agent_thread
        if busy is not None and busy.is_alive():
            logging.getLogger(__name__).debug(
                "agents:next ignored: the previous jump is still running")
            return busy
        text = self.live.agents_text()
        last = self._agent_jump
        skip = last[0] if last and time.monotonic() - last[1] < self.AGENT_JUMP_SECONDS \
            else None

        def jump():
            if after is not None:
                after.wait(COMMAND_FIRST_SECONDS)
            pane = next_agent(text if text is not None else self.live.read_agents(), skip)
            if pane:
                self._agent_jump = (pane, time.monotonic())
            argv = agent_jump_argv(pane)
            self._debug(f"  -> {argv[-1]}")
            try:
                _launch_detached(argv)
            except OSError as e:
                self._log(f"  !! agent jump failed: {e}")
        thread = threading.Thread(target=jump, name="agents-next", daemon=True)
        self._agent_thread = thread
        thread.start()
        return thread

    def _agent_by_title(self, action: str,
                        after: "threading.Event | None" = None) -> "threading.Thread | None":
        """``agent:<machine label>:<title glob>``: jump to the first pane on
        that machine whose title matches, as a press on its agent key would
        (ignored agents included). None found: a notification says so. Waits
        for ``after`` like _agents_next; a press during a jump is dropped."""
        label, sep, glob = action[len(AGENT_TITLE_PREFIX):].partition(":")
        label, glob = label.strip(), glob.strip()
        if not sep or not label or not glob:
            self._log(f"  !! bad action {action!r} (agent:<machine>:<title glob>)")
            return None
        busy = self._agent_thread
        if busy is not None and busy.is_alive():
            logging.getLogger(__name__).debug(
                "%s ignored: the previous jump is still running", action)
            return busy
        text = self.live.agents_text(include_ignored=True)

        def jump():
            if after is not None:
                after.wait(COMMAND_FIRST_SECONDS)
            snap = text if text is not None else self.live.read_agents(include_ignored=True)
            pane = find_agent(snap, label, glob)
            if not pane:
                self._log(f"  {action}: no pane")
                launch.notify(f"No pane matching {glob} on {label}", app=launch.NOTIFY_APP)
                return
            self._agent_jump = (pane, time.monotonic())
            argv = agent_jump_argv(pane)
            self._debug(f"  -> {argv[-1]}")
            try:
                _launch_detached(argv)
            except OSError as e:
                self._log(f"  !! agent jump failed: {e}")
        thread = threading.Thread(target=jump, name="agent-title", daemon=True)
        self._agent_thread = thread
        thread.start()
        return thread

    def _agent_peek(self, pos: int, key: KeyConfig) -> "threading.Thread | None":
        """``agents:peek``: a notification with the last lines of the agent
        the key's slot shows (read off the loop, at most PEEK_TIMEOUT). An
        empty slot says "No agent here"; a pane that cannot be read says
        "<tag> not answering"."""
        info = slot_agent(self._live_values.agent_list, key.agent_slot or 1)
        if info is None or not info.pane:
            launch.notify("No agent here", app=launch.NOTIFY_APP)
            return None
        tag = info.machine or "local"
        name = info.title or info.kind or info.pane

        def peek():
            lines = peek_text(self.live.read_pane(info.pane))
            if lines is None:
                launch.notify(f"{tag} not answering", app=launch.NOTIFY_APP)
            else:
                launch.notify(f"{tag} \u00b7 {name}", lines or None, app=launch.NOTIFY_APP)
        thread = threading.Thread(target=peek, name="agent-peek", daemon=True)
        thread.start()
        return thread

    # ---- the answer page (agents:answer) ------------------------------------------
    def _set_answers(self) -> bool:
        """True when the active set has an answer key (its menus are read then)."""
        return any(k.live == "agent" and k.action == ANSWER_ACTION
                   for p in self.cfg.pages for k in p.keys)

    def _answer_press(self, sd: StreamDock, pos: int, key: KeyConfig) -> None:
        """An answer key was tapped: open the answer page when the agent it
        shows waits on a yes/no menu, else jump to it as a plain agent key."""
        if key.live != "agent":
            self._log(f"  !! {ANSWER_ACTION} ignored: only on a live: agent key")
            return
        values = self.live.snapshot()
        info = slot_agent(values.agent_list, key.agent_slot or 1)
        target = self._agent_shown.get(pos) or (info.pane if info else None)
        ask = (values.asks or {}).get(target) if target else None
        if ask is None:
            self._agent_press(pos, key)
            return
        self._open_answer(sd, target, ask, values)

    def _open_answer(self, sd: StreamDock, target: str, ask: Ask, values: LiveValues) -> None:
        """Show the answer page for ``target`` over the grid."""
        info = next((a for a in values.agent_list or () if a.pane == target), None)
        kind = ask.kind.capitalize()
        where = info.machine if info and info.machine else "this computer"
        if self._answer is not None:
            self._answer.cancelled.set()
        now = time.monotonic()
        # Yes/No wait ANSWER_ARM_SECONDS: a second tap (or a bounce of the
        # opening one) must not answer a question not seen yet
        self._answer = AnswerPage(target=target, ask=ask, header=f"{kind} \u00b7 {where}",
                                  cells=sd.layout.rows * sd.layout.cols,
                                  last_press=now, armed_at=now + ANSWER_ARM_SECONDS)
        self._hold_down.clear()             # a held key is under the page now
        self._timer_down.clear()            # ... and its release never reaches it
        self.by_pos = self._active_by_pos()
        self._log(f"answer page: {target}")
        self.render_all(sd)

    def _drop_answer(self, why: str) -> bool:
        """Forget the answer page (nothing is sent); the caller draws. False
        when none was open."""
        page = self._answer
        if page is None:
            return False
        page.cancelled.set()                # a Yes/No still reading sends nothing
        self._answer = None
        self.by_pos = self._active_by_pos()
        self._log(f"answer page closed ({why})")
        return True

    def _close_answer(self, sd: StreamDock, why: str) -> None:
        if self._drop_answer(why) and not (self.asleep or self.away):
            self.render_all(sd)

    def _answer_input(self, sd: StreamDock, pos: int, down: bool, now: float) -> None:
        """A grid key while the answer page is open: Yes / No / Open / Back
        act on the press (with the usual white flash); every other key does
        nothing."""
        page = self._answer
        if not down:
            if pos in self._held:
                self._held.discard(pos)
                if pos in self._rendered:
                    self._show(sd, pos, self._rendered[pos])
            return
        spots = answer_positions(sd.layout)
        role = {spots.yes: "yes", spots.no: "no", spots.open: "open",
                spots.back: "back"}.get(pos)
        if role is None:
            return
        page.last_press = now
        if role in ("yes", "no") and (page.status in ("sending", "answered")
                                      or now < page.armed_at):
            return                          # one answer at a time, none before armed
        if sd.has_screen(pos):
            self._held.add(pos)
            self._fill(sd, pos, (255, 255, 255))
        if role == "back":
            self._close_answer(sd, "back")
        elif role == "open":
            argv = agent_jump_argv(page.target)
            self._debug(f"  -> {argv[-1]}")
            try:
                _launch_detached(argv)
            except OSError as e:
                self._log(f"  !! agent jump failed: {e}")
            self._close_answer(sd, "open")
        else:
            self._answer_send(sd, page, role == "yes")

    def _answer_send(self, sd: StreamDock, page: AnswerPage, yes: bool) -> None:
        """Yes/No: in a thread, read the pane again and send the answer only
        if it still shows the same menu (same fingerprint). The loop applies
        the outcome (_answer_tick)."""
        ask, target = page.ask, page.target
        key = ask.yes if yes else ask.no

        def send():
            try:
                fresh = self.live.read_ask(target)
            except AskReadError:
                page.result = "unreachable"
                return
            except Exception as e:  # noqa: BLE001 -- never kills the page
                self._log(f"  !! answer read failed: {e}")
                page.result = "unreachable"
                return
            if fresh is None or fresh.fingerprint != ask.fingerprint:
                page.result = "answered"
            elif page.cancelled.is_set():
                page.result = "cancelled"
            else:
                ok = self.live.send_answer(target, key)
                self._log(f"  answer {target}: {key}" + ("" if ok else " (not sent)"))
                page.result = "sent" if ok else "unreachable"
        page.status = "sending"
        page.result = None
        page.thread = threading.Thread(target=send, name="agent-answer", daemon=True)
        page.thread.start()
        self.render_all(sd)

    def _answer_tick(self, sd: StreamDock, now: float) -> None:
        """Once a loop pass: close the page while asleep, away or locked, after
        ANSWER_IDLE_SECONDS without a press, or when "Already answered" has
        shown long enough; apply a finished Yes/No (the next agent asking, in
        slot order, gets the page; none: it closes)."""
        page = self._answer
        if page is None:
            return
        if self.asleep or self.away or self._desk.locked:
            self._close_answer(sd, "pad dark or locked")
            return
        if not page.armed and now >= page.armed_at:
            page.armed = True
            self.render_all(sd)             # Yes/No no longer dimmed
            page = self._answer
            if page is None:
                return
        result = page.result
        if page.status == "sending" and result is not None:
            page.result = None
            if result == "sent":
                values = self.live.snapshot()
                asks = values.asks or {}
                nxt = next((a.pane for a in values.agent_list or ()
                            if a.pane != page.target and a.pane in asks), None)
                if nxt is not None:
                    self._open_answer(sd, nxt, asks[nxt], values)
                else:
                    self._close_answer(sd, "answered")
                return
            page.status = result if result in ANSWER_STATUS else None
            if result == "answered":
                page.close_at = now + ANSWER_GONE_SECONDS
            self.render_all(sd)
            return
        if page.close_at is not None:
            if now >= page.close_at:
                self._close_answer(sd, "already answered")
        elif page.status != "sending":
            asks = self.live.snapshot().asks
            if asks is not None and page.target not in asks:
                self._close_answer(sd, "no longer asking")   # answered at the keyboard
            elif now - page.last_press >= ANSWER_IDLE_SECONDS:
                self._close_answer(sd, "idle")

    def _answer_faces(self, sd: StreamDock) -> "dict[int, Image.Image]":
        """The answer page's pictures by position (none while it is closed):
        the text over the area, Yes / No / Open / Back; blank keys are left out."""
        page = self._answer
        if page is None:
            return {}
        layout, key_px = sd.layout, sd.profile.key_px
        spots = answer_positions(layout)
        cal_x, cal_y = DISPLAY_CAL
        status = ANSWER_STATUS.get(page.status or "")
        mark = (page.header, page.ask.question, status, layout.cols, layout.rows, key_px,
                self._theme_sig)
        if self._answer_tiles[0] != mark:   # the text is costly to lay out
            status_rgb = _palette_rgb("red" if page.status == "unreachable" else "yellow")
            self._answer_tiles = (mark, text_tiles(
                page.header, page.ask.question, status, layout.cols, layout.rows - 1,
                key_px, header_rgb=_palette_rgb("accent"), status_rgb=status_rgb,
                nudge_x=cal_x, nudge_y=cal_y))
        faces = dict(enumerate(self._answer_tiles[1]))

        def button(label, icon, color, style):
            return render_key(label=label, icon=icon, color=_palette_rgb(color),
                              nudge_x=cal_x, nudge_y=cal_y, key_px=key_px, style=style)
        live = (lambda img: img) if page.armed else dim      # dimmed until armed
        faces[spots.yes] = live(button("Yes", None, "green", "vivid"))
        faces[spots.no] = live(button("No", None, "red", "vivid"))
        faces[spots.open] = button("Open", "terminal", "muted", self.cfg.style)
        faces[spots.back] = button("Back", "prev", "muted", self.cfg.style)
        return {pos: img for pos, img in faces.items() if sd.has_screen(pos)}

    # ---- only_if_app -----------------------------------------------------------
    def _app_allows(self, key: "KeyConfig | None") -> bool:
        """False for a key with ``only_if_app`` unless the focused window's
        class matches one of its globs (never while locked or with no window)."""
        if key is None or not key.only_if_app:
            return True
        desk = self._desk_now()
        if desk.locked:
            return False
        return app_matches(key.only_if_app, desk.app)

    def _desk_now(self) -> DesktopState:
        """The watcher's current reading, not the copy cached at the top of the
        loop pass (up to a second old): a press must be judged against the
        window that has focus now."""
        if self.watcher is not None:
            return self.watcher.snapshot()
        return self._desk

    def _deny(self, sd: StreamDock, pos: int) -> None:
        """An only_if_app key pressed in another app: a short red flash, nothing runs."""
        self._log(f"  key {pos}: not for {self._desk_now().app or 'no window'}")
        if pos not in self._rendered or not sd.has_screen(pos):
            return
        self._held.add(pos)
        self._fill(sd, pos, DENY_RGB)
        self._denied[pos] = time.monotonic()

    def _end_denials(self, sd: StreamDock, now: float) -> None:
        """Bring back the faces whose red flash has lasted DENY_SECONDS."""
        for pos, at in list(self._denied.items()):
            if now - at < DENY_SECONDS:
                continue
            del self._denied[pos]
            self._held.discard(pos)
            if pos in self._rendered and not (self.asleep or self.away):
                self._show(sd, pos, self._rendered[pos])

    # ---- toggle keys -----------------------------------------------------------
    def _toggle_kind(self, pos: int, key: KeyConfig) -> "str | None":
        """The toggle a key's picture shows: its own command's, else (a strip
        screen without a command) that of the control above it."""
        if key.toggle_file:                 # the file wins over a built-in toggle
            return file_kind(key.toggle_file)
        cmd = effective_command(key)
        if cmd is None and pos in STRIP_CONTROLS:
            ctl = self.cfg.controls.get(STRIP_CONTROLS[pos])
            cmd = effective_command(ctl) if ctl is not None else None
        return toggle_for(cmd)

    def _toggle_keys(self, sd: StreamDock) -> "dict[int, str]":
        """Position -> toggle for the screens on the active page that dim while
        their toggle is off. Live screens never dim."""
        found = {}
        for pos, key in self.by_pos.items():
            if key.live or not sd.has_screen(pos):
                continue
            kind = self._toggle_kind(pos, key)
            if kind is not None:
                found[pos] = kind
        return found

    def _toggle_states(self) -> "dict[str, bool | None]":
        """The toggle states now, after feeding in mute (volume listener) and
        night light (desktop watcher)."""
        vol = self.live.snapshot().volume
        self.toggles.set_mute(None if vol is None else vol[1])
        self.toggles.set_night(self._desk.night if self.watcher is not None
                               and self._desk.available else None)
        return self.toggles.snapshot()

    def _update_toggles(self, sd: StreamDock):
        """Redraw the toggle keys whose state turned on or off since their last
        picture. A key held down keeps its flash and gets the new picture on
        release."""
        if not self._toggle_shown:
            return
        toggle_keys = self._toggle_keys(sd)
        states = self._toggle_states()
        cal_x, cal_y = DISPLAY_CAL
        for pos in sorted(self._toggle_shown):
            kind, key = toggle_keys.get(pos), self.by_pos.get(pos)
            if kind is None or key is None:
                continue
            state = states.get(kind)
            if self._toggle_shown[pos] == state:
                continue
            self._toggle_shown[pos] = state
            img = self._key_image(key, key_px=sd.profile.key_px, nudge_x=cal_x, nudge_y=cal_y)
            if img is None:
                continue
            img = self._toggle_face(img, key, state)
            if _same_picture(self._rendered.get(pos), img):
                continue
            self._rendered[pos] = img
            if pos not in self._held:
                self._show(sd, pos, img)

    @staticmethod
    def _toggle_face(img: Image.Image, key: KeyConfig, state: "bool | None") -> Image.Image:
        """A toggle key's picture for its state (None: unknown). Normally
        dimmed while off; with ``toggle_dim: false`` the face is kept while
        off and gets a ring in the key's colour while on."""
        if key.toggle_dim:
            return dim(img) if state is False else img
        return ring(img, key.color or RING_DEFAULT) if state is True else img

    def _refresh_toggle(self, key: KeyConfig):
        """A toggle's key or control was pressed: re-read it soon."""
        kind = file_kind(key.toggle_file) if key.toggle_file else toggle_for(effective_command(key))
        if kind is not None:
            self.toggles.refresh(kind)

    # ---- drawing + mirror ----------------------------------------------------
    def _show(self, sd: StreamDock, pos: int, img: Image.Image, animated: bool = False):
        """Send a picture to the pad and the mirror; an animation frame reaches
        the mirror at most once per MIRROR_ANIMATION_SECONDS."""
        sd.set_position_image(pos, img)
        slot = sd.layout.slot(pos)
        if slot is None:
            return
        now = time.monotonic()
        if animated and now - self._mirror_at.get(slot, float("-inf")) \
                < self.MIRROR_ANIMATION_SECONDS:
            self._mirror_pending[slot] = img    # written once the throttle allows
            return
        self._mirror_pending.pop(slot, None)
        self._mirror_at[slot] = now
        self.mirror.show(slot, img)

    def _flush_mirror(self, now: float):
        """Write the animation frames the mirror throttle held back, once due."""
        for slot, img in list(self._mirror_pending.items()):
            if now - self._mirror_at.get(slot, float("-inf")) >= self.MIRROR_ANIMATION_SECONDS:
                del self._mirror_pending[slot]
                self._mirror_at[slot] = now
                self.mirror.show(slot, img)

    def _clear(self, sd: StreamDock, pos: int):
        sd.clear_position(pos)
        slot = sd.layout.slot(pos)
        if slot is not None:
            self._mirror_pending.pop(slot, None)
            self.mirror.clear(slot)

    def _fill(self, sd: StreamDock, pos: int, rgb: "tuple[int, int, int]"):
        sd.set_position_color(pos, rgb)
        slot = sd.layout.slot(pos)
        if slot is not None:
            self._mirror_pending.pop(slot, None)
            self.mirror.fill(slot, rgb, sd.profile.key_px)

    def _set_name(self) -> "str | None":
        if self.sets_root is None or self.active_folder is None:
            return None
        from .sets import _read_name, _sets_dir
        try:
            return _read_name(_sets_dir(self.sets_root) / self.active_folder)
        except OSError:      # must never look like device loss to run()
            return self.active_folder

    def _write_state(self, **fields):
        """Publish the pad state; ``connected``/``asleep``/``firmware`` may be
        passed to update the remembered value first."""
        if "connected" in fields and fields["connected"] != self.connected:
            self.connected_since = time.time() if fields["connected"] else None
        for k in ("connected", "asleep", "firmware"):
            if k in fields:
                setattr(self, k, fields[k])
        pages = self.cfg.pages
        page = pages[min(self.page_index, len(pages) - 1)].name if pages else ""
        self.mirror.state(
            connected=self.connected, asleep=self.asleep, set=self.active_folder,
            set_name=self._set_name(), page=page, firmware=self.firmware,
            connected_since=self.connected_since, service_started=self.service_started,
            error=self.last_error, warning=self.last_warning,
            picked=self.picked, by_app=self.by_app, away=self.away,
            night=self._desk.night,
            desktop="ok" if self._desk.available else "unavailable")

    def _note_input(self, control: str, now: float) -> None:
        """Publish the latest control press/turn so the window can animate it.
        Rate-limited (0.05 s, on the monotonic clock) so a fast knob spin
        does not flood the mirror."""
        if now - self._last_input < 0.05:
            return
        self._last_input = now
        self.mirror.state(input={"id": control, "at": time.time()})

    # ---- actions -----------------------------------------------------------
    def _dispatch(self, key: KeyConfig) -> "threading.Event | None":
        """Start the key's command; the returned event is set once it has
        exited (None: no command), so an action after it can wait for it."""
        cmd = effective_command(key)
        if not cmd:
            return None
        self._debug(f"  -> {cmd}")
        done = threading.Event()
        try:
            launch.spawn(cmd, done=done)
        except Exception as e:      # noqa: BLE001
            self._log(f"  !! command failed: {e}")
            return None
        self.toggles.refresh_all()  # any command may have switched a toggle
        return done

    # ---- loop --------------------------------------------------------------
    def _load_env(self):
        """Load KEY=VALUE lines from cfg.env_file into os.environ so button
        commands (run via the shell) can reference secrets like $HA_TOKEN
        without hardcoding them in the config."""
        ef = self.cfg.env_file
        if not ef:
            return
        p = ef if os.path.isabs(ef) else str(self.cfg.base_dir / ef)
        try:
            with open(p) as f:
                for line in f:
                    line = line.strip()
                    if not line or line.startswith("#") or "=" not in line:
                        continue
                    k, v = line.split("=", 1)
                    os.environ[k.strip()] = v.strip().strip('"').strip("'")
        except FileNotFoundError:
            self._log(f"env_file not found: {p}")

    def run(self):
        """Run forever, reconnecting if the device disappears. Ctrl-C to stop."""
        self._load_env()
        self._write_state(connected=False)
        try:
            while True:
                try:
                    self._find_pad()
                    self._run_session()
                    return  # clean Ctrl-C exit
                except KeyboardInterrupt:       # Ctrl-C or SIGTERM outside a session
                    return
                except NoPadFound:
                    self.status = "device not found — retrying"
                    self._write_state(connected=False)
                    if not self._told_no_pad:   # say it once, not every 2 s
                        self._log("no pad found; waiting for one to be plugged in")
                        self._told_no_pad = True
                except (DeviceNotFound, OSError) as e:
                    self.status = "device not found — retrying"
                    self._write_state(connected=False)
                    self._log(f"device unavailable ({e}); retrying in "
                              f"{self.RETRY_SECONDS:g}s...")
                try:
                    _sleep(self.RETRY_SECONDS)
                except KeyboardInterrupt:       # SIGTERM while waiting
                    return
        finally:
            # Stopped or crashed: About must not keep "running for 3 h".
            with launch.ignoring_interrupts():
                self.service_started = None
                self._write_state(connected=False)

    def _find_pad(self):
        """When searching, look for an attached pad and open its ids; none
        there raises NoPadFound so run() waits and tries again."""
        if not self._search:
            return
        found = find_device()
        if not found:
            raise NoPadFound("no pad found")
        self.vid, self.pid = found
        self._told_no_pad = False                # say it again if it goes away

    def _control_name(self, key_id: int) -> "str | None":
        """The control a report id is, with the knob's turns swapped when
        pad.yaml says ``knob_reverse: true`` (so every set follows)."""
        control = CONTROL_IDS.get(key_id)
        if control in ROTARY and self.pad is not None and self.pad.knob_reverse:
            return "knob_ccw" if control == "knob_cw" else "knob_cw"
        return control

    def _apply_effects(self, sd: StreamDock, pos: int, key: KeyConfig, effects: "list[str]"):
        """Carry out the effects plan_event chose for the key at ``pos``. An
        agent jump after the key's command waits for the command to end."""
        ran = None
        for eff in effects:
            if eff == "wake":
                sd.wake()
                self._send_brightness(sd, force=True)
                self.render_all(sd, full=True)                  # buttons back
                self._write_state(asleep=False)
                self.status = self.status.replace("asleep — ", "")
                self._log("woke")
            elif eff == "sleep":
                self._hold_down.clear()
                sd.sleep_display()                             # panel off
                self._stop_polling()                           # wake re-wants (render_all)
                self.status = "asleep — " + self.status
                self._write_state(asleep=True)
                self._log("sleeping")
            elif eff == "dispatch":
                ran = self._dispatch(key)
                self._refresh_toggle(key)
            elif eff == "page":
                self._switch_page(sd, key.action)
            elif eff == "folder":
                if self._open_folder(folder_target(key.action) or ""):
                    self.render_all(sd)
            elif eff == "back":
                if self._back():
                    self.render_all(sd)
            elif eff == "set":
                self._switch_set(key.action)
            elif eff == "pad":
                self._pad_action(key.action)
                self._send_brightness(sd)
            elif eff == "timer_down":
                self._timer_down[pos] = timer_clock()
            elif eff == "timer":
                self._timer_release(sd, pos, key)
            elif eff == "agents":
                self._agents_next(after=ran)
            elif eff == "agent":
                self._agent_press(pos, key)
            elif eff == "warnings":
                self._warnings_press()
            elif eff == "peek":
                self._agent_peek(pos, key)
            elif eff == "answer":
                self._answer_press(sd, pos, key)
            elif eff == "agent_title":
                self._agent_by_title(key.action, after=ran)
            elif eff == "hold_down":
                self._hold_down[pos] = [time.monotonic(), key, False]
            elif eff == "tap":
                entry = self._hold_down.pop(pos, None)
                if entry is not None and not entry[2] and not self._app_allows(key):
                    self._deny(sd, pos)                    # focus moved during the press
                elif entry is not None and not entry[2]:   # not woken, not held, not cleared
                    tap = self._tap_stand_in(key)
                    self.asleep, tap_effects = plan_event(self.asleep, tap, True, False)
                    self._apply_effects(sd, pos, tap, tap_effects)
            elif eff == "flash":
                if self.asleep:
                    continue                                   # panel is off
                self._held.add(pos)
                self._fill(sd, pos, (255, 255, 255))           # press flash
            elif eff == "restore":
                if pos in self._rendered and not self.asleep and pos not in self._denied:
                    self._show(sd, pos, self._rendered[pos])   # latest picture

    def _run_session(self):
        with StreamDock(self.vid, self.pid) as sd:
            sd.initialize()
            self.away = False
            self._drop_answer("new session")
            self._sent_brightness = None
            try:
                if self.watcher is not None:
                    self.watcher.start()             # checks the lock before returning
                    self._desk = self.watcher.snapshot()
                self.live.start()
                self.toggles.start()
                self._held.clear()
                bottom_defaults = bottom_button_defaults(sd.layout)
                if self._brightness_target() is None:
                    self.away = True                 # away already: panel off, nothing drawn
                    self._rendered.clear()
                    sd.sleep_display()
                    self._stop_polling()
                else:
                    self._send_brightness(sd, force=True)
                    self.render_all(sd, full=True)
                self._write_state(connected=True, asleep=False, firmware=sd.firmware_version())
                self.status = f"running — {self.firmware}, {len(self._rendered)} keys"
                self._log(f"control loop running: {len(self._rendered)} keys drawn, "
                          f"{len(self.by_pos)} configured, keep-alive every "
                          f"{self.cfg.keepalive_seconds}s. Ctrl-C to stop.")
                self._last_ka = 0.0
                while True:
                    now = time.monotonic()
                    if now - self._last_ka >= self.cfg.keepalive_seconds:
                        sd.keep_alive()          # keep alive even while asleep
                        self._last_ka = now
                    dark = self.asleep or self.away
                    self._maybe_save_pad(now)
                    self._maybe_reload_config(sd, now, dark)
                    self._maybe_check_theme(sd, now, dark)
                    self._apply_desktop(sd, now)
                    if self.watcher is not None:
                        self.watcher.set_quiet(self.asleep or self.away)
                    self._check_timers()         # timers count on while dark
                    self._answer_tick(sd, now)
                    if self.asleep or self.away:
                        self._stop_polling()     # nothing drawn, nothing polled
                    else:
                        self._update_live(sd)
                        self._update_toggles(sd)
                        self._animate(sd, now)
                    self._hold_sleep_check(self._input_blocked())
                    self._check_holds(sd, now)
                    self._end_denials(sd, now)
                    ev = sd.read_key(timeout_ms=self._loop_wait_ms(sd, now))
                    if ev is None:
                        continue
                    self._last_event_at = time.monotonic()
                    if self._input_blocked():
                        if self.away and self.watcher is not None:
                            self.watcher.poke()  # screens back? check soon
                        continue
                    key_id, down = ev
                    now = time.monotonic()
                    self._check_holds(sd, now)  # a hold that came due while waiting

                    # Knob and circular buttons share the grid's report frame
                    # but use ids outside 1..18, so they must be handled before
                    # the id is mapped to a screen position -- that mapping is
                    # what used to silently drop them.
                    control = self._control_name(key_id)
                    if control:
                        if down or control in ROTARY:
                            self._note_input(control, now)
                        if self._answer is not None:
                            continue                 # the answer page: only its keys
                        cfg_ctl = self.cfg.controls.get(control)
                        if (down or control in ROTARY) and not self._app_allows(cfg_ctl):
                            continue                 # only_if_app: not this window
                        if (cfg_ctl and control not in ROTARY
                                and (cfg_ctl.hold_command or cfg_ctl.hold_action)):
                            # press-and-hold: the press is timed, the release taps
                            if down:
                                self._hold_down[control] = [now, cfg_ctl, False]
                            else:
                                entry = self._hold_down.pop(control, None)
                                if entry is not None and not entry[2] \
                                        and self._app_allows(cfg_ctl):
                                    self._handle_control(self._tap_stand_in(cfg_ctl))
                                    if not self.asleep:
                                        self._send_brightness(sd)
                            continue
                        # A rotation detent arrives as one report with the state
                        # byte at 0; only the press-style controls have edges.
                        if cfg_ctl and (down or control in ROTARY):
                            self._handle_control(cfg_ctl)
                            if not self.asleep:
                                self._send_brightness(sd)    # a pad: step, at once
                        continue

                    pos = sd.layout.key_id_to_position(key_id)
                    if pos is None:
                        continue
                    if self._answer is not None:
                        self._answer_input(sd, pos, down, now)
                        continue
                    key = self.by_pos.get(pos) or bottom_defaults.get(pos)
                    if not down and pos in self._denied:
                        self._hold_down.pop(pos, None)
                        continue                 # the red flash ends by itself
                    if not down:
                        self._held.discard(pos)  # even when nothing is restored
                    if down and not self.asleep and not self._app_allows(key):
                        self._deny(sd, pos)      # holds are checked here too
                        continue
                    self.asleep, effects = plan_event(self.asleep, key, down,
                                                      pos in self._rendered)
                    self._apply_effects(sd, pos, key, effects)
            except KeyboardInterrupt:
                with launch.ignoring_interrupts():
                    self._log("stopping")
                    if self.cfg.clear_on_exit:
                        sd.clear_all()
                        self.mirror.clear_all()
            finally:
                with launch.ignoring_interrupts():   # a second signal must not cut this short
                    self._maybe_save_pad()           # a step not saved yet is kept
                    launch.kill_tracked()            # ffmpeg / remote polls in flight
                    # each stop is bounded: a hang must not outlast systemd's SIGKILL
                    launch.bounded(self.live.stop, STOP_STEP_SECONDS, "live.stop")
                    launch.bounded(self.toggles.stop, STOP_STEP_SECONDS, "toggles.stop")
                    if self.watcher is not None:
                        launch.bounded(self.watcher.stop, STOP_STEP_SECONDS, "watcher.stop")
                    self._write_state(connected=False)
