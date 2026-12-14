"""Command-line interface: ``streamdock <command>``.

Everything here is a thin wrapper over the same public API you can import:
``from streamdock import StreamDock``.
"""
from __future__ import annotations

import json
import os
import subprocess
import sys
from dataclasses import asdict, replace
from datetime import datetime
from pathlib import Path
from typing import Optional
from xml.sax.saxutils import escape

import typer
import yaml
from PIL import Image
from typer.core import TyperCommand

from . import __version__
from ._color import parse_color as _parse_color
from .control import DISPLAY_CAL, key_from_dict, key_image
from .desktop import list_window_classes
from .device import PID, SYSFS_USB, VID, DeviceNotFound, StreamDock, find_device, usb_info
from .live import LIVE_KINDS, SAMPLE_VALUES
from .profile import HOTSPOTEK_N1
from .render import STYLES
from .sets import (
    SetError,
    SetInfo,
    clean_rules,
    create_set,
    delete_set,
    dump_set,
    duplicate_set,
    list_sets,
    load_pad,
    machines_to_list,
    migrate_toml,
    rename_set,
    save_pad,
    write_current,
    write_set,
)

app = typer.Typer(
    add_completion=False,
    help="Control a HOTSPOTEK/MiraBox-Ajazz Stream Dock macropad.",
    no_args_is_help=True,
)


def _version_cb(value: bool) -> None:
    if value:
        typer.echo(__version__)
        raise typer.Exit()


@app.callback()
def _main(version_flag: bool = typer.Option(
        False, "--version", callback=_version_cb, is_eager=True,
        help="Print the streamdock version and exit.")):
    pass


def _err(msg: str) -> "typer.Exit":
    typer.secho(msg, fg=typer.colors.RED, err=True)
    return typer.Exit(code=1)


def parse_color(s: str) -> tuple[int, int, int]:
    try:
        return _parse_color(s)
    except ValueError as e:
        raise typer.BadParameter(str(e))


# shared device options
# Left empty, the pad is found by its known ids (device.find_device); an
# explicit --vid/--pid always wins.
VidOpt = typer.Option(None, "--vid", help="USB vendor id (default: find the pad).")
PidOpt = typer.Option(None, "--pid", help="USB product id (default: find the pad).")

DEFAULT_SETS_ROOT = "~/.config/streamdock"


def _ids(vid: "int | None", pid: "int | None") -> "tuple[int, int]":
    """The ids to open: as given, else the attached pad, else the M18 default
    (so a missing pad fails with the usual "is it plugged in?" message)."""
    if vid is None and pid is None:
        return find_device() or (VID, PID)
    return (VID if vid is None else vid, PID if pid is None else pid)


def _open(vid: "int | None", pid: "int | None", init: bool = True) -> StreamDock:
    vid, pid = _ids(vid, pid)
    try:
        sd = StreamDock(vid, pid)
    except DeviceNotFound as e:
        raise _err(str(e))
    if init:
        sd.initialize()
    return sd


@app.command()
def version():
    """Print the streamdock version."""
    typer.echo(__version__)


@app.command()
def brightness(
    percent: int = typer.Argument(..., min=0, max=100, help="0-100"),
    vid: int = VidOpt, pid: int = PidOpt,
):
    """Set screen brightness (0-100)."""
    with _open(vid, pid) as sd:
        sd.set_brightness(percent)
    typer.echo(f"brightness -> {percent}%")


@app.command()
def color(
    position: int = typer.Argument(..., help="reading-order key, 0 = top-left"),
    value: str = typer.Argument(..., help="'#rrggbb' or 'r,g,b'"),
    vid: int = VidOpt, pid: int = PidOpt,
):
    """Set one key to a solid color, by reading-order position."""
    rgb = parse_color(value)
    with _open(vid, pid) as sd:
        if not sd.set_position_color(position, rgb):
            raise _err(f"position {position} has no screen (or is out of range)")
    typer.echo(f"position {position} -> rgb{rgb}")


@app.command()
def image(
    position: int = typer.Argument(..., help="reading-order key, 0 = top-left"),
    path: str = typer.Argument(..., help="image file (png/jpg/...)"),
    vid: int = VidOpt, pid: int = PidOpt,
):
    """Draw an image file onto one key."""
    with _open(vid, pid) as sd:
        if not sd.set_position_image(position, path):
            raise _err(f"position {position} has no screen (or is out of range)")
    typer.echo(f"position {position} <- {path}")


