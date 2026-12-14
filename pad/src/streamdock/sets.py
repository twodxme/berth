"""Named sets: ``<root>/sets/<folder>/set.yaml``, a ``current`` pointer file and a
whole-pad ``pad.yaml``. Pure filesystem/config layer; every function takes ``root``."""

from __future__ import annotations

import hashlib
import io
import logging
import re
import shutil
import time
from dataclasses import dataclass, field
from pathlib import Path

import yaml
from PIL import Image

from .animation import DEFAULT_ANIMATION_FPS, MAX_ANIMATION_FPS, MIN_ANIMATION_FPS
from .control import Config, atomic_write_text, config_from_dict, config_to_dict, load_config
from .render import DEFAULT_STYLE, STYLES

log = logging.getLogger(__name__)


class SetError(Exception):
    pass


@dataclass(frozen=True)
class MachineRef:
    """A herdr machine whose agents the pad shows: ``label`` is what
    ``herdr --machine`` takes ("local" is this machine), ``tag`` the short
    mark its agents carry on the pad ("" for local)."""
    label: str
    tag: str


LOCAL_MACHINE = MachineRef("local", "")
# Labels reach ``herdr --machine <label>`` and remote_terminal_cmd unquoted:
# keep this character set, and never a leading "-" (it would read as an option).
_LABEL_RE = re.compile(r"[A-Za-z0-9._-]+")


def _default_tag(label: str) -> str:
    return "" if label == "local" else label[:4]


def parse_machines(raw: object) -> "list[MachineRef]":
    """pad.yaml's ``agent_machines`` (``"label"`` or ``"label=tag"`` strings)
    -> the machines to read; junk and repeats (the first wins) are dropped,
    and nothing usable means the local machine only. A label starting with
    "-" is skipped with a warning: it would reach herdr as an option."""
    machines: "list[MachineRef]" = []
    seen: "set[str]" = set()
    for item in raw if isinstance(raw, list) else []:
        if not isinstance(item, str):
            continue
        label, _, tag = item.strip().partition("=")
        label, tag = label.strip(), tag.strip()
        if label.startswith("-"):
            log.warning("pad.yaml agent_machines: label %r skipped: it may not start "
                        "with '-' (it would reach herdr as an option)", label)
            continue
        if not _LABEL_RE.fullmatch(label) or label in seen:
            continue
        seen.add(label)
        machines.append(MachineRef(label, "" if label == "local" else tag or _default_tag(label)))
    return machines or [LOCAL_MACHINE]


def machines_to_list(machines: "list[MachineRef]") -> "list[str]":
    """The pad.yaml form of ``machines``: ``label``, or ``label=tag`` when the
    tag is not the default one."""
    return [m.label if m.tag == _default_tag(m.label) else f"{m.label}={m.tag}"
            for m in machines]


def parse_ignore(raw: object) -> "list[str]":
    """pad.yaml's ``agent_ignore`` (``"<machine tag or local>:<title glob>"``
    strings) -> the usable entries, stripped around each part; junk, entries
    without both parts and repeats are dropped."""
    out: "list[str]" = []
    for item in raw if isinstance(raw, list) else []:
        if not isinstance(item, str):
            continue
        machine, sep, title = item.partition(":")
        machine, title = machine.strip(), title.strip()
        entry = f"{machine}:{title}"
        if sep and machine and title and entry not in out:
            out.append(entry)
    return out


@dataclass
class PadSettings:
    brightness: int = 80
    style: str = DEFAULT_STYLE
    keepalive_seconds: float = 2.0
    clear_on_exit: bool = True
    away_off: bool = False
    night_dim: bool = False
    night_brightness: int = 25
    app_rules: "list[dict]" = field(default_factory=list)
    agent_machines: "list[MachineRef]" = field(default_factory=lambda: [LOCAL_MACHINE])
    animation_fps: int = DEFAULT_ANIMATION_FPS     # most frames/s an animation key gets
    agent_ignore: "list[str]" = field(default_factory=list)   # "<tag|local>:<title glob>"
    knob_reverse: bool = False          # swap the knob's turn directions


