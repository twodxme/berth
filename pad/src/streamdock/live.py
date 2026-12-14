"""Live screens: volume, the song playing, a clock, CPU/memory, a timer and
the herdr agents waiting on you (and the ones whose context is nearly full or
that hold text not yet sent), drawn on any key or strip screen whose set
entry has ``live: <kind>``.

The values come from background threads (``LiveSources``) so the pad loop only
ever takes a snapshot and never waits on wpctl, D-Bus, herdr or /proc. Every
external call has a timeout of at most a second; anything that fails reads as
None and the screen shows its fallback: "--" for volume, CPU/memory and
agents, "Nothing playing" for media. The timer's state comes from the
runner's timer table, not from a source thread.
"""
from __future__ import annotations

import collections
import concurrent.futures
import dataclasses
import fnmatch
import hashlib
import json
import logging
import math
import os
import re
import signal
import subprocess
import threading
import time
from dataclasses import dataclass, replace
from typing import TYPE_CHECKING

from PIL import Image

from . import launch
from . import render as R
from .timers import TimerState, format_remaining

if TYPE_CHECKING:
    from .sets import MachineRef

log = logging.getLogger(__name__)

LIVE_KINDS = ("volume", "media", "clock", "system", "timer", "agents", "agent",
              "agent_warnings")
POLLED_KINDS = ("volume", "media", "system", "agents", "agent",
                "agent_warnings", "agent_asks")     # the clock needs no thread
_SHARED_POLL = {"agent": "agents"}      # "agent" screens read the agents poll's reply
# warnings and asks take their agents from that poll too
_ALSO_POLL = {"agent_warnings": "agents", "agent_asks": "agents"}
_THREAD_KINDS = tuple(k for k in POLLED_KINDS if k not in _SHARED_POLL)
CALL_TIMEOUT = 1.0
BUSCTL_TIMEOUT = "--timeout=0.4"    # busctl's own D-Bus reply timeout
FAST_SECONDS = 0.7          # media poll without its listener
SYSTEM_SECONDS = 2.0
AGENTS_SECONDS = 2.0            # herdr is asked this often while an agents screen shows
AGENTS_FRESH_SECONDS = 3.0      # a herdr reply this old still serves a jump
HERDR_SNAPSHOT = ["herdr", "api", "snapshot"]
LOCAL = "local"                 # the machine label of this machine's herdr
REMOTE_TIMEOUT = 4.0            # one `herdr --machine <label>` call (over SSH) gets this long
REMOTE_COLD_TIMEOUT = 10.0      # ... the first after start, a pause or going stale (ssh may connect)
REMOTE_AGENTS_SECONDS = 5.0     # each other machine is asked this often while agents show
REMOTE_STALE_SECONDS = 15.0     # an older reply from another machine no longer counts
WARN_SECONDS = 60.0             # the agents' panes are read this often for warnings
WARN_CONTEXT_PERCENT = 85       # a context this full (or fuller) is a warning
WARN_PARALLEL = 4               # at most this many pane reads run at once
WARN_READ_STATUS = ("idle", "done")     # only a Claude agent at rest is read
WARN_LINES = 12                 # the last lines of a pane read for its footer and composer
ASK_SECONDS = 2.0               # blocked agents' panes are read this often for a yes/no menu
ASK_KNOWN_SECONDS = 10.0        # ... but a pane whose menu is known only this often
ASK_LINES = 30                  # ... their last this many lines
ASK_KINDS = {"claude": "1", "codex": "y"}   # agent kinds answered, and their Yes key
ANSWER_KEYS = frozenset({"1", "y", "esc"})  # the only keys ever sent to an agent
PEEK_LINES = 8                  # agents:peek shows this many of a pane's last lines
PEEK_TIMEOUT = 6.0              # ... read with at most this long to answer
AGENT_SLOTS = 15                # `agent_slot` runs 1..AGENT_SLOTS
AGENT_STEPS = 8                 # frames in one spinner turn / one pulse (2 s at 4 fps)
PULSE_LOW = 0.7                 # the pulse eases the face between this and full brightness
SAFETY_SECONDS = 5.0            # full re-read while an event listener runs
VOLUME_FALLBACK_SECONDS = 1.0   # volume poll without its listener
NAMES_SECONDS = 5.0             # bus names listed at most this often
SKIP_SECONDS = 10.0             # a player whose call failed is left alone this long
ERROR_LOG_SECONDS = 300.0       # a failing source logs at most this often
BACKOFF_START = 1.0
BACKOFF_MAX = 30.0
_MPRIS = "org.mpris.MediaPlayer2."


@dataclass
class _RemoteHealth:
    """One remote machine's poll state (its own thread only)."""
    cold: bool                  # the next call gets REMOTE_COLD_TIMEOUT
    last_ok: float              # when it last answered (or its polling began)
    stale: bool = False         # "not answering" was logged; "back" not yet


@dataclass
class AgentCounts:
    working: int            # agents with status "working"
    waiting: int            # status "blocked" (a question/approval) or "done" (not seen yet)
    ready: "list[str]"      # pane ids to jump to: blocked, then done, then idle


@dataclass
class AgentInfo:
    pane: str               # herdr pane id, "" when herdr gave none
    kind: str               # "claude", "codex", ...
    title: str              # the terminal's title
    status: str             # "blocked", "done", "working" or "idle" (anything else)
    machine: str = ""       # the tag of the machine it runs on, "" for this one
    name: str = ""          # herdr's name for the agent, "" when it has none


@dataclass(frozen=True)
class Ask:
    """A yes/no permission menu an agent waits on (see ``parse_ask``)."""
    kind: str                       # "claude" or "codex"
    question: "tuple[str, ...]"     # at most 4 lines, the question line among them
    fingerprint: str                # sha256 hex of the kind, the prompt and the options
    yes: str                        # the key that answers Yes
    no: str = "esc"                 # ... and No


class AskReadError(Exception):
    """A pane could not be read (herdr failed, timed out or is unreachable)."""


@dataclass
class LiveValues:
    volume: "tuple[int, bool] | None" = None      # (percent, muted)
    media: "dict | None" = None                   # {"title", "artist", "playing"}
    clock: str = ""                               # "14:05"
    weekday: str = ""                             # "Thu"
    cpu: "int | None" = None
    mem: "int | None" = None
    timer: "TimerState | None" = None             # set per key by the runner
    agents: "AgentCounts | None" = None
    agents_phase: int = 0                         # animation frame, set by the runner
    agent_list: "list[AgentInfo] | None" = None   # every agent, in slot order
    warnings: "list[str] | None" = None           # targets with a warning, in slot order
    asks: "dict[str, Ask] | None" = None          # target -> the yes/no menu it waits on


SAMPLE_AGENT = AgentInfo(pane="w1:p1", kind="claude", title="Fix the tests", status="blocked")
# Fixed values for previews (`streamdock render-key --live KIND`).
SAMPLE_VALUES = LiveValues(volume=(45, False),
                           media={"title": "Song title", "artist": "Artist", "playing": True},
                           clock="14:05", weekday="Thu", cpu=23, mem=61,
                           timer=TimerState.idle(1500),      # "25:00"
                           agents=AgentCounts(working=2, waiting=1, ready=["w1:p1"]),
                           # any slot shows a sample, titled with its slot number
                           # ("Agent 3") so previews of different slots differ
                           agent_list=[replace(SAMPLE_AGENT, title=f"Agent {n}")
                                       for n in range(1, AGENT_SLOTS + 1)],
                           warnings=["w1:p1", "box-a/w1:p2"])


# ---- parsers ---------------------------------------------------------------------
_WPCTL = re.compile(r"Volume:\s*([0-9]+(?:\.[0-9]+)?)(\s*\[MUTED\])?")


def parse_wpctl(text) -> "tuple[int, bool] | None":
    """``wpctl get-volume`` output -> (percent, muted), None for anything else."""
    m = _WPCTL.search(text or "")
    if not m:
        return None
    return int(round(float(m.group(1)) * 100)), bool(m.group(2))


def _cpu_times(stat_text: str) -> "tuple[int, int]":
    """(total, idle) jiffies from the aggregate ``cpu`` line of /proc/stat."""
    for line in (stat_text or "").splitlines():
        parts = line.split()
        if parts and parts[0] == "cpu":
            nums = [int(v) for v in parts[1:9]]
            if len(nums) < 4:
                break
            return sum(nums), nums[3] + (nums[4] if len(nums) > 4 else 0)
    raise ValueError("no cpu line in /proc/stat")


def cpu_percent(prev: str, cur: str) -> int:
    """Busy share of the CPU between two /proc/stat samples, 0..100."""
    t0, i0 = _cpu_times(prev)
    t1, i1 = _cpu_times(cur)
    total = t1 - t0
    if total <= 0:
        return 0
    return max(0, min(100, int(round(100 * (total - (i1 - i0)) / total))))


def mem_percent(meminfo_text: str) -> int:
    """Memory in use (total minus available) from /proc/meminfo, 0..100."""
    fields = {}
    for line in (meminfo_text or "").splitlines():
        name, _, rest = line.partition(":")
        parts = rest.split()
        if parts and parts[0].isdigit():
            fields[name.strip()] = int(parts[0])
    total, avail = fields.get("MemTotal", 0), fields.get("MemAvailable")
    if total <= 0 or avail is None:
        raise ValueError("no MemTotal/MemAvailable in /proc/meminfo")
    return max(0, min(100, int(round(100 * (total - avail) / total))))