@app.command()
def clear(
    position: Optional[int] = typer.Argument(None, help="key to clear; omit for --all"),
    all_: bool = typer.Option(False, "--all", help="clear every key"),
    vid: int = VidOpt, pid: int = PidOpt,
):
    """Clear one key, or all keys with --all."""
    with _open(vid, pid) as sd:
        if all_ or position is None:
            sd.clear_all()
            typer.echo("cleared all")
        else:
            sd.clear_position(position)
            typer.echo(f"cleared position {position}")


@app.command()
def identify(vid: int = VidOpt, pid: int = PidOpt):
    """Draw each key's position number on its screen (layout sanity check)."""
    from PIL import Image, ImageDraw, ImageFont

    def _font(size: int):
        for p in ("/System/Library/Fonts/Helvetica.ttc",
                  "/System/Library/Fonts/Supplemental/Arial.ttf"):
            try:
                return ImageFont.truetype(p, size)
            except Exception:
                pass
        return ImageFont.load_default()

    with _open(vid, pid) as sd:
        key_px = sd.profile.key_px
        f = _font(round(key_px * 0.58))
        sd.set_brightness(90)
        sd.clear_all()
        for pos in range(sd.layout.key_count):
            if not sd.has_screen(pos):
                continue
            img = Image.new("RGB", (key_px, key_px),
                            (30, 90, 160) if pos < 5 else (150, 60, 30))
            d = ImageDraw.Draw(img)
            s = str(pos)
            box = d.textbbox((0, 0), s, font=f)
            w, h = box[2] - box[0], box[3] - box[1]
            d.text(((key_px - w) / 2 - box[0], (key_px - h) / 2 - box[1]),
                   s, font=f, fill="white")
            sd.set_position_image(pos, img)
    typer.echo("drew position numbers on the LCD keys")


@app.command()
def rainbow(vid: int = VidOpt, pid: int = PidOpt):
    """Paint every LCD key with a rainbow (demo)."""
    palette = [(230, 20, 20), (230, 120, 0), (220, 200, 0), (60, 200, 40),
               (30, 160, 220), (60, 60, 230), (150, 40, 220), (220, 40, 160),
               (40, 200, 160), (200, 200, 200)]
    with _open(vid, pid) as sd:
        sd.set_brightness(85)
        ci = 0
        for pos in range(sd.layout.key_count):
            if sd.set_position_color(pos, palette[ci % len(palette)]):
                ci += 1
    typer.echo("painted rainbow")


def _default_config() -> str:
    for p in ("streamdock.yaml",
              "streamdock.toml",
              os.path.expanduser("~/.config/streamdock/config.yaml"),
              os.path.expanduser("~/.config/streamdock/config.toml")):
        if os.path.exists(p):
            return p
    return "streamdock.yaml"


class _BareSets(TyperCommand):
    """`run --sets` with no value means the default sets folder (the service
    unit uses that form); typer has no optional-value options, so fill it in."""

    def parse_args(self, ctx, args):
        args = list(args)
        for i, a in enumerate(args):
            if a == "--":
                break
            if a == "--sets" and (i + 1 == len(args) or args[i + 1].startswith("-")):
                args.insert(i + 1, DEFAULT_SETS_ROOT)
                break
        return super().parse_args(ctx, args)