@dataclass
class SetInfo:
    folder: str
    name: str
    live: bool


@dataclass
class ActiveSet:
    folder: str
    config: Config
    warning: "str | None"


_FOLDER_RE = re.compile(r"[a-z0-9]+(?:-[a-z0-9]+)*")


def clean_rules(raw: object) -> "list[dict]":
    """Keep well-formed {app, set} entries; the app is lowercased, the first of a repeat wins."""
    rules: "list[dict]" = []
    seen: "set[str]" = set()
    for item in raw if isinstance(raw, list) else []:
        if not isinstance(item, dict):
            continue
        app, folder = item.get("app"), item.get("set")
        if not isinstance(app, str) or not isinstance(folder, str):
            continue
        app = app.strip().lower()
        if not app or app in seen or not _FOLDER_RE.fullmatch(folder):
            continue
        seen.add(app)
        rules.append({"app": app, "set": folder})
    return rules


def folder_name(display: str, existing: "set[str]") -> str:
    base = re.sub(r"[^a-z0-9]+", "-", display.lower()).strip("-") or "set"
    name, n = base, 2
    while name in existing:
        name = f"{base}-{n}"
        n += 1
    return name


def _sets_dir(root: Path) -> Path:
    return Path(root) / "sets"


def _set_dir(root: Path, folder: str) -> Path:
    if not _FOLDER_RE.fullmatch(folder or ""):
        raise SetError(f"invalid set folder name: {folder!r}")
    d = _sets_dir(root) / folder
    if not (d / "set.yaml").is_file():
        raise SetError(f"no such set: {folder}")
    return d


def _folders(root: Path) -> "list[str]":
    d = _sets_dir(root)
    if not d.is_dir():
        return []
    return sorted(p.name for p in d.iterdir() if (p / "set.yaml").is_file())


def _read_name(set_dir: Path) -> str:
    try:
        data = yaml.safe_load((set_dir / "set.yaml").read_text(encoding="utf-8"))
        name = (data or {}).get("settings", {}).get("name")
        if name is not None and str(name):
            return str(name)
    except (OSError, yaml.YAMLError, AttributeError):
        pass
    return set_dir.name


def list_sets(root: Path) -> "list[SetInfo]":
    current = read_current(root)
    infos = [SetInfo(f, _read_name(_sets_dir(root) / f), f == current) for f in _folders(root)]
    return sorted(infos, key=lambda s: (s.name.lower(), s.folder))


def read_current(root: Path) -> "str | None":
    try:
        text = (Path(root) / "current").read_text(encoding="utf-8").strip()
    except OSError:
        return None
    return text or None


def write_current(root: Path, folder: str) -> None:
    Path(root).mkdir(parents=True, exist_ok=True)
    atomic_write_text(Path(root) / "current", folder + "\n")


def _flag(value: object, default: bool) -> bool:
    return value if isinstance(value, bool) else default


def _percent(value: object, default: int) -> int:
    ok = isinstance(value, int) and not isinstance(value, bool) and 0 <= value <= 100
    return value if ok else default  # type: ignore[return-value]


def _fps(value: object, default: int) -> int:
    """An int clamped to MIN..MAX_ANIMATION_FPS; anything else is the default."""
    if not isinstance(value, int) or isinstance(value, bool):
        return default
    return max(MIN_ANIMATION_FPS, min(MAX_ANIMATION_FPS, value))