def parse_player(text) -> "tuple[str, dict | None] | None":
    """``busctl --json=short get-property … PlaybackStatus Metadata`` output ->
    (status, media) where media is None without a title; None if unreadable."""
    try:
        status_line, meta_line = [ln for ln in (text or "").splitlines() if ln.strip()][:2]
        status = json.loads(status_line)["data"]
        meta = json.loads(meta_line)["data"]
    except (ValueError, KeyError, TypeError):
        return None
    if not isinstance(status, str) or not isinstance(meta, dict):
        return None

    def value(key):
        v = meta.get(key)
        return v.get("data") if isinstance(v, dict) else None
    title = value("xesam:title")
    artist = value("xesam:artist")
    if isinstance(artist, list):
        artist = ", ".join(str(a) for a in artist if a)
    if not isinstance(title, str) or not title.strip():
        return status, None
    return status, {"title": title.strip(),
                    "artist": artist.strip() if isinstance(artist, str) else "",
                    "playing": status == "Playing"}


_READY_RANK = {"blocked": 0, "done": 1, "idle": 2}


def _herdr_snapshot(text) -> "dict | None":
    """The ``snapshot`` object of a ``herdr api snapshot`` reply, None if unreadable."""
    try:
        snap = json.loads(text)["result"]["snapshot"]
    except (ValueError, KeyError, TypeError):
        return None
    if not isinstance(snap, dict) or not isinstance(snap.get("agents"), list):
        return None
    return snap


def target_id(label: str, pane: str) -> str:
    """The id a pad uses for ``pane`` on machine ``label``: the bare pane on
    this machine, ``label/pane`` on another."""
    return pane if label == LOCAL else f"{label}/{pane}"


def split_target(target: str) -> "tuple[str, str]":
    """(machine label, herdr pane id) of a ``target_id``."""
    label, sep, pane = target.partition("/")
    return (label, pane) if sep else (LOCAL, target)


def merge_snapshots(replies: "dict[str, str | None]",
                    tags: "dict[str, str]") -> "str | None":
    """``herdr api snapshot`` replies from several machines (label -> reply,
    None when it failed) -> one reply of the same shape. Every agent gets
    ``"machine": <its tag>`` and a ``pane_id`` made with ``target_id``; the
    focus is this machine's; ``"stale_machines"`` lists the labels whose
    reply was missing or unreadable. None when no reply could be read."""
    agents: "list[dict]" = []
    stale: "list[str]" = []
    focused = None
    for label, text in replies.items():
        snap = _herdr_snapshot(text)
        if snap is None:
            stale.append(label)
            continue
        if label == LOCAL:
            focused = snap.get("focused_pane_id")
        for a in snap["agents"]:
            if not isinstance(a, dict):
                continue
            a = dict(a, machine=tags.get(label, ""))
            if isinstance(a.get("pane_id"), str):
                a["pane_id"] = target_id(label, a["pane_id"])
            if label != LOCAL:
                a["focused"] = False          # another machine's focus is not ours
            agents.append(a)
    if len(stale) == len(replies):
        return None
    return json.dumps({"result": {"snapshot": {"agents": agents, "focused_pane_id": focused,
                                               "stale_machines": stale}}})


def parse_herdr(text) -> "AgentCounts | None":
    """``herdr api snapshot`` output -> the agents' counts and the panes to jump
    to (blocked, then done, then idle; herdr's order within each), else None."""
    snap = _herdr_snapshot(text)
    if snap is None:
        return None
    agents = [a for a in snap["agents"] if isinstance(a, dict)]
    status = [a.get("agent_status") for a in agents]
    ready = sorted((a for a in agents if a.get("agent_status") in _READY_RANK
                    and isinstance(a.get("pane_id"), str)),
                   key=lambda a: _READY_RANK[a["agent_status"]])
    return AgentCounts(working=status.count("working"),
                       waiting=status.count("blocked") + status.count("done"),
                       ready=[a["pane_id"] for a in ready])


def next_agent(snapshot_text, current_focus: "str | None") -> "str | None":
    """The pane to jump to next: the ready pane after ``current_focus`` (else
    after the snapshot's focused pane), cycling; the first one if neither is
    ready; None when no agent is ready or the snapshot is unreadable."""
    counts = parse_herdr(snapshot_text)
    if not counts or not counts.ready:
        return None
    focus = current_focus
    if focus is None:
        snap = _herdr_snapshot(snapshot_text)
        focus = snap.get("focused_pane_id") or next(
            (a.get("pane_id") for a in snap["agents"]
             if isinstance(a, dict) and a.get("focused")), None)
    ready = counts.ready
    if focus in ready:
        return ready[(ready.index(focus) + 1) % len(ready)]
    return ready[0]


_SLOT_RANK = {"blocked": 0, "done": 1, "working": 2, "idle": 3}


def parse_agent_slots(text) -> "list[AgentInfo] | None":
    """``herdr api snapshot`` output -> every agent in slot order (blocked,
    done, working, idle; any other status counts as idle; herdr's order within
    each), else None when unreadable."""
    snap = _herdr_snapshot(text)
    if snap is None:
        return None

    def s(v):
        return v if isinstance(v, str) else ""
    agents = []
    for a in snap["agents"]:
        if not isinstance(a, dict):
            continue
        status = a.get("agent_status")
        agents.append(AgentInfo(pane=s(a.get("pane_id")), kind=s(a.get("agent")),
                                title=s(a.get("terminal_title_stripped")),
                                status=status if status in _SLOT_RANK else "idle",
                                machine=s(a.get("machine")), name=s(a.get("name"))))
    return sorted(agents, key=lambda a: _SLOT_RANK[a.status])     # stable


def slot_agent(agent_list: "list[AgentInfo] | None", slot: int) -> "AgentInfo | None":
    """The agent shown on slot ``slot`` (1-based), None for an empty slot."""
    if not agent_list or not 1 <= slot <= len(agent_list):
        return None
    return agent_list[slot - 1]


def agent_slot_target(snapshot_text, shown: "str | None", slot: int) -> "str | None":
    """The pane a press on an agent key jumps to: the pane it showed
    (``shown``) while herdr still has it, else the slot's agent in this
    snapshot; None for an empty slot or an unreadable snapshot."""
    agents = parse_agent_slots(snapshot_text)
    if agents is None:
        return None
    if shown and any(a.pane == shown for a in agents):
        return shown
    info = slot_agent(agents, slot)
    return (info.pane or None) if info else None


def _ignore_rules(patterns) -> "list[tuple[str, str]]":
    rules = []
    for p in patterns or ():
        machine, sep, title = str(p).partition(":")
        if sep and machine and title:
            rules.append((machine, title))
    return rules


def _agent_words(a: dict) -> "tuple[str, str, str]":
    """(name, stripped title, kind) of a herdr agent entry, "" for missing."""
    def s(v):
        return v if isinstance(v, str) else ""
    return s(a.get("name")), s(a.get("terminal_title_stripped")), s(a.get("agent"))


def is_ignored(machine_tag: str, words, patterns) -> bool:
    """True when ``patterns`` (pad.yaml ``agent_ignore``: ``"<tag>:<glob>"``,
    both parts ``fnmatch`` globs, ``local`` for this machine) match an agent
    on the machine tagged ``machine_tag`` ("" is this one): the glob matches
    any of ``words`` (its name, stripped terminal title and kind; a single
    string counts as one word)."""
    tag = machine_tag or LOCAL
    words = [words] if isinstance(words, str) else [w for w in words if w]
    return any(fnmatch.fnmatchcase(tag, m) and any(fnmatch.fnmatchcase(w, g) for w in words)
               for m, g in _ignore_rules(patterns))


def drop_ignored(text, patterns):
    """A ``herdr api snapshot`` reply (one machine's or merged) without the
    agents ``patterns`` ignore (``is_ignored`` on name, title and kind); the
    reply unchanged when nothing is ignored or it cannot be read."""
    if not _ignore_rules(patterns) or _herdr_snapshot(text) is None:
        return text
    data = json.loads(text)
    snap = data["result"]["snapshot"]
    snap["agents"] = [a for a in snap["agents"] if not isinstance(a, dict) or not is_ignored(
        a.get("machine") if isinstance(a.get("machine"), str) else "",
        _agent_words(a), patterns)]
    return json.dumps(data)


def find_agent(snapshot_text, label: str, glob: str) -> "str | None":
    """The target (``target_id``) of an agent on machine ``label`` (a pad.yaml
    ``agent_machines`` label, ``local`` for this one) the ``fnmatch`` glob
    matches: the first whose name matches, else the first whose stripped
    title does, else the first whose kind does (herdr's order within each);
    None when none does or the snapshot is unreadable."""
    snap = _herdr_snapshot(snapshot_text)
    if snap is None:
        return None
    agents = [a for a in snap["agents"] if isinstance(a, dict)
              and isinstance(a.get("pane_id"), str)
              and split_target(a["pane_id"])[0] == label]
    for field in range(3):                 # name, then title, then kind
        for a in agents:
            word = _agent_words(a)[field]
            if word and fnmatch.fnmatchcase(word, glob):
                return a["pane_id"]
    return None