@app.command(cls=_BareSets)
def run(
    config: Optional[str] = typer.Argument(
        None, help="YAML/TOML config (default: ./streamdock.yaml, ./streamdock.toml, "
                   "or the same names under ~/.config/streamdock/)"),
    menubar: bool = typer.Option(False, "--menubar", help="show a macOS menu bar status icon"),
    sets: Optional[str] = typer.Option(
        None, "--sets",
        help="run from a sets folder (pad.yaml, current, sets/); without a value "
             "~/.config/streamdock. The config argument is ignored"),
    vid: int = VidOpt, pid: int = PidOpt,
):
    """Run the persistent control loop from a config file.

    Renders your configured buttons, runs each button's command on press, and
    keeps the device alive so it does not revert to its kiosk image. Edits to
    the config file hot-reload live. Ctrl-C to stop. See the example
    streamdock.yaml in the repo for the format.
    """
    import logging

    from . import control
    from .control import Runner, install_sigterm_handler, load_config
    logging.basicConfig(level=logging.INFO, format="%(levelname)s %(name)s: %(message)s")
    start = cfg = None
    if sets:
        from .sets import SetError, first_run, resolve_startup
        root = Path(sets).expanduser()
        try:
            if not list_sets(root):              # first run: something on the keys
                _folder, legacy = first_run(root)
                if legacy is not None:
                    typer.echo(f"moved {legacy} into a set", err=True)
            start = resolve_startup(root)
        except (SetError, OSError) as e:
            raise _err(f"bad sets folder: {e}")
    else:
        path = config or _default_config()
        try:
            cfg = load_config(path)
        except FileNotFoundError:
            raise _err(f"config not found: {path}")
        except Exception as e:  # noqa: BLE001
            raise _err(f"bad config: {e}")
    if not menubar:
        install_sigterm_handler()                # also ends the wait below
    if vid is not None or pid is not None:
        vid, pid = _ids(vid, pid)                # explicit ids: only these
    # else vid = pid = None: the Runner searches for a pad on every attempt,
    # publishing state.json (connected=false) while it waits.
    if start is not None:
        runner = Runner(start.config, vid, pid, sets_root=root)
    else:
        runner = Runner(cfg, vid, pid, config_path=path)
    if menubar:
        from .menubar import run_with_menubar
        run_with_menubar(runner)
    else:
        try:
            runner.run()
        except KeyboardInterrupt:
            if not control.TERM_RECEIVED:
                raise                            # Ctrl-C keeps the shell's 130
        if control.TERM_RECEIVED:
            logging.getLogger("streamdock").info("stopping")


@app.command()
def watch(vid: int = VidOpt, pid: int = PidOpt):
    """Stream button events until Ctrl-C."""
    with _open(vid, pid) as sd:
        typer.echo("watching for key events (Ctrl-C to stop)...")
        try:
            while True:
                ev = sd.read_position(timeout_ms=500)
                if ev is None:
                    continue
                pos, down = ev
                tag = "LCD" if sd.has_screen(pos) else "button"
                typer.echo(f"position {pos:>2} ({tag})  {'DOWN' if down else 'up'}")
        except KeyboardInterrupt:
            typer.echo("\nstopped")


@app.command()
def icons():
    """List the built-in icon names (use as `icon = ...` in a config)."""
    from .render import icon_names
    typer.echo("  ".join(icon_names()))


@app.command()
def icon(
    position: int = typer.Argument(..., help="reading-order key, 0 = top-left"),
    name: str = typer.Argument(..., help="icon name (see `streamdock icons`)"),
    label: Optional[str] = typer.Option(None, "--label", "-l", help="caption under the icon"),
    color: Optional[str] = typer.Option(None, "--color", "-c", help="'#rrggbb' or 'r,g,b'"),
    level: Optional[float] = typer.Option(None, "--level", help="0..1 fill for meter icons"),
    vid: int = VidOpt, pid: int = PidOpt,
):
    """Draw a built-in icon (optionally with a caption) on one key."""
    from .render import ICONS, render_key
    if name not in ICONS:
        raise _err(f"unknown icon {name!r}; see `streamdock icons`")
    rgb = None
    if color:
        try:
            rgb = _parse_color(color)
        except ValueError as e:
            raise typer.BadParameter(str(e))
    with _open(vid, pid) as sd:
        img = render_key(label=label, icon=name, color=rgb, level=level,
                         key_px=sd.profile.key_px)
        if not sd.set_position_image(position, img):
            raise _err(f"position {position} has no screen (or is out of range)")
    typer.echo(f"position {position} <- icon {name}")


# ---- LaunchAgent (macOS: run the control loop at login) --------------------
AGENT_LABEL = "com.streamdock.run"

_PLIST = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>Label</key><string>{label}</string>
  <key>ProgramArguments</key>
  <array>
{args}
  </array>
  <key>RunAtLoad</key><true/>
  <key>KeepAlive</key><true/>
  <key>ProcessType</key><string>Background</string>
  <key>StandardOutPath</key><string>{log}</string>
  <key>StandardErrorPath</key><string>{log}</string>
  <key>EnvironmentVariables</key>
  <dict>
    <key>PATH</key><string>/opt/homebrew/bin:/usr/bin:/bin:/usr/sbin:/sbin</string>
  </dict>