def load_pad(root: Path) -> PadSettings:
    pad = PadSettings()
    try:
        data = yaml.safe_load((Path(root) / "pad.yaml").read_text(encoding="utf-8"))
    except OSError:
        return pad
    except yaml.YAMLError as e:
        raise SetError(f"pad.yaml is not valid YAML: {e}") from e
    if data is None:
        return pad
    if not isinstance(data, dict):
        raise SetError("pad.yaml root must be a mapping")
    try:
        style = str(data.get("style", pad.style)).lower()
        return PadSettings(
            brightness=int(data.get("brightness", pad.brightness)),
            style=style if style in STYLES else DEFAULT_STYLE,
            keepalive_seconds=float(data.get("keepalive_seconds", pad.keepalive_seconds)),
            clear_on_exit=bool(data.get("clear_on_exit", pad.clear_on_exit)),
            away_off=_flag(data.get("away_off"), pad.away_off),
            night_dim=_flag(data.get("night_dim"), pad.night_dim),
            night_brightness=_percent(data.get("night_brightness"), pad.night_brightness),
            app_rules=clean_rules(data.get("app_rules")),
            agent_machines=parse_machines(data.get("agent_machines")),
            animation_fps=_fps(data.get("animation_fps"), pad.animation_fps),
            agent_ignore=parse_ignore(data.get("agent_ignore")),
            knob_reverse=_flag(data.get("knob_reverse"), pad.knob_reverse),
        )
    except (TypeError, ValueError) as e:
        raise SetError(f"pad.yaml has an invalid value: {e}") from e


def save_pad(root: Path, pad: PadSettings) -> None:
    Path(root).mkdir(parents=True, exist_ok=True)
    data = {"brightness": pad.brightness, "style": pad.style,
            "keepalive_seconds": pad.keepalive_seconds,
            "clear_on_exit": pad.clear_on_exit,
            "away_off": pad.away_off, "night_dim": pad.night_dim,
            "night_brightness": pad.night_brightness,
            "app_rules": clean_rules(pad.app_rules)}
    fps = _fps(pad.animation_fps, DEFAULT_ANIMATION_FPS)
    if fps != DEFAULT_ANIMATION_FPS:            # the default stays out of pad.yaml
        data["animation_fps"] = fps
    machines = parse_machines(machines_to_list(pad.agent_machines))
    if machines != [LOCAL_MACHINE]:             # the default stays out of pad.yaml
        data["agent_machines"] = machines_to_list(machines)
    ignore = parse_ignore(pad.agent_ignore)
    if ignore:                                  # saved only when set
        data["agent_ignore"] = ignore
    if pad.knob_reverse is True:
        data["knob_reverse"] = True
    text = yaml.safe_dump(data, sort_keys=False, allow_unicode=True)
    atomic_write_text(Path(root) / "pad.yaml", text)


def watched_files(root: Path, folder: str) -> "list[Path]":
    """Files whose change means the running pad must reload."""
    root = Path(root)
    return [root / "pad.yaml", root / "current", root / "sets" / folder / "set.yaml"]


def resolve_active(root: Path) -> ActiveSet:
    infos = list_sets(root)
    if not infos:
        raise SetError(f"no sets in {Path(root) / 'sets'}")
    current = read_current(root)
    warning = None
    folder = current if current in {s.folder for s in infos} else None
    if folder is None:
        folder = infos[0].folder
        if current is None:
            warning = f"no live set chosen; using '{folder}'"
        else:
            warning = f"current set '{current}' not found; using '{folder}'"
    return ActiveSet(folder, resolve_folder(root, folder), warning)


def resolve_folder(root: Path, folder: str) -> Config:
    """Load one set with the pad-wide settings applied, as resolve_active does
    for ``current``. Raises SetError for a missing or broken set or pad.yaml."""
    d = _set_dir(root, folder)
    try:
        cfg = load_config(d / "set.yaml")
    except Exception as e:
        raise SetError(f"cannot load set '{folder}': {e}") from e
    pad = load_pad(root)
    cfg.brightness = pad.brightness
    cfg.style = pad.style
    cfg.keepalive_seconds = pad.keepalive_seconds
    cfg.clear_on_exit = pad.clear_on_exit
    cfg.base_dir = d
    return cfg


@dataclass
class Startup:
    config: Config
    folder: "str | None"
    warning: "str | None"
    error: "str | None"