def peek_text(text) -> "str | None":
    """A pane read for agents:peek -> its last PEEK_LINES lines, trailing
    blank lines and spaces dropped ("" for an empty pane); None if the read
    failed. ``&``, ``<`` and ``>`` are escaped: the notification daemon
    (mako) reads the body as Pango markup, so pane text like ``<tag>`` or
    ``a & b`` would otherwise vanish or break the whole body."""
    if not isinstance(text, str):
        return None
    lines = [line.rstrip() for line in text.splitlines()]
    while lines and not lines[-1]:
        lines.pop()
    shown = "\n".join(lines[-PEEK_LINES:])
    return shown.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


# "ctx ███▒ 91%" (Claude's footer) or "91% ctx" (a statusline), on one line
_CTX = re.compile(r"\bctx\b[^%\n]*?(?<!\d)(\d{1,3})%|(?<!\d)(\d{1,3})%[ \t]*ctx\b")
_PROMPT = "\u276f"         # Claude's composer line starts with it


def pane_warning(text) -> "str | None":
    """The last lines of a Claude pane -> "full" when the last ``ctx … NN%``
    (or ``NN% ctx``) in them has NN >= WARN_CONTEXT_PERCENT, else "unsent" when the composer
    (the last line starting with the prompt mark) holds text, else None. Text
    that is missing, cut off or from another agent gives None."""
    if not isinstance(text, str):
        return None
    found = _CTX.findall(text)
    if found and int(found[-1][0] or found[-1][1]) >= WARN_CONTEXT_PERCENT:
        return "full"
    composer = None
    for line in text.splitlines():
        line = line.strip()
        if line.startswith(_PROMPT):
            composer = line[len(_PROMPT):]
    return "unsent" if composer and composer.strip() else None


def warn_read_argv(target: str, lines: int = WARN_LINES) -> "list[str] | None":
    """``herdr [--machine L] agent read <pane> ...`` (its last ``lines``
    lines) for a ``target_id``; None for a pane id herdr could take for an
    option."""
    label, pane = split_target(target)
    if not pane or pane.startswith("-"):
        return None
    machine = [] if label == LOCAL else ["--machine", label]
    return ["herdr", *machine, "agent", "read", pane, "--source", "recent",
            "--lines", str(lines), "--format", "text"]


# ---- yes/no menus -----------------------------------------------------------------
# frames drawn around a prompt; stripped from both ends of every line
_BOX = "│┃║╭╮╰╯┌┐└┘╔╗╚╝├┤┬┴┼─━═╌╍┄┅┈┉"
_RULE = frozenset("╭╮╰╯┌┐└┘╔╗╚╝─━═╌╍┄┅┈┉")     # a line of these is a frame's edge
_MARKS = "\u276f\u203a"        # ❯ (Claude) and › (Codex) mark the highlighted option
_OPTION = re.compile(r"([" + _MARKS + r"])?\s*(\d)\.\s+(\S.*)")
# option 1 must be a plain Yes ("Yes", or Codex's "Yes, proceed (y)"): a
# "Yes, and auto-accept edits" or "Yes, I trust this folder" grants more
_YES = re.compile(r"Yes(?:, proceed)?(?: \(y\))?")
_NO = re.compile(r"No\b")
# a menu about these is no plain permission (plan approval, trusting a folder)
_NOT_PERMISSION = re.compile(r"auto-accept|\bplan|\btrust", re.IGNORECASE)
_DASHED = frozenset("╌╍┄┅┈┉ ")  # an inner rule (Claude's diff preview), not an edge
_SIDES = " \t\u00a0│┃║├┤"    # a frame's sides, stripped before telling a dashed rule
# Codex: an output line naming the file(s) an edit prompt changes
_CODEX_EDIT = re.compile(r"\u2022\s+(?:Edited|Edit|Proposed Changes?|Added|Created|Deleted"
                         r"|Updated|Update|Modified|Wrote)\b\s*\S")
_CODEX_COMMAND = re.compile(r"\$\s+\S")        # the command a Codex prompt would run
_OUTPUT = ("\u23fa", "\u2022")    # ⏺ / • start the agent's output above a prompt
# what may follow a menu: a key hint like "Esc to cancel · Tab to amend"
_MENU_HINT = re.compile(r"\besc\b.*\bcancel\b|\benter\b.*\bconfirm\b", re.IGNORECASE)
_ASK_ABOVE = 3                  # question lines kept above the question line (Claude)
_ASK_SHOWN = 4                  # question lines kept in all


def _ask_line(line: str) -> "tuple[str, bool]":
    """(the line without frame characters and spaces at either end, whether
    it is a frame's top or bottom edge or a rule: nothing but frame
    characters, a horizontal one among them)."""
    text = line.strip(" \t\u00a0" + _BOX)
    return text, not text and not _RULE.isdisjoint(line)


def parse_ask(kind: str, text) -> "Ask | None":
    """The yes/no menu at the bottom of a pane read (its last ASK_LINES
    lines), or None. Only a ``claude`` or ``codex`` agent's menu counts, and
    only when: an option ``1. Yes...`` is followed by a later option
    starting ``<digit>. No``, one of the options carries the selection mark
    (❯ or ›), a line ending in ``?`` stands above them, and nothing but blank
    lines, frame lines or a key hint follows the last option. The question is
    that line with up to 3 lines above it inside the frame (Claude: the
    command or file) and the lines between it and the options (Codex: the
    command), at most 4. A Codex prompt must show a command (``$ ...``) or
    name the file(s) it edits (a ``• Edited <file>``-like output line, then
    shown first in the question); without either it gives None. Option 1
    must be a plain Yes, and a menu whose question or options speak of
    auto-accept, a plan or trust gives None. The fingerprint covers the
    kind, the whole prompt body (Claude: up to the frame's top edge, a dashed
    inner rule not counting; Codex: up to and with its last ``•`` output
    line) and the option texts (not the mark: moving the cursor is the same
    question)."""
    yes = ASK_KINDS.get(kind)
    if yes is None or not isinstance(text, str):
        return None
    raw_lines = text.splitlines()[-ASK_LINES:]
    lines = [_ask_line(raw) for raw in raw_lines]
    opts = [(i, m) for i, (t, _) in enumerate(lines) if (m := _OPTION.fullmatch(t))]
    if not opts:
        return None
    last = opts[-1][0]
    if any(t and not _MENU_HINT.search(t) for t, _ in lines[last + 1:]):
        return None                       # the menu is not the last thing shown
    first = next((k for k in range(len(opts) - 1, -1, -1)
                  if opts[k][1][2] == "1" and _YES.fullmatch(opts[k][1][3])), None)
    if first is None:
        return None
    menu = [m for _, m in opts[first:]]
    if ([int(m[2]) for m in menu] != list(range(1, len(menu) + 1))
            or not any(_NO.match(m[3]) for m in menu[1:])
            or sum(1 for m in menu if m[1]) != 1):
        return None
    start = opts[first][0]
    q = next((i for i in range(start - 1, -1, -1) if lines[i][0].endswith("?")), None)
    if q is None or _NOT_PERMISSION.search(lines[q][0]) or any(
            _NOT_PERMISSION.search(m[3]) for m in menu):
        return None
    # On purpose: an open question offering "1. Yes / 2. No" with a cursor is
    # treated like a permission (Yes = 1, No = esc); it has the same shape.
    below = [t for t, _ in lines[q + 1:start] if t]
    above: "list[str]" = []
    if kind == "claude":
        for t, frame in reversed(lines[:q]):
            if frame or len(above) == _ASK_ABOVE:
                break
            if t:
                above.insert(0, t)
    # the fingerprint covers the whole prompt body: every line from its top
    # edge (a frame's edge or a solid rule, else the agent's last output
    # line) down to the options, so two diffs or two long commands differ
    body: "list[str]" = []
    if kind == "claude":
        for (t, frame), raw in zip(reversed(lines[:q]), reversed(raw_lines[:q])):
            if (frame and not _DASHED.issuperset(raw.strip(_SIDES))) or t.startswith(_OUTPUT):
                break
            if t:
                body.insert(0, t)
    else:
        # Codex: up to and with the agent's last output line (the edit or
        # command block); the prompt must name a command or an edited file
        for t, _ in reversed(lines[:q]):
            if t:
                body.insert(0, t)
            if t.startswith(_OUTPUT):
                break
        if any(_CODEX_COMMAND.match(t) for t in below):
            pass                                  # the command shows below the question
        else:
            named = [t for t in body if _CODEX_EDIT.match(t)
                     or _CODEX_COMMAND.match(t)]
            if not named:
                return None
            above = named[-1:]
    prompt = [*body, lines[q][0], *below]
    if kind == "claude":
        above = above[max(0, len(above) - (_ASK_SHOWN - 1 - len(below))):]
    shown = [*above, lines[q][0], *below][:_ASK_SHOWN]   # Codex: the file named first
    digest = hashlib.sha256("\n".join([kind, *prompt, "", *(m[3] for m in menu)])
                            .encode("utf-8")).hexdigest()
    return Ask(kind=kind, question=tuple(shown), fingerprint=digest, yes=yes)