</dict>
</plist>
"""


def _plist_path() -> str:
    return os.path.expanduser(f"~/Library/LaunchAgents/{AGENT_LABEL}.plist")


def _streamdock_exe() -> str:
    # the console script installed next to the running interpreter
    return os.path.join(os.path.dirname(os.path.abspath(sys.executable)), "streamdock")


@app.command("install-agent")
def install_agent(
    config: Optional[str] = typer.Option(
        None, "--config", "-c", help="config to run (default: resolved like `run`)"),
    menubar: bool = typer.Option(True, "--menubar/--no-menubar",
                                 help="show a menu bar status icon while running"),
):
    """Install & start a macOS LaunchAgent that runs the control loop at login
    (and restarts it if it ever exits). Idempotent — safe to re-run."""
    if sys.platform != "darwin":
        raise _err("install-agent is macOS-only (uses launchd)")
    # a login agent has no cwd context, so default to the absolute user config,
    # not the cwd-relative example that `run` falls back to.
    default_cfg = os.path.expanduser("~/.config/streamdock/config.yaml")
    if config is None and not os.path.exists(default_cfg):
        default_cfg = os.path.expanduser("~/.config/streamdock/config.toml")
    cfg = os.path.abspath(os.path.expanduser(config or default_cfg))
    if not os.path.exists(cfg):
        raise _err(f"config not found: {cfg} (create it or pass --config)")
    exe = _streamdock_exe()
    if not os.path.exists(exe):
        raise _err(f"streamdock executable not found at {exe}")
    log = os.path.expanduser("~/.config/streamdock/agent.log")
    os.makedirs(os.path.dirname(log), exist_ok=True)
    path = _plist_path()
    os.makedirs(os.path.dirname(path), exist_ok=True)
    argv = [exe, "run", cfg] + (["--menubar"] if menubar else [])
    args = "\n".join(f"    <string>{escape(a)}</string>" for a in argv)
    with open(path, "w") as f:
        f.write(_PLIST.format(label=AGENT_LABEL, args=args, log=escape(log)))
    subprocess.run(["launchctl", "unload", path], capture_output=True)   # if already loaded
    r = subprocess.run(["launchctl", "load", "-w", path], capture_output=True, text=True)
    if r.returncode != 0:
        raise _err(f"launchctl load failed: {r.stderr.strip() or r.stdout.strip()}")
    typer.secho(f"installed + started LaunchAgent {AGENT_LABEL}", fg=typer.colors.GREEN)
    typer.echo(f"  plist : {path}")
    typer.echo(f"  runs  : {' '.join(argv)}")
    typer.echo(f"  log   : {log}")


@app.command("uninstall-agent")
def uninstall_agent():
    """Stop and remove the control-loop LaunchAgent."""
    path = _plist_path()
    if not os.path.exists(path):
        typer.echo("no LaunchAgent installed")
        return
    subprocess.run(["launchctl", "unload", "-w", path], capture_output=True)
    os.remove(path)
    typer.echo(f"removed LaunchAgent {AGENT_LABEL}")


@app.command("agent-status")
def agent_status():
    """Show whether the control-loop LaunchAgent is loaded (PID / last exit)."""
    r = subprocess.run(["launchctl", "list"], capture_output=True, text=True)
    line = next((ln for ln in r.stdout.splitlines() if AGENT_LABEL in ln), None)
    if line:
        pid = line.split("\t")[0]
        typer.echo(f"loaded ({'running, pid ' + pid if pid.isdigit() else 'not running'})")
        typer.echo(f"  {line}")
        typer.echo(f"  log: {os.path.expanduser('~/.config/streamdock/agent.log')}")
    else:
        typer.echo("not loaded  (install with: streamdock install-agent)")


# ---- commands for the Deckhand window (never open the device) --------------

DEFAULT_ROOT = DEFAULT_SETS_ROOT
RootOpt = typer.Option(DEFAULT_ROOT, "--root", help="Sets root directory.")
JsonOpt = typer.Option(False, "--json", help="Machine-readable output; errors as JSON.")


def _fail(msg: str, as_json: bool = False, **extra) -> "typer.Exit":
    if as_json:
        typer.echo(json.dumps({"error": msg, **extra}))
        return typer.Exit(code=1)
    return _err(msg)


def _root(root: str) -> Path:
    return Path(root).expanduser()


def _ok(as_json: bool) -> None:
    if as_json:
        typer.echo(json.dumps({"ok": True}))


def _out(data, as_json: bool, text: str) -> None:
    typer.echo(json.dumps(data) if as_json else text)


# What this service can do beyond the basics; the window offers a feature only
# when it is listed here.
FEATURES = ["pad-actions", "toggles", "folders", "timer", "agents", "info", "hold",
            "agent-slots", "agent-machines", "agent-warnings", "toggle-file", "animation",
            "agent_ignore", "agents_peek", "agent_jump_by_title", "only_if_app",
            "toggle_dim", "app_rule_globs", "knob_reverse", "agents_answer"]


@app.command("features")
def features_cmd(as_json: bool = JsonOpt,
                 vid: Optional[int] = typer.Option(None, "--vid", hidden=True),
                 pid: Optional[int] = typer.Option(None, "--pid", hidden=True)):
    """List the optional features this service supports. --vid/--pid are
    accepted and ignored (the installed wrapper adds --pid to every command)."""
    _out({"features": FEATURES}, as_json, "\n".join(FEATURES))


def _read_state() -> dict:
    """The service's published state.json (what the window reads); {} when
    there is none or it cannot be read."""
    from .mirror import default_live_dir
    try:
        data = json.loads((default_live_dir() / "state.json").read_text(encoding="utf-8"))
    except (OSError, ValueError, TypeError):
        return {}
    return data if isinstance(data, dict) else {}


def _number(value) -> "float | None":
    ok = isinstance(value, (int, float)) and not isinstance(value, bool)
    return value if ok else None


def _bool(value) -> "bool | None":
    return value if isinstance(value, bool) else None


def _text(value) -> "str | None":
    return value if isinstance(value, str) and value else None


def gather_info(root: Path, sysfs: Path) -> dict:
    """Everything "About this pad" shows, without opening the device: USB
    facts from sysfs, connection and firmware from the service's state.json,
    pad settings from the sets root. Anything unknown is None."""
    from .desktop import DesktopState, effective_brightness
    from .sets import _read_name, _sets_dir, read_current
    state = _read_state()
    usb = usb_info(sysfs)
    device = None if usb is None else {
        **usb,
        "firmware": _text(state.get("firmware")),
        "connected": _bool(state.get("connected")),
        "connected_since": _number(state.get("connected_since")),
    }
    try:
        pad = load_pad(root) if root.is_dir() else None   # no sets root: nothing known
    except SetError:
        pad = None
    set_name = _text(state.get("set_name"))
    if set_name is None:
        folder = read_current(root)
        try:
            set_name = _read_name(_sets_dir(root) / folder) if folder else None
        except (OSError, SetError):
            set_name = folder
    effective = None
    if pad is not None and state:
        desk = DesktopState(available=True, locked=state.get("away") is True,
                            night=state.get("night") is True)
        effective = effective_brightness(pad, desk)           # None = away, panel off
    return {
        "device": device,
        "service": {"version": __version__, "started": _number(state.get("service_started"))},
        "pad": {
            "keys": 15, "screens": 3, "buttons": 2, "knob": True,
            "key_px": HOTSPOTEK_N1.key_px,
            "set": set_name,
            "page": _text(state.get("page")),
            "brightness": pad.brightness if pad is not None else None,
            "effective_brightness": effective,
            "style": pad.style if pad is not None else None,
        },
    }


def _info_text(info: dict) -> str:
    def when(t):
        return datetime.fromtimestamp(t).strftime("%Y-%m-%d %H:%M:%S") if t else None
    dev, svc, pad = info["device"] or {}, info["service"], info["pad"]
    # connected is only None when state.json is missing or unreadable
    stopped = "pad program not running" if dev.get("connected") is None else None
    rows = [
        ("device", dev.get("product") or "no pad attached"),
        ("maker", dev.get("manufacturer")),
        ("usb id", dev.get("vid_pid")),
        ("serial", dev.get("serial")),
        ("firmware", dev.get("firmware") or stopped),
        ("usb port", dev.get("port")),
        ("usb speed", f"{dev['speed_mbps']} Mbit/s" if dev.get("speed_mbps") else None),
        ("connected", dev.get("connected") or stopped),
        ("since", when(dev.get("connected_since")) or stopped),
        ("service", f"{svc['version']}, running since {when(svc['started'])}"
         if svc["started"] else svc["version"]),
        ("layout", f"{pad['keys']} keys + {pad['screens']} small screens + "
                   f"{pad['buttons']} buttons + knob"),
        ("key image", f"{pad['key_px']}x{pad['key_px']}"),
        ("set", pad["set"]),
        ("page", pad["page"]),
        ("brightness", pad["brightness"]),
        ("now", pad["effective_brightness"]),
        ("style", pad["style"]),
    ]
    return "\n".join(f"{k:<11}: {'-' if v is None else v}" for k, v in rows)


@app.command()
def info(root: str = RootOpt, as_json: bool = JsonOpt,
         sysfs: Path = typer.Option(SYSFS_USB, "--sysfs", hidden=True),
         vid: Optional[int] = typer.Option(None, "--vid", hidden=True),
         pid: Optional[int] = typer.Option(None, "--pid", hidden=True)):
    """Show what pad is attached, since when, and how it is set up. Never
    opens the device, so it is safe while the service runs. --vid/--pid are
    accepted and ignored (the installed wrapper adds --pid to every command)."""
    data = gather_info(_root(root), sysfs)
    _out(data, as_json, _info_text(data))


@app.command("render-key")
def render_key_cmd(
    key_json: str = typer.Option(..., "--json", help="Key as a JSON object."),
    out: Path = typer.Option(..., "--out", help="PNG file to write."),
    sets: str = typer.Option(DEFAULT_ROOT, "--sets", help="Sets root (for pad.yaml's style)."),
    set_folder: Optional[str] = typer.Option(None, "--set", help="Set folder for image paths."),
    style: Optional[str] = typer.Option(None, "--style", help="Key style."),
    icon_image: Optional[Path] = typer.Option(
        None, "--icon-image", help="PNG drawn as the key's icon (overrides the JSON's icon_image; "
             "an `image` in the JSON still takes precedence)."),
    live: Optional[str] = typer.Option(
        None, "--live", help="Draw as a live screen with a sample value: "
             + ", ".join(LIVE_KINDS) + " (overrides the JSON's live)."),
    agent_slot: Optional[int] = typer.Option(
        None, "--agent-slot", min=1, help="The agent slot an agent screen shows "
             "(overrides the JSON's agent_slot)."),
    agent_machine: Optional[str] = typer.Option(
        None, "--agent-machine", help="Draw the sample agent as running on the machine "
             "with this tag (an agent screen)."),
):
    """Render one key face to a PNG, as the pad would draw it. Live screens
    are drawn with fixed sample values (an agent screen shows a sample agent
    on its `agent_slot`); an `animation` key shows its first frame (its
    still face if the file cannot be decoded)."""
    try:
        key = key_from_dict(json.loads(key_json))
    except (ValueError, TypeError, AttributeError) as e:
        raise _err(f"bad key JSON: {e}")
    if icon_image is not None:
        key.icon_image = str(icon_image)
    if live is not None:
        if live not in LIVE_KINDS:
            raise _err(f"unknown live kind '{live}' (choose from: {', '.join(LIVE_KINDS)})")
        key.live = live
    if agent_slot is not None:
        key.agent_slot = agent_slot
    root = _root(sets)
    if style is None:
        try:
            style = load_pad(root).style
        except SetError as e:
            raise _err(str(e))
    style = style.lower()
    if style not in STYLES:
        raise _err(f"unknown style '{style}' (choose from: {', '.join(STYLES)})")
    base = root / "sets" / set_folder if set_folder else Path.cwd()
    cal_x, cal_y = DISPLAY_CAL
    px = HOTSPOTEK_N1.key_px            # the pad the window previews: 128x128
    values = SAMPLE_VALUES
    if agent_machine:
        values = replace(values, agent_list=[replace(a, machine=agent_machine)
                                             for a in values.agent_list])
    first = None
    if key.animation:
        from .animation import default_cache_dir, load_first_frame
        p = Path(key.animation)
        try:
            first = load_first_frame(p if p.is_absolute() else base / p, px,
                                     default_cache_dir())
        except Exception as e:      # noqa: BLE001 - drawn still, as on the pad
            typer.echo(f"animation not drawn: {e}", err=True)
    img = key_image(key, base, style, px, cal_x, cal_y, live=values, clip_frame=first)
    if img is None:
        img = Image.new("RGBA", (px, px), (0, 0, 0, 0))
    try:
        atomic_write_bytes(out, img)
    except OSError as e:
        raise _err(f"cannot write {out}: {e}")


def atomic_write_bytes(path: Path, img: Image.Image) -> None:
    """Save a PNG via a temp file in the same directory + os.replace()."""
    tmp = path.with_name(f".{path.name}.tmp")
    try:
        img.save(tmp, format="PNG")
        os.replace(tmp, path)
    finally:
        tmp.unlink(missing_ok=True)


sets_app = typer.Typer(no_args_is_help=True, add_completion=False,
                       help="Manage sets (the window's view of the pad layouts).")
app.add_typer(sets_app, name="sets")


@sets_app.command("list")
def sets_list(root: str = RootOpt, as_json: bool = JsonOpt):
    """List sets."""
    try:
        infos = list_sets(_root(root))
    except (SetError, OSError) as e:
        raise _fail(str(e), as_json)
    _out([asdict(i) for i in infos], as_json,
         "\n".join(f"{'*' if i.live else ' '} {i.folder}  {i.name}" for i in infos))


@sets_app.command("show")
def sets_show(folder: str, root: str = RootOpt, as_json: bool = JsonOpt):
    """Print a set as a dict."""
    try:
        data = dump_set(_root(root), folder)
    except (SetError, OSError) as e:
        raise _fail(str(e), as_json)
    typer.echo(json.dumps(data) if as_json else yaml.safe_dump(data, sort_keys=False))


@sets_app.command("write")
def sets_write(folder: str, root: str = RootOpt, as_json: bool = JsonOpt):
    """Replace a set with the dict read as JSON on stdin."""
    try:
        data = json.loads(typer.get_text_stream("stdin").read())
        if not isinstance(data, dict):
            raise SetError("set data must be a JSON object")
        write_set(_root(root), folder, data)
    except (SetError, OSError, ValueError) as e:
        raise _fail(str(e), as_json)
    _ok(as_json)


@sets_app.command("activate")
def sets_activate(folder: str, root: str = RootOpt, as_json: bool = JsonOpt):
    """Make a set the live one."""
    r = _root(root)
    try:
        if folder not in {i.folder for i in list_sets(r)}:
            raise SetError(f"no such set: {folder}")
        write_current(r, folder)
    except (SetError, OSError) as e:
        raise _fail(str(e), as_json)
    _ok(as_json)


@sets_app.command("create")
def sets_create(name: str, from_folder: Optional[str] = typer.Option(None, "--from"),
                root: str = RootOpt, as_json: bool = JsonOpt):
    """Create a set, optionally copying another."""
    try:
        folder = create_set(_root(root), name, from_folder)
    except (SetError, OSError) as e:
        raise _fail(str(e), as_json)
    _out({"folder": folder}, as_json, folder)


@sets_app.command("rename")
def sets_rename(folder: str, name: str, root: str = RootOpt, as_json: bool = JsonOpt):
    """Rename a set (its folder follows the name)."""
    r = _root(root)
    before = {i.folder for i in _safe_list(r)}
    try:
        new = rename_set(r, folder, name)
    except SetError as e:
        # A partial failure happens after the rename: report where the set went.
        moved = {i.folder for i in _safe_list(r)} - before
        extra = {"folder": moved.pop()} if len(moved) == 1 else {}
        raise _fail(str(e), as_json, **extra)
    except OSError as e:
        raise _fail(str(e), as_json)
    _out({"folder": new}, as_json, new)


def _safe_list(root: Path) -> "list[SetInfo]":
    try:
        return list_sets(root)
    except (SetError, OSError):
        return []


@sets_app.command("duplicate")
def sets_duplicate(folder: str, name: str, root: str = RootOpt, as_json: bool = JsonOpt):
    """Copy a set under a new name."""
    try:
        new = duplicate_set(_root(root), folder, name)
    except (SetError, OSError) as e:
        raise _fail(str(e), as_json)
    _out({"folder": new}, as_json, new)


@sets_app.command("delete")
def sets_delete(folder: str, root: str = RootOpt, as_json: bool = JsonOpt):
    """Delete a set (not the live one)."""
    try:
        delete_set(_root(root), folder)
    except (SetError, OSError) as e:
        raise _fail(str(e), as_json)
    _ok(as_json)


@sets_app.command("pad")
def sets_pad(brightness: Optional[int] = typer.Option(None, "--brightness", help="0-100."),
             style: Optional[str] = typer.Option(None, "--style"),
             clear_on_exit: Optional[bool] = typer.Option(
                 None, "--clear-on-exit/--no-clear-on-exit",
                 help="Blank the keys when the service stops."),
             away_off: Optional[bool] = typer.Option(
                 None, "--away-off/--no-away-off",
                 help="Turn the pad off while the screen is locked or off."),
             night_dim: Optional[bool] = typer.Option(
                 None, "--night-dim/--no-night-dim",
                 help="Dim the pad while the night light is on."),
             night_brightness: Optional[int] = typer.Option(
                 None, "--night-brightness", help="Night brightness, 0-100."),
             knob_reverse: Optional[bool] = typer.Option(
                 None, "--knob-reverse/--no-knob-reverse",
                 help="Swap the knob's turn directions for every set."),
             root: str = RootOpt, as_json: bool = JsonOpt):
    """Show the whole-pad settings, after applying any given changes."""
    r = _root(root)
    try:
        pad = load_pad(r)
        changes = (brightness, style, clear_on_exit, away_off, night_dim, night_brightness,
                   knob_reverse)
        if any(c is not None for c in changes):
            if style is not None:
                if style.lower() not in STYLES:
                    raise SetError(f"unknown style '{style}' (choose from: {', '.join(STYLES)})")
                pad.style = style.lower()
            if night_brightness is not None and not 0 <= night_brightness <= 100:
                raise SetError("night brightness must be between 0 and 100")
            if brightness is not None:
                pad.brightness = max(0, min(100, brightness))
            if clear_on_exit is not None:
                pad.clear_on_exit = clear_on_exit
            if away_off is not None:
                pad.away_off = away_off
            if night_dim is not None:
                pad.night_dim = night_dim
            if night_brightness is not None:
                pad.night_brightness = night_brightness
            if knob_reverse is not None:
                pad.knob_reverse = knob_reverse
            save_pad(r, pad)
    except (SetError, OSError) as e:
        raise _fail(str(e), as_json)
    shown = dict(asdict(pad), agent_machines=machines_to_list(pad.agent_machines))
    _out(shown, as_json, "\n".join(f"{k}: {v}" for k, v in shown.items()))


@sets_app.command("rules")
def sets_rules(add: Optional[str] = typer.Option(None, "--add", help="App (window class)."),
               to: Optional[str] = typer.Option(None, "--to", help="Set folder for --add."),
               remove: Optional[str] = typer.Option(None, "--remove", help="App to forget."),
               root: str = RootOpt, as_json: bool = JsonOpt):
    """Show the app rules (app -> set), after applying any given change."""
    r = _root(root)
    try:
        pad = load_pad(r)
        rules = pad.app_rules
        if (add is None) != (to is None):
            raise SetError("--add and --to go together")
        if add is not None:
            app_name = add.strip().lower()
            if not app_name:
                raise SetError("app must not be empty")
            if to not in {i.folder for i in list_sets(r)}:
                raise SetError(f"no such set: {to}")
            rules = [x for x in rules if x["app"] != app_name] + [{"app": app_name, "set": to}]
        if remove is not None:
            rules = [x for x in rules if x["app"] != remove.strip().lower()]
        if add is not None or remove is not None:
            pad.app_rules = clean_rules(rules)
            save_pad(r, pad)
    except (SetError, OSError) as e:
        raise _fail(str(e), as_json)
    _out(pad.app_rules, as_json, "\n".join(f"{x['app']} -> {x['set']}" for x in pad.app_rules))


@sets_app.command("apps")
def sets_apps(as_json: bool = JsonOpt):
    """List the window classes of the open windows (needs Hyprland)."""
    classes = list_window_classes()
    _out(classes, as_json, "\n".join(classes))


@app.command("migrate")
def migrate_cmd(toml: Path = typer.Argument(..., help="Old single-file TOML layout."),
                name: str = typer.Option("Default", "--name", help="Display name of the new set."),
                root: str = RootOpt, as_json: bool = JsonOpt):
    """Copy a single-file TOML layout into a new named set (the TOML is left untouched)."""
    try:
        folder = migrate_toml(toml, _root(root), name)
    except (SetError, OSError) as e:
        raise _fail(str(e), as_json)
    _out({"folder": folder}, as_json, folder)


def main() -> None:  # convenience entry
    app()


if __name__ == "__main__":
    sys.exit(app())  # type: ignore[func-returns-value]