def _load_set(root: Path, folder: str, pad: PadSettings) -> Config:
    d = _sets_dir(root) / folder
    cfg = load_config(d / "set.yaml")
    cfg.brightness = pad.brightness
    cfg.style = pad.style
    cfg.keepalive_seconds = pad.keepalive_seconds
    cfg.clear_on_exit = pad.clear_on_exit
    cfg.base_dir = d
    return cfg


def resolve_startup(root: Path) -> Startup:
    """Like resolve_active, but never leaves the pad blank because of a bad edit:
    a broken pad.yaml falls back to defaults (error recorded), a broken live set
    falls back to the first other set that loads (warning naming both), and if no
    set loads the config is empty with the reason in ``error``. Raises SetError
    only when there are no sets at all."""
    root = Path(root)
    infos = list_sets(root)
    if not infos:
        raise SetError(f"no sets in {root / 'sets'}")
    error = None
    try:
        pad = load_pad(root)
    except SetError as e:
        pad, error = PadSettings(), str(e)
    current = read_current(root)
    folders = [s.folder for s in infos]
    first = current if current in folders else folders[0]
    warning = None
    if current is None:
        warning = f"no live set chosen; using '{first}'"
    elif first != current:
        warning = f"current set '{current}' not found; using '{first}'"
    first_failure = None
    for folder in [first] + [f for f in folders if f != first]:
        try:
            cfg = _load_set(root, folder, pad)
        except Exception as e:  # noqa: BLE001
            msg = f"cannot load set '{folder}': {e}"
            first_failure = first_failure or (folder, msg)
            continue
        if first_failure:
            warning = f"set '{first_failure[0]}' failed to load; using '{folder}' ({first_failure[1]})"
        return Startup(cfg, folder, warning, error)
    cfg = Config(brightness=pad.brightness, style=pad.style,
                 keepalive_seconds=pad.keepalive_seconds, clear_on_exit=pad.clear_on_exit,
                 base_dir=root, pages=[])
    return Startup(cfg, None, None, error or first_failure[1])


def _set_dict(cfg: Config, name: str) -> dict:
    """The set.yaml shape: only the name in settings, controls, every page
    (the first is the main page, later ones are folders)."""
    full = config_to_dict(cfg)
    out: dict = {"settings": {"name": name}}
    if "controls" in full:
        out["controls"] = full["controls"]
    out["pages"] = full["pages"]
    return out


def _write_yaml(set_dir: Path, data: dict) -> None:
    atomic_write_text(set_dir / "set.yaml", yaml.safe_dump(
        data, sort_keys=False, default_flow_style=None, allow_unicode=True, width=120))


def dump_set(root: Path, folder: str) -> dict:
    d = _set_dir(root, folder)
    try:
        cfg = load_config(d / "set.yaml")
    except Exception as e:
        raise SetError(f"cannot load set '{folder}': {e}") from e
    return _set_dict(cfg, _read_name(d))


def write_set(root: Path, folder: str, data: dict) -> None:
    d = _set_dir(root, folder)
    try:
        cfg = config_from_dict(data, base_dir=d)
    except Exception as e:
        raise SetError(f"invalid set data: {e}") from e
    name = str(((data.get("settings") or {}).get("name")) or _read_name(d))
    out = _set_dict(cfg, name)
    _write_yaml(d, out)
    _prune_images(d, cfg)


IMPORT_GRACE_SECONDS = 3600   # a file this young may be an import in flight


def _prune_images(d: Path, cfg: Config) -> None:
    """Drop the pictures (images/), app icons (icons/) and animations
    (animations/) no entry on any page names. A hidden file, and any file in
    animations/, younger than IMPORT_GRACE_SECONDS stays: Berth copies an
    animation into a hidden temp file and renames it when done, and a save
    racing that (or one sent before the key naming it) must not delete it."""
    keys = [k for p in cfg.pages for k in p.keys] + list(cfg.controls.values())
    used = {(d / path).resolve() for k in keys for path in (k.image, k.icon_image, k.animation)
            if path}
    for folder in ("images", "icons", "animations"):
        if not (d / folder).is_dir():
            continue
        for f in (d / folder).iterdir():
            young = time.time() - f.lstat().st_mtime < IMPORT_GRACE_SECONDS
            if young and (f.name.startswith(".") or folder == "animations"):
                continue    # an import still in flight, or just landed
            if f.is_file() and f.resolve() not in used:
                f.unlink()