def ask_read_argv(target: str) -> "list[str] | None":
    """``herdr [--machine L] agent read <pane> ...`` for its last ASK_LINES
    lines; None for a pane id herdr could take for an option."""
    return warn_read_argv(target, ASK_LINES)


def answer_argv(target: str, key: str) -> "list[str] | None":
    """``herdr [--machine L] agent send-keys <pane> <key>`` for a
    ``target_id``; None for a pane id herdr could take for an option or a key
    other than ``1``, ``y`` or ``esc``."""
    label, pane = split_target(target)
    if not pane or pane.startswith("-") or key not in ANSWER_KEYS:
        return None
    machine = [] if label == LOCAL else ["--machine", label]
    return ["herdr", *machine, "agent", "send-keys", pane, key]


def current_asks(values: "LiveValues") -> "dict[str, Ask] | None":
    """``values.asks`` without the agents that are gone from
    ``values.agent_list``, no longer blocked or now of another kind; None
    while either is unreadable."""
    if values.asks is None or values.agent_list is None:
        return None
    blocked = {a.pane: a.kind for a in values.agent_list if a.status == "blocked"}
    return {t: ask for t, ask in values.asks.items() if blocked.get(t) == ask.kind}


def current_warnings(values: "LiveValues") -> "list[str] | None":
    """``values.warnings`` without the targets that are gone from
    ``values.agent_list`` or no longer idle or done (the panes are read only
    every WARN_SECONDS, the agents every second); None while either is
    unreadable."""
    if values.warnings is None or values.agent_list is None:
        return None
    at_rest = {a.pane for a in values.agent_list if a.status in WARN_READ_STATUS}
    return [t for t in values.warnings if t in at_rest]


def agent_motion(info: "AgentInfo | None") -> "str | None":
    """How an agent key moves: "pulse" while it is blocked, "spin" while it
    works, None (still) otherwise."""
    if info is None:
        return None
    return {"blocked": "pulse", "working": "spin"}.get(info.status)


def agents_motion(counts: "AgentCounts | None") -> "str | None":
    """How an agents screen moves: "pulse" while one waits (it wins), "spin"
    while one works, None (still) otherwise."""
    if counts is None:
        return None
    if counts.waiting > 0:
        return "pulse"
    return "spin" if counts.working > 0 else None


def pulse_level(phase: int) -> float:
    """Face brightness for a pulse frame: full at 0, PULSE_LOW halfway, eased."""
    t = (phase % AGENT_STEPS) / AGENT_STEPS           # 0..1 over one pulse
    return 1.0 - (1.0 - PULSE_LOW) * (1 - math.cos(2 * math.pi * t)) / 2


def pick_player(statuses: "dict[str, str]", last_playing: "str | None") -> "str | None":
    """A playing player (the one last seen playing if it still is), else the
    last one seen playing if now paused, else any paused one, else None."""
    playing = sorted(n for n, s in statuses.items() if s == "Playing")
    if playing:
        return last_playing if last_playing in playing else playing[0]
    if statuses.get(last_playing) == "Paused":
        return last_playing
    paused = sorted(n for n, s in statuses.items() if s == "Paused")
    return paused[0] if paused else None


# ---- external calls ----------------------------------------------------------------
def _run(argv: "list[str]", timeout: float = CALL_TIMEOUT) -> "str | None":
    """stdout of a short command, or None if it is missing, fails or takes too long.
    A call to another machine (``--machine``) runs in its own process group,
    killed whole on timeout, so herdr's ssh child never outlives it."""
    if "--machine" in argv:
        return _run_group(argv, timeout)
    try:
        done = subprocess.run(argv, capture_output=True, text=True,
                              timeout=timeout, check=True)
    except (OSError, subprocess.SubprocessError):
        return None
    return done.stdout


def _run_group(argv: "list[str]", timeout: float) -> "str | None":
    try:
        proc = subprocess.Popen(argv, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, text=True, start_new_session=True)
    except OSError:
        return None
    with launch.tracked(proc):
        try:
            out, _ = proc.communicate(timeout=timeout)
        except subprocess.TimeoutExpired:
            _kill_group(proc)
            return None
        except BaseException:
            _kill_group(proc)
            raise
    return out if proc.returncode == 0 else None


def _kill_group(proc) -> None:
    """SIGKILL ``proc``'s whole process group, then reap it."""
    try:
        os.killpg(proc.pid, signal.SIGKILL)
    except OSError:
        pass                                  # already gone
    try:
        proc.communicate(timeout=1)
    except (OSError, ValueError, subprocess.SubprocessError):
        pass
    try:
        proc.wait(timeout=1)
    except subprocess.SubprocessError:
        pass


def _read(path: str) -> "str | None":
    try:
        with open(path, encoding="ascii", errors="replace") as f:
            return f.read()
    except OSError:
        return None


def _spawn(argv: "list[str]"):
    """A long-lived child whose stdout is read line by line (an event listener)."""
    return subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                            stdin=subprocess.DEVNULL, text=True, encoding="utf-8",
                            errors="replace", bufsize=1)


_VOLUME_EVENT = re.compile(r"\bon (sink|server)(\s|$)")
VOLUME_LISTENER = ["pactl", "subscribe"]
MEDIA_LISTENER = [
    "busctl", "--user", "monitor", "--json=short",
    "--match=type='signal',interface='org.freedesktop.DBus.Properties',"
    "member='PropertiesChanged',path='/org/mpris/MediaPlayer2'",
    "--match=type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',"
    "arg0namespace='org.mpris.MediaPlayer2'",
]


class _Listener:
    """One long-lived child read line by line (``pactl subscribe``, ``busctl
    monitor``). Started on demand; when it is missing or dies it is retried
    with backoff (1 s doubling to 30 s, reset once it delivers an event); it is
    always terminated and waited for, so no child outlives its session.
    ``on_line`` returns True for a relevant line, which wakes ``wake``."""

    def __init__(self, argv, spawn, mono, wake: threading.Event, on_line, name: str):
        self.argv, self._spawn, self._mono = argv, spawn, mono
        self._wake, self._on_line, self._name = wake, on_line, name
        self._lock = threading.Lock()   # stop() never misses a child being started
        self._proc = None
        self._backoff = BACKOFF_START
        self._retry_at = float("-inf")

    def ensure(self, stop: threading.Event) -> None:
        """Start the child if it is not running and its retry time has come."""
        with self._lock:
            if self._proc is not None:
                if self._proc.poll() is None:
                    return
                _reap(self._proc)               # died: callers fall back, retry later
                self._proc = None
                self._delay()
                return
            if stop.is_set() or self._mono() < self._retry_at:
                return
            try:
                proc = self._spawn(self.argv)
            except (OSError, subprocess.SubprocessError):
                self._delay()
                return
            self._proc = proc
        threading.Thread(target=self._read, args=(proc,), name=self._name,
                         daemon=True).start()

    def _delay(self) -> None:
        self._retry_at = self._mono() + self._backoff
        self._backoff = min(self._backoff * 2, BACKOFF_MAX)

    def alive(self) -> bool:
        with self._lock:
            return self._proc is not None and self._proc.poll() is None

    def kill(self) -> None:
        with self._lock:
            proc, self._proc = self._proc, None
        if proc is not None:
            _reap(proc)

    def _read(self, proc) -> None:
        """Wake for each relevant line, and at EOF too so the owner notices the
        child is gone and falls back to polling."""
        try:
            for line in proc.stdout:
                if self._on_line(line):
                    with self._lock:
                        if self._proc is proc:
                            self._backoff = BACKOFF_START    # it works: reset backoff
                    self._wake.set()
        except (OSError, ValueError):
            pass
        finally:
            try:
                proc.stdout.close()        # here, not in _reap: closing a pipe
            except (OSError, ValueError):  # another thread reads would block
                pass
        self._wake.set()


def _reap(proc) -> None:
    """Terminate (then kill) a child and wait for it, so none is left behind.
    Its pipe hits EOF and the reader thread closes it."""
    try:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=0.5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=0.5)
        else:
            proc.wait(timeout=0.5)
    except (OSError, subprocess.SubprocessError):
        pass


def parse_media_event(line: str) -> "tuple[str, str, str] | None":
    """A ``busctl monitor --json=short`` line -> ("changed", sender, "") for an
    MPRIS Player PropertiesChanged, ("owner", name, new_owner) for an MPRIS
    NameOwnerChanged (new_owner "" when the player left), else None."""
    try:
        msg = json.loads(line)
        data = msg["payload"]["data"]
        member = msg.get("member")
    except (ValueError, KeyError, TypeError):
        return None
    if not isinstance(data, list) or not data:
        return None
    if member == "PropertiesChanged" and data[0] == "org.mpris.MediaPlayer2.Player" \
            and isinstance(msg.get("sender"), str):
        return "changed", msg["sender"], ""
    if member == "NameOwnerChanged" and len(data) == 3 and isinstance(data[0], str) \
            and data[0].startswith(_MPRIS) and isinstance(data[2], str):
        return "owner", data[0], data[2]
    return None