def _new_config_dict(name: str) -> dict:
    return {"settings": {"name": name}, "pages": [{"name": "main", "keys": []}]}


def create_set(root: Path, name: str, from_folder: "str | None") -> str:
    sets = _sets_dir(root)
    folder = folder_name(name, set(_folders(root)) | _existing_dirs(sets))
    if from_folder is not None:
        src = _set_dir(root, from_folder)
        shutil.copytree(src, sets / folder)
        data = dump_set(root, folder)
        data["settings"]["name"] = name
        write_set(root, folder, data)
    else:
        (sets / folder).mkdir(parents=True)
        _write_yaml(sets / folder, _new_config_dict(name))
    return folder


def _existing_dirs(sets: Path) -> "set[str]":
    return {p.name for p in sets.iterdir()} if sets.is_dir() else set()


def duplicate_set(root: Path, folder: str, new_name: str) -> str:
    return create_set(root, new_name, folder)


def rename_set(root: Path, folder: str, new_name: str) -> str:
    old_dir = _set_dir(root, folder)
    taken = (set(_folders(root)) | _existing_dirs(_sets_dir(root))) - {folder}
    new = folder_name(new_name, taken)
    if new != folder:
        old_dir.rename(_sets_dir(root) / new)
        if read_current(root) == folder:
            write_current(root, new)    # never leave `current` dangling for the service
    data = dump_set(root, new)
    data["settings"]["name"] = new_name
    write_set(root, new, data)
    problems: "list[str]" = []
    if new != folder:
        unreadable = _rewrite_set_actions(root, folder, new)
        if unreadable:
            problems.append("set: actions in: " + ", ".join(unreadable))
        if not _rewrite_app_rules(root, folder, new):
            problems.append("app rules in pad.yaml")
    if problems:
        raise SetError(f"renamed to '{new}', but could not update " + "; ".join(problems))
    return new


def _rewrite_set_actions(root: Path, old: str, new: str) -> "list[str]":
    """Rewrite set:<old> -> set:<new> in every set that references it. Returns the
    folders that could not be read (their references may be dangling)."""
    unreadable = []
    for f in _folders(root):
        try:
            data = dump_set(root, f)
        except SetError:
            unreadable.append(f)
            continue
        keys = [k for p in data["pages"] for k in p.get("keys", [])] + data.get("controls", [])
        changed = False
        for k in keys:
            if k.get("action") == f"set:{old}":
                k["action"] = f"set:{new}"
                changed = True
        if changed:
            write_set(root, f, data)
    return unreadable


def _rewrite_app_rules(root: Path, old: str, new: str) -> bool:
    """Point app rules for <old> at <new>. False if pad.yaml could not be updated."""
    try:
        pad = load_pad(root)
        if any(r["set"] == old for r in pad.app_rules):
            pad.app_rules = [{**r, "set": new} if r["set"] == old else r
                             for r in pad.app_rules]
            save_pad(root, pad)
    except (SetError, OSError):
        return False
    return True


def delete_set(root: Path, folder: str) -> None:
    d = _set_dir(root, folder)
    if read_current(root) == folder:
        raise SetError(f"cannot delete the live set '{folder}'")
    shutil.rmtree(d)


def _import_image(src: str, toml_dir: Path) -> "tuple[str, bytes]":
    """Convert one referenced image to PNG: (file name, bytes). The source is only read."""
    p = Path(src).expanduser()
    if not p.is_absolute():
        p = toml_dir / p
    try:
        with Image.open(p) as im:
            im.load()
            buf = io.BytesIO()
            im.convert("RGBA" if "A" in im.getbands() else "RGB").save(buf, "PNG")
    except (OSError, ValueError) as e:
        raise SetError(f"cannot import image {p}: {e}") from e
    data = buf.getvalue()
    return hashlib.sha256(data).hexdigest()[:16] + ".png", data