class LiveSources:
    """Background threads keeping the live values fresh. Only the kinds passed
    to ``want`` are polled; a kind not wanted sleeps until it is, so with no
    live screens nothing runs at all. ``snapshot`` never waits on a call, and
    each kind has its own thread so a hung player cannot hold back the volume.

    - volume: re-read with wpctl when ``pactl subscribe`` reports a sink or
      server change, plus a safety read every ``volume_safety_seconds``.
      Without the listener it polls every ``volume_fallback_seconds``.
    - media: ``busctl monitor`` reports MPRIS PropertiesChanged and players
      coming and going; only the affected player is re-read, and everything is
      re-listed every ``media_safety_seconds``. Without the listener it polls
      every ``fast_seconds``, listing bus names at most every
      ``names_seconds``. Either way a player whose call failed is skipped for
      ``skip_seconds``.
    - system: every ``system_seconds``.
    - agent_warnings: every ``warn_seconds`` the agents of the latest agents
      reply (it polls agents too) that are Claude and idle or done have their
      last lines read (WARN_PARALLEL at a time, REMOTE_TIMEOUT each) and
      checked with ``pane_warning``. A round that lacked the agents reply or
      another machine's agents is followed after ``remote_seconds`` instead.
      ``snapshot`` keeps only warnings whose agent is still idle or done.
    - agent_asks: every ``ask_seconds`` the agents of the latest agents reply
      (it polls agents too) that are Claude or Codex and blocked have their
      last ASK_LINES lines read (WARN_PARALLEL at a time, REMOTE_TIMEOUT
      each) and parsed with ``parse_ask``; a pane whose Ask is known is read
      again only every ``ask_known_seconds``, and a failed read keeps the
      target's previous Ask. ``snapshot`` keeps only asks whose agent is
      still blocked.
    - agents: ``herdr api snapshot`` every ``agents_seconds``; the latest reply
      is kept for the jump to the next agent (``agents_text``). Every other
      machine in ``machines`` has its own thread asking ``herdr --machine
      <label> api snapshot`` every ``remote_seconds`` (at most
      REMOTE_TIMEOUT each, REMOTE_COLD_TIMEOUT for the first after start, a
      pause or going stale); the local poll merges in their latest replies
      younger than ``remote_stale_seconds`` and never waits on them. A
      machine logs one line when it goes stale and one when it is back.
    A missing or dead listener is retried with backoff.
    """

    def __init__(self, run=_run, read=_read, now=time.localtime, spawn=_spawn,
                 fast_seconds: float = FAST_SECONDS, system_seconds: float = SYSTEM_SECONDS,
                 volume_safety_seconds: float = SAFETY_SECONDS,
                 volume_fallback_seconds: float = VOLUME_FALLBACK_SECONDS,
                 media_safety_seconds: float = SAFETY_SECONDS,
                 names_seconds: float = NAMES_SECONDS, skip_seconds: float = SKIP_SECONDS,
                 agents_seconds: float = AGENTS_SECONDS, monotonic=time.monotonic,
                 machines: "list[MachineRef] | None" = None,
                 remote_seconds: float = REMOTE_AGENTS_SECONDS,
                 remote_stale_seconds: float = REMOTE_STALE_SECONDS,
                 warn_seconds: float = WARN_SECONDS, ask_seconds: float = ASK_SECONDS,
                 ask_known_seconds: float = ASK_KNOWN_SECONDS):
        self._run_cmd = run
        self._read_file = read
        self._now = now
        self._mono = monotonic
        self._period = {"media": fast_seconds, "system": system_seconds,
                        "agents": agents_seconds, "agent_warnings": warn_seconds,
                        "agent_asks": ask_seconds}
        self._volume_safety = volume_safety_seconds
        self._volume_fallback = volume_fallback_seconds
        self._media_safety = media_safety_seconds
        self._names_seconds = names_seconds
        self._skip_seconds = skip_seconds
        self._lock = threading.Lock()
        self._values = LiveValues()
        self._wanted: "frozenset[str]" = frozenset()
        self._wake = {k: threading.Event() for k in POLLED_KINDS}
        self._stop: "threading.Event | None" = None
        self._threads: "list[threading.Thread]" = []
        self._failing: "dict[str, float]" = {}       # kind -> when its error was last logged
        self._listeners = {
            "volume": _Listener(VOLUME_LISTENER, spawn, monotonic, self._wake["volume"],
                                lambda line: bool(_VOLUME_EVENT.search(line)),
                                "live-volume-events"),
            "media": _Listener(MEDIA_LISTENER, spawn, monotonic, self._wake["media"],
                               self._on_media_line, "live-media-events"),
        }
        # media (media thread only, except the event queue)
        self._media_events: "collections.deque[tuple[str, str, str]]" = collections.deque()
        self._last_playing: "str | None" = None
        self._names: "list[str]" = []
        self._names_at = float("-inf")
        self._skip_until: "dict[str, float]" = {}
        self._players: "dict[str, tuple[str, dict | None]]" = {}   # name -> (status, media)
        self._owners: "dict[str, str]" = {}                         # unique name -> name
        self._full_due = float("-inf")
        # system: the previous /proc/stat sample, dropped when system is not wanted
        self._prev_stat: "str | None" = None
        self._stat_gen = 0
        # agents: the latest herdr reply (ignored agents left out, and as
        # herdr gave it) and when it came (under the lock); agent_ignore
        self._agents_text: "str | None" = None
        self._agents_raw: "str | None" = None
        self._ignore: "tuple[str, ...]" = ()
        self._agents_at = float("-inf")
        # other machines (under the lock): the machines read (label -> tag, in
        # order), each remote one's thread wake-up event and latest readable
        # reply with when it came
        self._remote_seconds = remote_seconds
        self._warn_retry = False      # (warnings thread) retry soon: a new outage
        self._warn_outage: "tuple[bool, frozenset[str]]" = (False, frozenset())
        self._remote_stale = remote_stale_seconds
        self._tags: "dict[str, str]" = {LOCAL: ""}
        self._remote_wake: "dict[str, threading.Event]" = {}
        self._remote_reply: "dict[str, tuple[str, float]]" = {}
        # asks (under the lock): when each known Ask's pane was last read, and
        # a count bumped whenever a target's Ask must be read afresh
        self._ask_known = ask_known_seconds
        self._ask_read_at: "dict[str, float]" = {}
        self._ask_epoch: "dict[str, int]" = {}
        if machines is not None:
            self.set_machines(machines)

    # ---- public ------------------------------------------------------------------
    def want(self, kinds) -> None:
        """Poll exactly these kinds from now on (others sleep, keeping their value)."""
        polled = [k for k in kinds if k in POLLED_KINDS]
        new = frozenset([_SHARED_POLL.get(k, k) for k in polled]
                        + [_ALSO_POLL[k] for k in polled if k in _ALSO_POLL])
        with self._lock:
            added = new - self._wanted
            if "system" in self._wanted and "system" not in new:
                self._prev_stat = None        # a CPU average over a long sleep is useless
                self._stat_gen += 1
            changed = new != self._wanted
            self._wanted = new
        if changed:
            for k in _THREAD_KINDS:
                if k in added or k not in new:
                    self._wake[k].set()       # poll now / notice it is no longer wanted
            if "agents" in added:
                with self._lock:
                    remote_wakes = list(self._remote_wake.values())
                for e in remote_wakes:
                    e.set()

    def set_machines(self, machines) -> None:
        """Read the agents of exactly these machines (``MachineRef``s) from
        now on; a remote machine added gets its thread, one dropped loses it."""
        tags = {m.label: m.tag for m in machines} or {LOCAL: ""}
        with self._lock:
            if tags == self._tags:
                return
            self._tags = tags
            gone = [label for label in self._remote_wake if label not in tags]
            for label in gone:
                self._remote_wake.pop(label).set()
                self._remote_reply.pop(label, None)
            added = [label for label in tags if label != LOCAL
                     and label not in self._remote_wake]
            for label in added:
                self._remote_wake[label] = threading.Event()
            stop = self._stop if self._stop is not None and not self._stop.is_set() else None
        if stop is not None:
            for label in added:
                self._start_remote(label, stop)
        self._wake["agents"].set()            # show the new set of machines now

    def start(self) -> None:
        if self._stop is not None and not self._stop.is_set():
            return
        stop = self._stop = threading.Event()
        self._threads = [threading.Thread(target=self._loop, args=(k, stop),
                                          name=f"live-{k}", daemon=True)
                         for k in _THREAD_KINDS]
        for t in self._threads:
            t.start()
        with self._lock:
            remotes = list(self._remote_wake)
        for label in remotes:
            self._start_remote(label, stop)

    def stop(self) -> None:
        """End the threads and the listeners; waits at most half a second for
        the threads. They are daemons with their own stop flag, so a later
        start() never collides with them."""
        if self._stop is not None:
            self._stop.set()
        for e in self._wake.values():
            e.set()
        with self._lock:
            remote_wakes = list(self._remote_wake.values())
        for e in remote_wakes:
            e.set()
        for listener in self._listeners.values():
            listener.kill()
        deadline = time.monotonic() + 0.5
        for t in self._threads:
            t.join(timeout=max(0.0, deadline - time.monotonic()))
        self._threads = []

    def set_ignore(self, patterns) -> None:
        """Leave the agents these pad.yaml ``agent_ignore`` entries match out
        of every reply (slots, counts, the next agent, warnings) from the next
        poll on; ``include_ignored`` still gets them."""
        with self._lock:
            changed = tuple(patterns) != self._ignore
            self._ignore = tuple(patterns)
        if changed:
            self._wake["agents"].set()

    def agents_text(self, max_age: float = AGENTS_FRESH_SECONDS,
                    include_ignored: bool = False) -> "str | None":
        """The latest ``herdr api snapshot`` reply if it is at most ``max_age``
        seconds old, else None; the ignored agents only with
        ``include_ignored``. Never waits."""
        with self._lock:
            if self._mono() - self._agents_at > max_age:
                return None
            return self._agents_raw if include_ignored else self._agents_text

    def read_agents(self, include_ignored: bool = False) -> "str | None":
        """Ask this machine's herdr now (at most CALL_TIMEOUT), merged with the
        other machines' latest replies (never asked here), without the ignored
        agents unless ``include_ignored``; for callers off the pad loop."""
        text = self._read_all_agents()
        if include_ignored:
            return text
        with self._lock:
            ignore = self._ignore
        return drop_ignored(text, ignore)

    def read_pane(self, target: str, lines: int = PEEK_LINES,
                  timeout: float = PEEK_TIMEOUT) -> "str | None":
        """The last ``lines`` lines of the pane ``target`` (a ``target_id``)
        as herdr gives them, or None when it cannot be read in ``timeout``.
        Waits: for callers off the pad loop."""
        argv = warn_read_argv(target, lines)
        if argv is None:
            return None
        try:
            return self._run_cmd(argv, timeout=timeout)
        except Exception:  # noqa: BLE001 -- a failed read is "not answering"
            return None

    def read_ask(self, target: str) -> "Ask | None":
        """Read the pane ``target`` now (at most REMOTE_TIMEOUT) and parse its
        yes/no menu: the Ask, or None when the agent is not a known Claude or
        Codex agent or its pane shows no menu. Raises AskReadError when the
        pane could not be read. Waits: for callers off the pad loop."""
        with self._lock:
            asks, agent_list = self._values.asks, self._values.agent_list
        kind = asks[target].kind if asks and target in asks else next(
            (a.kind for a in agent_list or () if a.pane == target), None)
        argv = ask_read_argv(target)
        if kind not in ASK_KINDS or argv is None:
            return None
        try:
            page = self._run_cmd(argv, timeout=REMOTE_TIMEOUT)
        except Exception as e:  # noqa: BLE001 -- any failure is "not answering"
            raise AskReadError(target) from e
        if page is None:
            raise AskReadError(target)
        return parse_ask(kind, page)

    def send_answer(self, target: str, key: str) -> bool:
        """Send ``key`` to the pane ``target`` with ``answer_argv`` (at most
        REMOTE_TIMEOUT): True once herdr took it; False for a refused pane or
        key (never run) or a call that failed or timed out. Waits: for
        callers off the pad loop, after a fresh ``read_ask``."""
        argv = answer_argv(target, key)
        if argv is None:
            return False
        try:
            sent = self._run_cmd(argv, timeout=REMOTE_TIMEOUT) is not None
        except Exception:  # noqa: BLE001 -- any failure is "not answering"
            return False
        if sent:
            self._forget_ask(target)          # answered: what it asks next is new
        return sent

    def _read_all_agents(self) -> "str | None":
        with self._lock:
            tags = dict(self._tags)
        local = self._run_cmd(HERDR_SNAPSHOT) if LOCAL in tags else None
        if list(tags) == [LOCAL]:
            return local                      # this machine only: herdr's own reply
        now = self._mono()
        with self._lock:
            replies = {}
            for label in tags:
                if label == LOCAL:
                    replies[label] = local
                    continue
                text, at = self._remote_reply.get(label, (None, float("-inf")))
                replies[label] = text if now - at <= self._remote_stale else None
        return merge_snapshots(replies, tags)

    def snapshot(self) -> LiveValues:
        now = self._now()
        with self._lock:
            values = dataclasses.replace(self._values)
        values.warnings = current_warnings(values)
        values.asks = current_asks(values)
        values.clock = time.strftime("%H:%M", now)
        values.weekday = time.strftime("%a", now)
        return values

    # ---- threads -----------------------------------------------------------------
    def _loop(self, kind: str, stop: threading.Event) -> None:
        wake = self._wake[kind]
        listener = self._listeners.get(kind)
        while not stop.is_set():
            wake.clear()
            if kind not in self._wanted:
                if listener is not None:
                    listener.kill()
                if kind == "media":
                    self._full_due = float("-inf")   # re-read everything when wanted
                wake.wait()                   # asleep until wanted again (or stopped)
                continue
            if listener is not None:
                listener.ensure(stop)
            try:
                fields = getattr(self, "_poll_" + kind)()
                self._recovered(kind)
            except Exception:  # noqa: BLE001 -- must never kill the thread
                self._log_failure(kind)
                fields = {"system": {"cpu": None, "mem": None},
                          "agents": {"agents": None, "agent_list": None},
                          "agent_warnings": {"warnings": None},
                          "agent_asks": {"asks": None}}.get(kind, {kind: None})
            if not stop.is_set():
                with self._lock:
                    for k, v in fields.items():
                        setattr(self._values, k, v)
            wake.wait(self._wait_seconds(kind))

    def _start_remote(self, label: str, stop: threading.Event) -> None:
        t = threading.Thread(target=self._remote_loop, args=(label, stop),
                             name=f"live-agents-{label}", daemon=True)
        self._threads.append(t)
        t.start()

    def _remote_loop(self, label: str, stop: threading.Event) -> None:
        """Keep machine ``label``'s latest readable herdr reply while agents
        are wanted, until the machine is dropped or the sources stop."""
        with self._lock:
            wake = self._remote_wake.get(label)
        health = self._new_health()
        while wake is not None and not stop.is_set():
            wake.clear()
            if "agents" not in self._wanted:
                wake.wait()
                # back from a pause: give ssh its cold start, and do not count
                # the pause as the machine being silent
                health.cold = True
                if not health.stale:
                    health.last_ok = self._mono()
            else:
                text = self._poll_remote(label, health)
                if text is not None and not stop.is_set():
                    with self._lock:
                        if self._remote_wake.get(label) is wake:
                            self._remote_reply[label] = (text, self._mono())
                wake.wait(self._remote_seconds)
            with self._lock:
                if self._remote_wake.get(label) is not wake:
                    return                    # dropped (or dropped and added again)

    def _new_health(self) -> _RemoteHealth:
        return _RemoteHealth(cold=True, last_ok=self._mono())

    def _poll_remote(self, label: str, health: _RemoteHealth) -> "str | None":
        """Ask machine ``label``'s herdr once; its readable reply or None.
        Logs at INFO once when the machine has not answered for
        ``remote_stale_seconds`` and once when it answers again."""
        timeout = REMOTE_COLD_TIMEOUT if health.cold else REMOTE_TIMEOUT
        health.cold = False
        start = self._mono()
        try:
            text = self._run_cmd(["herdr", "--machine", label, "api", "snapshot"],
                                 timeout=timeout)
        except Exception:  # noqa: BLE001 -- must never kill the thread
            self._log_failure(f"agents-{label}")
            text = None
        now = self._mono()
        if _herdr_snapshot(text) is not None:
            if health.stale:
                log.info("%s: back after %d s, answered in %.1f s",
                         label, round(now - health.last_ok), now - start)
            health.stale, health.last_ok = False, now
            return text
        if not health.stale and now - health.last_ok > self._remote_stale:
            health.stale = health.cold = True
            log.info("%s: not answering (timeout %.1f s)", label, timeout)
        return None

    def _wait_seconds(self, kind: str) -> float:
        if kind == "agent_warnings" and self._warn_retry:
            return min(self._remote_seconds, self._period[kind])
        if kind in ("system", "agents", "agent_warnings", "agent_asks"):
            return self._period[kind]
        alive = self._listeners[kind].alive()
        if kind == "volume":
            return self._volume_safety if alive else self._volume_fallback
        if alive:
            return max(0.05, self._full_due - self._mono())
        return self._period[kind]

    def _log_failure(self, kind: str) -> None:
        """Log a source error once, then at most every ERROR_LOG_SECONDS."""
        now = self._mono()
        last = self._failing.get(kind)
        if last is None or now - last >= ERROR_LOG_SECONDS:
            self._failing[kind] = now
            log.exception("live %s source error", kind)

    def _recovered(self, kind: str) -> None:
        if self._failing.pop(kind, None) is not None:
            log.info("live %s source recovered", kind)

    # ---- volume ------------------------------------------------------------------
    def _poll_volume(self) -> dict:
        return {"volume": parse_wpctl(self._run_cmd(
            ["wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@"]))}

    # ---- media -------------------------------------------------------------------
    def _on_media_line(self, line: str) -> bool:
        event = parse_media_event(line)
        if event is None:
            return False
        self._media_events.append(event)
        return True

    def _list_names(self) -> "list[str]":
        out = self._run_cmd(["busctl", "--user", "--json=short", BUSCTL_TIMEOUT, "call",
                             "org.freedesktop.DBus", "/org/freedesktop/DBus",
                             "org.freedesktop.DBus", "ListNames"])
        try:
            names = json.loads(out)["data"][0] if out else []
        except (ValueError, KeyError, IndexError, TypeError):
            names = []
        return [n for n in names if isinstance(n, str) and n.startswith(_MPRIS)]

    def _player_names(self) -> "list[str]":
        """Bus names of the players, listed at most every ``names_seconds``."""
        now = self._mono()
        if now - self._names_at >= self._names_seconds:
            self._names = self._list_names()
            self._names_at = now
        return self._names

    def _read_player(self, name: str, now: float,
                     skip: bool = True) -> "tuple[str, dict | None] | None":
        """One player's state; a failed call (timeout, gone) skips it for a while,
        unless ``skip`` is False."""
        if self._skip_until.get(name, float("-inf")) > now:
            return None
        out = self._run_cmd(
            ["busctl", "--user", "--json=short", BUSCTL_TIMEOUT, "get-property", name,
             "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player",
             "PlaybackStatus", "Metadata"])
        if out is None:
            if skip:
                self._skip_until[name] = now + self._skip_seconds
            self._names_at = float("-inf")       # list again on the next poll
            return None
        return parse_player(out)

    def _owner_of(self, name: str) -> "str | None":
        out = self._run_cmd(["busctl", "--user", "--json=short", BUSCTL_TIMEOUT, "call",
                             "org.freedesktop.DBus", "/org/freedesktop/DBus",
                             "org.freedesktop.DBus", "GetNameOwner", "s", name])
        try:
            owner = json.loads(out)["data"] if out else None
        except (ValueError, KeyError, TypeError):
            return None
        return owner if isinstance(owner, str) else None

    def _poll_media(self) -> dict:
        now = self._mono()
        if not self._listeners["media"].alive():
            self._media_events.clear()
            self._full_due = float("-inf")       # the listener restarts with a full read
            players = {}
            for name in self._player_names():
                got = self._read_player(name, now)
                if got is not None:
                    players[name] = got
            self._players = players
        elif now >= self._full_due:
            self._media_events.clear()           # a full read covers them
            self._refresh_players(now)
        else:
            self._apply_media_events(now)
        self._skip_until = {n: t for n, t in self._skip_until.items() if t > now}
        return {"media": self._chosen_media()}

    def _refresh_players(self, now: float) -> None:
        """The safety pass with a listener: list and read every player."""
        names = self._list_names()
        self._names, self._names_at = names, now
        known = set(self._owners.values())
        self._owners = {u: n for u, n in self._owners.items() if n in names}
        for name in names:
            if name not in known:
                owner = self._owner_of(name)
                if owner:
                    self._owners[owner] = name
        players = {}
        for name in names:
            got = self._read_player(name, now)
            if got is not None:
                players[name] = got
        self._players = players
        self._full_due = now + self._media_safety

    def _apply_media_events(self, now: float) -> None:
        while self._media_events:
            kind, who, new_owner = self._media_events.popleft()
            if kind == "owner":
                self._owners = {u: n for u, n in self._owners.items() if n != who}
                self._players.pop(who, None)
                if new_owner:                     # a player arrived (or changed hands)
                    self._owners[new_owner] = who
                    self._skip_until.pop(who, None)
                    # It may not have exported its object yet: a failure is
                    # not skipped, the next safety pass reads it again.
                    got = self._read_player(who, now, skip=False)
                    if got is not None:
                        self._players[who] = got
                continue
            name = self._owners.get(who)
            if name is None:                      # a player we do not know yet
                self._media_events.clear()
                self._refresh_players(now)
                return
            got = self._read_player(name, now)
            if got is None:
                self._players.pop(name, None)
            else:
                self._players[name] = got

    def _chosen_media(self) -> "dict | None":
        players = self._players
        pick = pick_player({n: s for n, (s, _) in players.items()}, self._last_playing)
        if pick is not None and players[pick][0] == "Playing":
            self._last_playing = pick
        return players[pick][1] if pick is not None else None

    # ---- agents ------------------------------------------------------------------
    def _poll_agents(self) -> dict:
        raw = self._read_all_agents()
        with self._lock:
            ignore = self._ignore
        text = drop_ignored(raw, ignore)
        counts = parse_herdr(text)
        agent_list = parse_agent_slots(text)
        with self._lock:
            self._agents_text = text if counts is not None else None
            self._agents_raw = raw if counts is not None else None
            self._agents_at = self._mono()
        if agent_list is not None:
            blocked = {a.pane for a in agent_list if a.status == "blocked"}
            with self._lock:
                gone = [t for t in self._ask_read_at if t not in blocked]
            for target in gone:
                self._forget_ask(target)      # its next menu may be another one
        return {"agents": counts, "agent_list": agent_list}

    def _forget_ask(self, target: str) -> None:
        """Have ``target``'s pane read afresh in the next asks round."""
        with self._lock:
            self._ask_read_at.pop(target, None)
            self._ask_epoch[target] = self._ask_epoch.get(target, 0) + 1

    def _poll_agent_warnings(self) -> dict:
        """The targets whose pane warns (slot order); None when herdr is
        unreadable or every pane read failed."""
        text = self.agents_text()
        missing = text is None
        if missing:
            text = self.read_agents()
        snap = _herdr_snapshot(text)
        with self._lock:
            remotes = [label for label in self._tags if label != LOCAL]
        stale = frozenset(label for label in remotes
                          if label in ((snap or {}).get("stale_machines") or []))
        agents = parse_agent_slots(text)
        self._note_warn_outage(missing or agents is None, stale)
        if agents is None:
            return {"warnings": None}
        reads = [(a.pane, argv) for a in agents
                 if a.kind == "claude" and a.status in WARN_READ_STATUS
                 and (argv := warn_read_argv(a.pane)) is not None]
        if not reads:
            return {"warnings": []}

        def read(argv):
            try:
                return self._run_cmd(argv, timeout=REMOTE_TIMEOUT)
            except Exception:  # noqa: BLE001 -- one pane must not end the round
                return None
        with concurrent.futures.ThreadPoolExecutor(
                max_workers=WARN_PARALLEL, thread_name_prefix="live-warn") as pool:
            pages = list(pool.map(read, [argv for _, argv in reads]))
        if all(p is None for p in pages):
            return {"warnings": None}
        return {"warnings": [pane for (pane, _), page in zip(reads, pages)
                             if pane_warning(page) is not None]}

    def _poll_agent_asks(self) -> dict:
        """target -> Ask for the blocked Claude/Codex agents whose pane shows
        a yes/no menu; None when herdr is unreadable or every read failed
        with no Ask known. A known Ask's pane is read again only after
        ``ask_known_seconds``; a failed read keeps the previous Ask."""
        text = self.agents_text()
        if text is None:
            text = self.read_agents()
        agents = parse_agent_slots(text)
        if agents is None:
            return {"asks": None}
        blocked = [a for a in agents if a.kind in ASK_KINDS and a.status == "blocked"
                   and ask_read_argv(a.pane) is not None]
        if not blocked:
            return {"asks": {}}
        now = self._mono()
        with self._lock:
            prev = dict(self._values.asks or {})
            read_at = dict(self._ask_read_at)
            epoch = dict(self._ask_epoch)

        def known(a):
            """Its Ask from an earlier round (None once forgotten: unblocked
            or answered since, so its menu may be another one)."""
            ask = prev.get(a.pane) if a.pane in read_at else None
            return ask if ask is not None and ask.kind == a.kind else None
        asks: "dict[str, Ask]" = {}
        fresh: "dict[str, float]" = {}           # target -> when its Ask was read
        reads = []
        for a in blocked:
            if known(a) is not None and now - read_at[a.pane] < self._ask_known:
                asks[a.pane], fresh[a.pane] = known(a), read_at[a.pane]
            else:
                reads.append(a)

        def read(argv):
            try:
                return self._run_cmd(argv, timeout=REMOTE_TIMEOUT)
            except Exception:  # noqa: BLE001 -- one pane must not end the round
                return None
        pages = []
        if reads:
            with concurrent.futures.ThreadPoolExecutor(
                    max_workers=WARN_PARALLEL, thread_name_prefix="live-ask") as pool:
                pages = list(pool.map(read, [ask_read_argv(a.pane) for a in reads]))
        for a, page in zip(reads, pages):
            if page is None:
                if known(a) is not None:          # a flaky read: keep what it asked
                    asks[a.pane] = known(a)
                    fresh[a.pane] = read_at[a.pane]        # ... and retry next round
            elif (ask := parse_ask(a.kind, page)) is not None:
                asks[a.pane], fresh[a.pane] = ask, now
        if reads and not asks and all(p is None for p in pages):
            return {"asks": None}
        with self._lock:
            for t in [t for t in asks if self._ask_epoch.get(t, 0) != epoch.get(t, 0)]:
                del asks[t]                       # forgotten meanwhile: read it afresh
                fresh.pop(t, None)
            self._ask_read_at = fresh
        return {"asks": asks}

    def _note_warn_outage(self, missing: bool, stale: "frozenset[str]") -> None:
        """Retry the warnings soon once per outage: only when what the round
        missed (no fresh reply, the stale machines) differs from the last
        round's. A machine that stays down falls back to WARN_SECONDS."""
        outage = (missing, stale)
        self._warn_retry = outage != (False, frozenset()) and outage != self._warn_outage
        self._warn_outage = outage

    # ---- system ------------------------------------------------------------------
    def _poll_system(self) -> dict:
        with self._lock:
            prev, gen = self._prev_stat, self._stat_gen
        stat = self._read_file("/proc/stat")
        cpu = None
        if stat is not None and prev is not None:
            try:
                cpu = cpu_percent(prev, stat)
            except ValueError:
                cpu = None
        with self._lock:
            if gen == self._stat_gen:            # not dropped meanwhile
                self._prev_stat = stat
        try:
            mem = mem_percent(self._read_file("/proc/meminfo") or "")
        except ValueError:
            mem = None
        return {"cpu": cpu, "mem": mem}