def migrate_toml(toml: Path, root: Path, name: str = "Default") -> str:
    """Turn a single-file TOML layout into a named set under root; returns its folder.
    pad.yaml is written only if absent. The TOML and its images are never modified."""
    toml, root = Path(toml), Path(root)
    try:
        cfg = load_config(toml)
    except Exception as e:
        raise SetError(f"cannot load {toml}: {e}") from e
    folder = folder_name(name, set())
    set_dir = _sets_dir(root) / folder
    if set_dir.exists():
        raise SetError(f"set folder already exists: {folder}")

    data = _set_dict(cfg, name)
    files: "dict[str, bytes]" = {}
    holders = [k for k in data["pages"][0].get("keys", [])] + list(data.get("controls", []))
    for item in holders:
        if item.get("image"):
            fname, png = _import_image(item["image"], toml.resolve().parent)
            files[fname] = png
            item["image"] = f"images/{fname}"

    set_dir.mkdir(parents=True)
    try:
        if files:
            (set_dir / "images").mkdir()
            for fname, png in files.items():
                (set_dir / "images" / fname).write_bytes(png)
        _write_yaml(set_dir, data)
        write_set(root, folder, data)   # validates and prunes nothing it references
    except BaseException:
        shutil.rmtree(set_dir, ignore_errors=True)
        raise
    if not (root / "pad.yaml").exists():
        save_pad(root, PadSettings(brightness=cfg.brightness, style=cfg.style,
                                   keepalive_seconds=cfg.keepalive_seconds,
                                   clear_on_exit=cfg.clear_on_exit))
    write_current(root, folder)
    return folder


_STARTER_KEYS = (
    {"position": 0, "label": "Volume up", "icon": "plus", "color": "green",
     "command": "omarchy-audio-output-volume raise"},
    {"position": 1, "label": "Volume down", "icon": "minus", "color": "yellow",
     "command": "omarchy-audio-output-volume lower"},
    {"position": 2, "label": "Mute", "icon": "mute", "color": "red",
     "command": "omarchy-audio-output-volume mute-toggle"},
    {"position": 3, "label": "Play/pause", "icon": "play", "color": "blue",
     "command": "omarchy-shell media playPause"},
    {"position": 4, "label": "Next", "icon": "next", "color": "blue",
     "command": "omarchy-shell media next"},
    {"position": 5, "label": "Clock", "live": "clock"},
    {"position": 6, "label": "Omarchy menu", "icon": "menu", "color": "magenta",
     "command": "omarchy-menu toggle"},
)


def write_starter_set(root: Path) -> str:
    """Create the first-run set "Default" (volume, media, clock, Omarchy menu;
    drawn faces only) and make it current. Returns its folder."""
    root = Path(root)
    folder = create_set(root, "Default", None)
    write_set(root, folder, {"settings": {"name": "Default"},
                             "pages": [{"name": "main",
                                        "keys": [dict(k) for k in _STARTER_KEYS]}]})
    write_current(root, folder)
    return folder


LEGACY_CONFIGS = ("config.yaml", "config.toml")   # single-file layouts in the config dir


def first_run(root: Path) -> "tuple[str, Path | None]":
    """Give an empty sets folder its first set: a legacy single-file layout
    lying in root (config.yaml, then config.toml) is migrated into a set; with
    none, or one that cannot be read, the starter set is written instead.
    Returns (folder, the legacy file migrated or None)."""
    root = Path(root)
    for name in LEGACY_CONFIGS:
        legacy = root / name
        if legacy.is_file():
            try:
                return migrate_toml(legacy, root, "Default"), legacy
            except (SetError, OSError):
                break                            # unreadable: fall back to the starter
    return write_starter_set(root), None