# ---- drawing -------------------------------------------------------------------------
def live_fields(kind: str, values: LiveValues):
    """The part of ``values`` a ``kind`` screen shows (its picture changes with it)."""
    if kind == "volume":
        return values.volume
    if kind == "media":
        return values.media and (values.media.get("title"), values.media.get("artist"),
                                 bool(values.media.get("playing")))
    if kind == "clock":
        return values.clock, values.weekday
    if kind == "system":
        return values.cpu, values.mem
    if kind == "agents":
        a = values.agents
        return a and (a.working, a.waiting)
    if kind == "agent_warnings":
        return None if values.warnings is None else tuple(values.warnings)
    if kind == "agent":
        return values.agent_list and tuple(dataclasses.astuple(a) for a in values.agent_list)
    return None             # the timer is redrawn by the runner's animation


def render_live(kind: str, values: LiveValues, *, color=None, style=R.DEFAULT_STYLE,
                key_px: int = R.KEY_PX, nudge_x: float = 0.0,
                nudge_y: float = 0.0, slot: int = 1) -> Image.Image:
    """Draw one live screen in the pad's key style with the key's colour.
    ``slot`` picks the agent an "agent" screen shows."""
    S, C = R.S, R.CENTER
    img, d, ink, accent, slate_bar, lw = R.live_face(color, style, nudge_x, nudge_y)
    ox, oy = nudge_x * S, nudge_y * S
    cx = C + ox
    upper = style in ("slate", "neon")
    faint = (*ink[:3], 150)
    level = 1.0                                     # face brightness (the agents pulse)

    def text(t, frac, cy, fill=ink, caps=upper):
        R._live_text(d, t, frac, cx, S * cy + oy, fill, upper=caps)

    if kind == "volume":
        vol = values.volume
        muted = vol is not None and vol[1]
        R._draw_icon(img, "mute" if muted else "volume", cx, S * 0.33 + oy, S * 0.14,
                     ink, lw, None)
        if muted:
            text("Muted", 0.15, 0.60)
        else:                                       # unreadable: "--" and an empty track
            text("--" if vol is None else f"{vol[0]}%", 0.15, 0.60)
            R._level_bar(d, accent, None if vol is None else vol[0] / 100, cx,
                         S * 0.80 + oy)
            slate_bar = False
    elif kind == "media":
        m = values.media
        if m:
            R._draw_icon(img, "play" if m.get("playing") else "pause", cx, S * 0.25 + oy,
                         S * 0.10, ink, lw, None)
            text(m.get("title") or "", 0.14, 0.52, caps=False)
            if m.get("artist"):
                text(m["artist"], 0.11, 0.67, faint, caps=False)
        else:
            text("Nothing", 0.14, 0.38, faint)          # "Nothing playing", two lines
            text("playing", 0.14, 0.56, faint)
    elif kind == "clock":
        text(values.clock or "--:--", 0.26, 0.40, caps=False)
        if values.weekday:
            text(values.weekday, 0.12, 0.61)
    elif kind == "system":
        for i, (name, v) in enumerate((("CPU", values.cpu), ("MEM", values.mem))):
            cy = 0.26 + 0.30 * i
            text(f"{name} {'--' if v is None else f'{v}%'}", 0.12, cy)
            R._level_bar(d, accent, None if v is None else v / 100, cx,
                         S * (cy + 0.12) + oy, width=0.56)
        slate_bar = False
    elif kind == "timer":
        st = values.timer
        if st is None:
            text("--:--", 0.22, 0.50, caps=False)
        else:
            if st.done and st.flash_on:
                # the bright half of the done flash: the face filled with the
                # key colour (vivid already is: there, filled with its ink)
                fill = accent[:3] if upper else ink[:3]
                img, d, ink, accent, _, lw = R.live_face(fill, "vivid", nudge_x, nudge_y)
            secs = max(0, math.ceil(st.remaining - 1e-9))
            paused = not st.running and not st.done and st.remaining < st.total
            if paused:
                R._draw_icon(img, "pause", cx, S * 0.24 + oy, S * 0.07, faint, lw, None)
            text(format_remaining(secs), 0.22, 0.50, faint if paused else ink, caps=False)
            R._level_bar(d, accent, secs / st.total if st.total else 0, cx, S * 0.76 + oy)
        slate_bar = False
    elif kind == "agents":
        a = values.agents
        motion = agents_motion(a)
        if a is None:                                   # herdr missing or not running
            text("--", 0.30, 0.52)
        elif motion is None:
            text("All quiet", 0.13, 0.48, faint)
        elif motion == "spin":                      # nothing waits: no "0", a turning ring
            _spinner(d, cx, S * 0.38 + oy, accent, lw, values.agents_phase)
            text(f"{a.working} working", 0.12, 0.68, faint)
        else:
            text(str(a.waiting), 0.30, 0.40, accent, caps=False)
            text(f"{a.working} working", 0.12, 0.68, faint)
        if motion == "pulse":
            level = pulse_level(values.agents_phase)
    elif kind == "agent":
        info = slot_agent(values.agent_list, slot)
        if values.agent_list is None:                   # herdr missing or not running
            text("--", 0.30, 0.52)
        elif info is None:                              # fewer agents than this slot
            text("\u2014", 0.30, 0.50, faint)
        else:
            _agent_mark(d, cx, S * 0.28 + oy, info.status, ink, accent, lw,
                        values.agents_phase)
            text(info.title or info.kind or "?", 0.12, 0.53, caps=False)
            text(_agent_status_line(info), 0.10, 0.68, faint)
            if values.asks and info.pane in values.asks:
                _ask_badge(d, cx, oy)
            if info.status == "blocked":
                level = pulse_level(values.agents_phase)
    elif kind == "agent_warnings":
        w = values.warnings
        if w is None:                                   # herdr missing or not running
            text("--", 0.30, 0.52)
        else:                                           # amber while any warns, else dim
            big = _amber() if w else faint
            text(str(len(w)), 0.30, 0.40, big, caps=False)
            text("Warnings", 0.12, 0.68, faint)
    if slate_bar:
        R._slate_bar(d, accent, ox, oy)
    return _brightness(R._finish(img, key_px, nudge_x, nudge_y), level)


def _amber() -> "tuple[int, int, int]":
    """The theme's yellow: the colour of a warning."""
    from ._color import parse_color
    try:
        return parse_color("yellow")
    except ValueError:
        return (219, 188, 127)


def _ask_badge(d, cx, oy) -> None:
    """The small "?" at the top right of an agent key whose agent waits on a
    yes/no menu the pad can answer (agents:answer)."""
    S = R.S
    r = S * 0.11
    bx, by = cx + S * 0.25, S * 0.22 + oy
    d.ellipse([bx - r, by - r, bx + r, by + r], fill=_amber())
    R._live_text(d, "?", 0.17, bx, by, R.DARK_FG, upper=False)


def _spinner(d, cx, cy, col, lw, phase: int) -> None:
    """A faint ring with a quarter arc turned 1/AGENT_STEPS per frame: the
    main element of an agents face while agents work and none waits."""
    r = R.S * 0.17
    w = max(2, int(lw * 1.1))
    box = [cx - r, cy - r, cx + r, cy + r]
    d.ellipse(box, outline=(*col[:3], 60), width=w)
    start = (phase % AGENT_STEPS) * 360 / AGENT_STEPS - 90
    d.arc(box, start, start + 90, fill=col, width=w)


_AGENT_WORDS = {"blocked": "Blocked", "done": "Done", "working": "Working", "idle": "Idle"}


def _agent_status_line(info: AgentInfo) -> str:
    """The line under an agent's title: its status word, led by the tag of the
    machine it runs on ("B \u00b7 Blocked"); just the word for a local agent."""
    word = _AGENT_WORDS[info.status]
    return f"{info.machine} \u00b7 {word}" if info.machine else word


def _agent_mark(d, cx, cy, status, ink, accent, lw, phase: int) -> None:
    """An agent key's status mark: a filled dot (blocked), a ring (done), the
    turning spinner (working), a faint ring (idle)."""
    if status == "working":
        _spinner(d, cx, cy, accent, lw, phase)
        return
    r = R.S * 0.12
    w = max(2, int(lw * 1.1))
    box = [cx - r, cy - r, cx + r, cy + r]
    if status == "blocked":
        d.ellipse(box, fill=accent)
    elif status == "done":
        d.ellipse(box, outline=accent, width=w)
    else:
        d.ellipse(box, outline=(*ink[:3], 90), width=w)


def _brightness(img: Image.Image, level: float) -> Image.Image:
    """``img`` (RGB) at ``level`` of its brightness."""
    if level >= 1.0:
        return img
    return img.point([int(v * level + 0.5) for v in range(256)] * 3)
