# streamdock

A Linux pad program for the **Stream Dock N1** (USB `5548:1002`) and the older
M18 (`5548:1000`). It talks to the pad directly over USB, draws the key
pictures, and runs what each key does. It keeps your keys in **sets** (folders
of YAML under `~/.config/streamdock`) and shows live tiles such as volume, the
song playing, a clock, CPU and memory, and the state of your coding agents.
[Berth](https://github.com/twodxme/berth) is the editor for those sets.

This is a fork of [stevemurr/streamdock](https://github.com/stevemurr/streamdock)
by Steve Murr (MIT), which began as a macOS app. The Linux driver and the sets
mode are added here; the original macOS text is kept further down, under
"Upstream: the native macOS app".

> **A set can run shell commands.** Every key may carry a raw command, so a set
> from someone else can do anything you can. Read a shared set before you make
> it live.

## Quick start on Arch / Omarchy

Needs `python`, `python-hidapi`, `python-pillow`, `python-typer` and
`python-yaml`. Optional: `ffmpeg` (video and animated key pictures) and
`herdr` (the agent tiles).

```bash
sudo pacman -S --needed python python-hidapi python-pillow python-typer python-yaml
# optional
sudo pacman -S --needed ffmpeg

git clone https://github.com/twodxme/streamdock && cd streamdock
uv tool install .            # puts `streamdock` in ~/.local/bin
```

Or build the package: copy `packaging/PKGBUILD` into an empty folder and run
`makepkg -si` there (it builds the tagged release tarball, so it works once a
release exists).

Then put the two files from `packaging/` in place (the package does this for you):

- `streamdock.service` into `/usr/lib/systemd/user/` (the user unit; with
  `uv tool install` use a drop-in that points `ExecStart` at
  `~/.local/bin/streamdock`, see "Linux quick start" below);
- `70-streamdock.rules` into `/usr/lib/udev/rules.d/` (lets the logged-in user
  open the pad without root), then `sudo udevadm control --reload && sudo udevadm trigger`.

Start it with `systemctl --user enable --now streamdock`. With no sets yet it
writes a starter set called "Default". Edit the keys with
[Berth](https://github.com/twodxme/berth), or by hand (see "Linux, sets mode").

---

## Upstream: the native macOS app

What follows is the original README of
[stevemurr/streamdock](https://github.com/stevemurr/streamdock), kept for the
macOS app and the shared protocol notes. The Linux sections further on
("Linux quick start", "Linux, sets mode") describe this fork.

<div align="center">

# StreamDock

**A native macOS editor and runtime for MiraBox / Ajazz / HOTSPOTEK
"Stream Dock" macropads — no vendor software required.**

![macOS 14+](https://img.shields.io/badge/macOS-14%2B-black?logo=apple)
![SwiftUI](https://img.shields.io/badge/SwiftUI-native-orange?logo=swift)
![Python 3.9+](https://img.shields.io/badge/Python-3.9%2B-3776ab?logo=python&logoColor=white)
![License: MIT](https://img.shields.io/badge/License-MIT-green)

<img src="docs/streamdock-app.png" alt="The StreamDock editor: deck grid, page list, and key inspector" width="880">

</div>

StreamDock talks directly to the Elgato-Stream-Deck-style macropad that
enumerates over USB as **`HOTSPOTEKUSB HID DEMO`** (`0x5548:0x1000`, sold as
VSD Inside M18 and relatives), using a community-reverse-engineered wire
protocol. A SwiftUI app is the primary editor and runtime; a userspace
**Python driver + CLI** covers diagnostics and headless use. Built and
verified on macOS (Apple Silicon).

## Highlights

- **Native editor** — 3×5 deck grid with drag-and-drop, named pages, and a
  key inspector: icons, colors, images, meter levels, live device preview.
- **Typed actions** — open apps, run shell commands, inline
  Python/Bash/Zsh/AppleScript with syntax highlighting and language
  detection, script files, page switches, deck sleep. Test-run any action
  and capture its output without touching the device.
- **Hardware paging** — the three buttons under the screen page
  previous / home / next out of the box.
- **Macros (key references)** — any key's script can press other keys and
  switch pages through a local control socket, `streamdock` helper CLI, and
  Python bridge, with loop protection.
- **Secrets** — AES-GCM-encrypted environment store backed by the login
  Keychain; commands reference `$TOKEN`, configs stay clean.
- **Runtime** — menu-bar app, launch-at-login, keep-alive, auto reconnect,
  idle screen-off, config hot-reload.
- **Phone controls** — optional local-network web server with a responsive button
  grid and page switching; no editor, configuration, or secrets are exposed.

## Quick start: build the native macOS app

The SwiftUI app is the primary way to use StreamDock. It requires macOS 14 or
newer and the full Xcode application; the Python environment and `hidapi` are
not required for the native app.

From a clone of this repository, open the project:

```bash
open macos/StreamDock.xcodeproj
```

In Xcode, select the **StreamDock** scheme and **My Mac**, then press **Run**
(`Cmd-R`). The app provides the deck editor, typed actions, app and script
pickers, captured command output, menu-bar runtime, launch-at-login, and a
native IOHID driver.

To build a Release app and install it in `/Applications` from the command line:

```bash
xcodebuild \
  -project macos/StreamDock.xcodeproj \
  -scheme StreamDock \
  -configuration Release \
  -derivedDataPath .build/xcode \
  build

ditto .build/xcode/Build/Products/Release/StreamDock.app \
  /Applications/StreamDock.app
open /Applications/StreamDock.app
```

On first launch, StreamDock imports the first existing YAML or legacy TOML
configuration it finds under `~/.config/streamdock/`. It then stores the native
configuration at `~/Library/Application Support/StreamDock/config.yaml`.

See [`macos/README.md`](macos/README.md) for native architecture and
verification details.

## Web access (phone controls)

StreamDock can serve your live deck as a responsive web interface for a phone,
tablet, or browser on the same local network. In the macOS app, open
**Settings → Phone Controls**, enable **Serve button interface on local
network**, choose a port, and save the configuration. Then open the displayed
**Phone URL** on the other device.

<div align="center">
<img src="docs/streamdock-web-access.png" alt="StreamDock Settings showing the local-network Phone Controls web server" width="720">
</div>

The page mirrors the 15 deck buttons and page tabs, but does not expose the
editor, configuration, or secrets. Web presses can run the same actions as the
physical deck, so the server is disabled by default and should only be enabled
on a network you trust.

## Python CLI (optional)

The Python driver and CLI remain useful for hardware diagnostics, one-shot
commands, and headless operation:

```bash
uv sync
uv run streamdock info                   # what pad is attached; reads the running service's state, never opens the device
uv run streamdock color 0 '#00c800'      # top-left key green
uv run streamdock brightness 80
uv run streamdock watch                  # stream button presses
```

The Python CLI requires the separate `hidapi` setup described below. The old
browser-based editor has been removed.

## Key references (macros)

While the macOS app is running, any key's script can **press other keys and
switch pages** — so one key can compose a macro out of existing keys. The app
hosts a local control socket; every action it launches gets a small
`streamdock` helper CLI on `PATH` and a `streamdock` Python module on
`PYTHONPATH`, both of which talk to that socket.

From a shell command or inline Bash/Zsh:

```bash
streamdock press 4                    # press position 4 on the active page
streamdock press "Amber" --page main  # press by label, on a specific page
streamdock page media                 # switch page (also: next / prev / first)
streamdock list                       # every key: page, position, label
streamdock status                     # the app's device status line
```

From inline Python:

```python
import streamdock

streamdock.key(4).press()
streamdock.press("Amber", page="main")
streamdock.switch_page("next")
print(streamdock.list_keys())
```

From AppleScript, shell out (native AppleScript actions are landing
separately):

```applescript
do shell script "streamdock press 4"
```

Key references resolve by position digits (`4`) or case-insensitive label
(`amber`); without `--page` the currently active page is used. The app injects
these variables into every action's environment:

| Variable | Meaning |
|---|---|
| `STREAMDOCK_SOCKET` | path of the app's control socket |
| `STREAMDOCK_KEY` | position of the key that launched the action |
| `STREAMDOCK_PAGE` | page that key lives on |
| `STREAMDOCK_PRESS_DEPTH` | how many chained presses deep the action is |

Chained presses carry that depth counter, and the app refuses presses at depth
**8** with `press depth limit reached (possible macro loop)` — so an accidental
A→B→A cycle fizzles out instead of forking forever.

## Python CLI installation

Needs the native **hidapi** library (the Python `hidapi` binding links against it):

```bash
brew install hidapi          # macOS
# sudo apt install libhidapi-dev   # Debian/Ubuntu (untested)
```

Then, in a clone of this repo:

```bash
uv sync
uv run streamdock info      # reads the running service's state; never opens the device
```

`uv run` locates `libhidapi` for you (via `brew --prefix` / common paths), so you
do **not** need to export `DYLD_LIBRARY_PATH`.

## CLI

`uv run streamdock <command>`:

| Command | Description |
|---|---|
| `run [config]` | **run the control loop** from a config file (see below) |
| `install-agent` | install+start a macOS LaunchAgent that runs the loop at login |
| `uninstall-agent` | stop and remove that LaunchAgent |
| `agent-status` | show whether the LaunchAgent is loaded / running |
| `info [--json]` | what pad is attached (USB, serial, firmware from the running service) and for how long |
| `features [--json]` | the optional features this service supports (Berth offers only the ones listed) |
| `brightness <0-100>` | set screen brightness |
| `color <pos> <#rrggbb\|r,g,b>` | solid-color a key by reading-order position |
| `image <pos> <path>` | draw an image file onto a key |
| `clear [<pos>] [--all]` | clear one key or all keys |
| `identify` | draw each key's position number on its screen |
| `rainbow` | paint all LCD keys (demo) |
| `watch` | stream button events (`position down/up`) until Ctrl-C |
| `version` | print version |

`pos` is a **reading-order position**: `0` = top-left, increasing left-to-right,
top-to-bottom. All device commands accept `--vid` / `--pid` to target other units (`info` and `features` accept and ignore them: neither opens the device).

## Control loop (`streamdock run`)

The one-shot commands draw a key and exit — and this firmware **reverts to its
onboard kiosk/screensaver image the moment nothing is talking to it.** To use
the deck as a real control surface you run the persistent control loop, which
renders your buttons, dispatches presses to commands, and sends a periodic
keep-alive so it never drops back to kiosk mode (it also auto-reconnects if you
unplug/replug).

```bash
uv run streamdock run mydeck.yaml
# or drop a config at ~/.config/streamdock/config.yaml and just: streamdock run
```

Config is YAML — keys live on named **pages**, and each key maps a position to
a look and an action:

```yaml
settings:
  brightness: 80
  keepalive_seconds: 2.0
  # env_file: secrets.env     # optional KEY=VALUE file loaded into the command env

pages:
  - name: main
    keys:
      # app: opens a macOS app on press (sugar for: open -a "Terminal")
      - {position: 0, label: Term, icon: monitor, color: '#1e6ea0', app: Terminal}
      # command: any raw shell command
      - {position: 1, label: Build, icon: play, command: "make -C ~/proj build"}
      # meter icons fill to `level` (or to the number in the label: "75%" -> 0.75)
      - {position: 2, label: "75%", icon: brightness, color: '#d99a2b',
         command: "curl -s -X POST $HA_URL -H \"Authorization: Bearer $HA_TOKEN\" ..."}
      # or supply your own image; overrides icon/label
      - {position: 3, image: icons/custom.png, command: "..."}
      # action: switch pages — "page:next" / "page:prev" (wrap), "page:first",
      # or "page:<name>"
      - {position: 14, label: Media, icon: cycle, action: 'page:next'}

  - name: media
    keys:
      - {position: 0, label: Play, icon: play,
         command: "osascript -e 'tell application \"Music\" to playpause'"}
      - {position: 14, label: Main, icon: cycle, action: 'page:main'}
```

Per key: `label`, `icon`, `color`, `image`, `level` control the look; `app`
(open a macOS app), `command` (raw shell), and `action` (`sleep`,
`page:next`/`page:prev`/`page:first`/`page:<name>`) control what a press does.
Pressing a page key re-renders the whole deck with that page's keys.

The three **hardware buttons under the screen** page by default — left =
previous page, middle = first page, right = next page. Configure a key at
position `15`, `16`, or `17` to override one of them.

The loop also **hot-reloads the config**: edit and save the file and the deck
re-renders within ~2s — no restart. A half-written or invalid file is ignored
and the previous config stays active.

**Legacy TOML configs keep working**: a flat `[[keys]]` TOML file (see
`streamdock.toml` in the repo) loads as a single page named `main`. YAML is the
canonical format going forward (`streamdock run` prefers `streamdock.yaml`,
then `streamdock.toml`, then the same names under `~/.config/streamdock/`).

### Key rendering

Keys are drawn with a subtle gradient (derived from `color`), real typography,
auto-contrast text, rounded "button" corners, and clean vector icons rendered at
4× supersampling. Built-in icons (`streamdock icons`):

```
bell  brightness  bulb  camera  contrast  crop  cycle  dot  droplet
folder  gear  globe  lock  menu  meter  mic  minus  monitor  moon
mute  next  pause  play  plus  power  prev  record  refresh  stop  sun
terminal  volume
```

`brightness`/`meter`/`contrast` show a fill level — set `level = 0..1`, or just
put a number in the label (`"75%"` → 75% full). Prefer an image? Set `image` to
any file and it's used as-is.

Because presses run **arbitrary shell commands**, a key can do anything the host
can — launch apps, run scripts, call `osascript`/`pmset`, hit HTTP APIs, etc.
Keep secrets out of the config with `env_file` (values are loaded into the
environment, so commands reference `$TOKEN` instead of hardcoding it).

### Sleep key

A key with `action = "sleep"` puts the deck's **displays to sleep** (panel off).
Pressing **any** key afterwards wakes it and redraws everything (that first press
only wakes — it doesn't fire its own command). If the sleep key also has a
`command`, it runs on the way down (e.g. dim your room lights too).

```yaml
- {position: 9, label: Sleep, icon: moon, action: sleep}
```

### Run at login + menu bar (macOS)

To make the loop a permanent replacement for the vendor software, install it as
a LaunchAgent — it starts at login, relaunches itself if it exits, and shows a
**🎛 menu bar icon** so you can see the daemon is running:

```bash
uv run streamdock install-agent            # uses ~/.config/streamdock/config.yaml (or .toml)
uv run streamdock agent-status             # loaded? running? pid?
uv run streamdock uninstall-agent          # stop + remove
```

Pass `--no-menubar` to `install-agent` to run headless, or `run --menubar` to
show the icon when running by hand. This writes
`~/Library/LaunchAgents/com.streamdock.run.plist` (logs to
`~/.config/streamdock/agent.log`). The agent runs the installed `streamdock`
executable directly, so it needs no terminal open.

## Linux quick start

1. Install the pad program's package (on Arch, the `streamdock` package; the
   name may change), or from this repo with `uv tool install .` or
   `pip install .`. Put the two files from `packaging/` in place:
   `streamdock.service` in `/usr/lib/systemd/user/` and
   `70-streamdock.rules` in `/usr/lib/udev/rules.d/`, then run
   `sudo udevadm control --reload && sudo udevadm trigger` once (or replug the pad).
2. Start the service: `systemctl --user enable --now streamdock`.
3. Open Berth to edit the keys. On first run, with no sets yet, the service
   writes a starter set called "Default" (volume up and down, mute,
   play/pause, next, a clock and the Omarchy menu). If an older single-file
   layout (`config.yaml` or `config.toml`) is already in `~/.config/streamdock`,
   it is moved into a set instead (the old file is left as it is).

The unit starts `/usr/bin/streamdock`. If the program is installed somewhere
else (for example `~/.local/bin` after `uv tool install .`), point the service
at it with a drop-in: run `systemctl --user edit streamdock` and enter

```ini
[Service]
ExecStart=
ExecStart=%h/.local/bin/streamdock run --sets
```

The empty `ExecStart=` line clears the packaged command before setting yours.
Then `systemctl --user restart streamdock`.

The service runs `streamdock run --sets`, which finds the pad by its USB id
(the N1 `5548:1002` and the M18 `5548:1000`), so no `--pid` is needed. With no
pad plugged in it logs "no pad found" once and checks every 2 seconds until one
appears (each check looks for any known pad, so a different one plugged in later
is found too); meanwhile its state file says the pad is not connected, so
Berth shows the service as running. `--sets` without a folder means `~/.config/streamdock`; pass `--vid`
and `--pid` to pick a device by hand.

**Access to the pad.** The rule in `70-streamdock.rules` tags the pad's device
nodes with `uaccess`, which gives whoever is logged in at the machine permission
to open them, with no group and no root. It covers both nodes a hidapi build may
use: `/dev/hidraw*` (hidraw backend) and the USB device node (libusb backend).
The Python `hidapi` wheel ships the libusb backend, but `streamdock` preloads
the system `libhidapi-hidraw` when it is installed, whose symbols then take
over the calls, so which node is opened depends on that library being present.

## Linux, sets mode

On Linux the pad runs from a **sets folder**, `~/.config/streamdock`, instead of
a single config file:

```
~/.config/streamdock/
  pad.yaml          whole-pad settings
  current           folder name of the active set
  sets/<folder>/set.yaml   one layout per set (pages, keys, images)
```

Start it with `streamdock run --sets ~/.config/streamdock` (the quick start above sets up a systemd user
service that runs this command). Edits to `pad.yaml`, `current` and the active set
are picked up without a restart. Changing set or page only redraws the keys whose picture
differs and blanks the ones that became empty, so switching does not blink; the
whole pad is cleared only on first start and when waking from sleep or away.

`pad.yaml` keys:

| key | meaning |
| --- | --- |
| `brightness` | pad brightness, 0-100 (default 80) |
| `style` | key look: `slate` (default), `neon` or `vivid` |
| `keepalive_seconds` | keep-alive interval so the firmware stays out of kiosk mode |
| `clear_on_exit` | blank the keys when the service stops |
| `away_off` | turn the pad off while the screen is locked or off |
| `night_dim` | dim the pad while the night light is on |
| `night_brightness` | brightness used while dimmed, 0-100 |
| `app_rules` | list of `{app: <window class glob>, set: <set folder>}`; the set switches to the matching one while that app has focus. `app` is an `fnmatch` glob (`herdr-*`), compared lowercased; the first rule that matches wins. A set picked by hand (a `set:` key, `streamdock sets activate`, Berth) while a rule shows another set wins until the focused window class changes; then the rules apply again |
| `animation_fps` | most frames per second an `animation` key gets, 1-15 (default 8) |
| `agent_ignore` | list of `<machine tag>:<glob>` (default none; saved only when set). An agent is left out of the agent slots, the Needs-you count, `agents:next` and the warnings when its machine *tag* (as shown on the keys; `local` for this machine) matches the first part and the glob matches **any** of its herdr name, its stripped terminal title or its agent kind (both parts `fnmatch` globs). So `box-a:alice` catches an agent named "alice" whose title reads "✓ alice", and `box-a:hermes` every hermes pane on box-a, even one whose title is a shell prompt. `agent:` jumps still reach them. Example: `[local:alice, box-a:hermes]` |
| `knob_reverse` | `true` swaps the knob's turn directions for every set: a clockwise turn runs the set's `knob_ccw` entry and the other way round (default `false`, saved only when `true`) |

Under Hyprland a desktop watcher follows the focused window (for `app_rules`),
the lock state (for `away_off`) and the night light (for `night_dim`). Without
Hyprland it reports itself unavailable and the pad behaves as if those keys were
off.

Manage the same settings from the command line:

```bash
streamdock sets pad --brightness 60 --away-off     # show / change pad.yaml
streamdock sets pad --knob-reverse                 # swap the knob's turns
streamdock sets rules --add code --to work         # focus "code" -> set "work"
streamdock sets rules --remove code
streamdock sets apps                               # window classes of open windows
```

### What a set entry can do

Beyond `label`, `icon`, `color`, `image`, `command` and `action`, a key in
`set.yaml` can use:

| field / value | meaning |
| --- | --- |
| `live: volume\|media\|clock\|system` | draw live values on the key |
| `live: timer` | a countdown: tap starts or pauses it, hold about a second resets it; when it ends a notification fires once and the key flashes until pressed |
| `timer_seconds` | the timer's length in seconds, 60-86400 (default 1500) |
| `live: agents` | herdr agents: "All quiet", "%d working" with a spinner, a pulse while one is blocked or done, "--" when herdr cannot be read |
| `live: agent` | one herdr agent per key: its title (else its kind) and status, a pulsing dot while blocked, a ring when done, a spinner while working, a faint ring when idle; "—" when its slot is empty, "--" when herdr cannot be read. Without its own `command`/`action`, a press jumps to the agent the key shows: the pane it was drawn with while herdr still has it, else the slot's agent in a fresh snapshot; an empty slot does nothing. Works on strip screens too (drawn only) |
| `agent_slot` | which agent a `live: agent` key shows, 1-15 (missing or out of range: 1). Slots run blocked, then done, then working, then idle (any other status counts as idle), in herdr's order within each; every herdr agent counts |
| `action: folder:<page>` | open a folder page (see below) |
| `action: pad:brighter` / `pad:dimmer` | pad brightness up or down by 10 (0-100), at once; `pad.yaml` is saved after about a second of quiet. Works on the knob too |
| `hold_command` / `hold_action` | run a second command or built-in action when the key is held 0.5 s (same forms as `command` / `action`). A key with a hold action runs its own `command`/`action` on release, and only if released before 0.5 s; held longer, only the hold runs, once, and the release does nothing. A key with only a hold action does nothing on a short press. The key returns to its face when the hold fires. Works on keys, `circle_1`, `circle_2` and `knob_press`; never on timer keys, strip screens or knob turns. A set switch, page change, sleep or away while held cancels it |
| `action: agents:next` | jump to the next herdr agent waiting on you (or bring up the herdr terminal) |
| `action: agents:peek` | meant as the `hold_action` of a `live: agent` key: a notification ("Stream Dock", titled `<tag> · <title>`, `local` for this machine) with the last 8 lines of the agent the key's slot shows, read off the pad loop with a 6 s timeout. An empty slot says "No agent here"; a pane that cannot be read says "`<tag>` not answering" |
| `action: agents:answer` | on a `live: agent` key: when the agent the key shows (Claude or Codex only) waits on a yes/no permission menu, a tap opens the answer page (below); otherwise the tap jumps to the agent like a plain agent key. On any other key or a control it is logged and ignored. The key's `hold_action` (say `agents:peek`) still works. While a set has such a key, the blocked Claude/Codex agents' last 30 lines are read every 2 s (a pane whose menu is already known only every 10 s; a failed read keeps the menu last seen), and every agent key whose agent asks shows a small "?" at its top right |
| `action: agent:<machine label>:<glob>` | jump to a pane on that machine the `fnmatch` glob matches: the first whose herdr name matches, else the first whose stripped terminal title matches, else the first whose agent kind matches (herdr's order within each), exactly like pressing that agent's key (focus in herdr, then its window; another machine's own window). The machine is its `agent_machines` *label* (`local` for this one), not its tag. Ignored agents are found too. None found: a notification "No pane matching `<glob>` on `<label>`" |
| `only_if_app` | a window class glob or a list of them (`[foot, "herdr-*"]`, compared lowercased): the key's command/action, and its hold, run only while the focused window's class matches. Otherwise the key flashes red for about 0.3 s and nothing runs. Locked, no focused window, or no Hyprland (and outside a sets folder): no match. Works on controls too (no flash) |
| `toggle_dim: false` | a toggle key (`toggle_file` or a built-in toggle) keeps its normal face while off instead of dimming, and while on gets a 3 px ring in the key's colour (white without one) |

A key (or hold) with both a command and an action runs the command first, then
the action. An agent jump (`agents:next`, `agent:`) waits for the command to end,
at most 1 s, so `hold_command: wtype -k Return` with `hold_action: agents:next`
sends Return to the pane you were in before moving on.
| `animation` | a GIF (or any picture Pillow reads, e.g. animated WebP or PNG) or a video (`.mp4`, `.webm`, `.mov`, `.mkv`, `.m4v`, `.avi`) played on the key, looping; path relative to the set folder. Wins over `image`, `live` and label/icon (see below) |

**Animation keys.** Frames are centre-cropped to a square and scaled to the key.
Decoding runs in the background, one file at a time; until it is done (or if it
fails) the key shows its still face: its `image`, else its live screen or
label/icon, else blank. A file that fails is logged once and tried again only
after it changes. Limits: at most 64 MiB, 30 s and 240 frames (a longer GIF is
sampled evenly, keeping its length), 4096x4096 pixels per frame; GIF delays under
20 ms count as 100 ms, and a picture that takes over 30 s to decode is given up.
Videos need `ffmpeg` on PATH (missing: logged once, the key stays still); ffmpeg
may read only local files, and converts at 10 frames per second, with a 60 s
timeout, into `~/.cache/streamdock/animations` (`$XDG_CACHE_HOME`). That copy is
reused until the file changes; copies unused for 30 days are removed (the newest
64 are always kept). When the file changes, the old frames play until the new
ones are ready; when it is deleted or its new version cannot be read, the key
goes back to its still face. Up to 16 clips (64 MiB of frames) stay in memory. A key gets at most `animation_fps` frames per second, and
all animation keys together at most 24 (the keys that waited longest go first);
timer and agent screens are not counted and keep their pace. Nothing plays or
decodes while the pad is asleep or away, or for keys on other pages and sets
(a load already running when the pad goes dark finishes, which is bounded by the
60 s ffmpeg timeout or the 30 s decode limit). A
key with `toggle_file` (or a built-in toggle) plays dimmed while off. The Berth
window's copy of an animated key is updated at most twice a second (the latest
frame is always written in the end).

An `animation` on a key with `live` (including `live: timer`) replaces the live
screen while the clip plays: the screen is drawn once, unchanging, only while the
clip loads or if it cannot be read. A press still does what the key's `live` kind
does (a timer still starts, pauses and resets, and notifies when it ends; it is
just not shown).

**Folders.** `pages[0]` is the main page; every later page is a folder
`{name, keys}`. A key with `action: folder:<name>` opens it. Inside a folder the
service draws a **Back** key at position 0 (the folder's own position 0 entry
is ignored) that returns to the page holding the folder key, else the main
page. `page:next`/`page:prev` skip folders.

**On/off keys dim while off.** A key whose `command` starts with one of these
(whitespace-normalised) shows a dimmed face while its feature is off, and the
normal face while it is on or its state cannot be read:

| toggle | commands | state from |
| --- | --- | --- |
| mute | `omarchy-audio-output-volume mute-toggle`, `wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle` | volume listener (muted = dim) |
| mic | `omarchy-audio-input-mute` | `wpctl get-volume @DEFAULT_AUDIO_SOURCE@` (muted = dim) |
| night light | `omarchy toggle nightlight`, `omarchy-toggle-nightlight` | desktop watcher |
| do not disturb | `omarchy toggle notification silencing`, `omarchy-toggle-notification-silencing` | `omarchy-shell notifications isDnd` |
| recording | `omarchy capture screenrecording`, `omarchy-capture-screenrecording` | `omarchy-capture-screenrecording --status` |
| stay awake | `omarchy toggle idle`, `omarchy-toggle-idle` | `omarchy-toggle-idle --status` |

A key can also take its on/off state from a file: `toggle_file: ~/.cache/rec.flag`
is drawn normally while that file exists and dimmed while it does not. `~` and
`$VARS` are expanded each time the file is checked; the string is kept as written
in `set.yaml`. The file only sets lit or dim: a press still runs the key's own
`command`/`action`. A key with `toggle_file` uses it even if its command is also
a built-in toggle above. It is checked every 2 s and 0.25 s after a press.

Live keys never dim. Every state call has a 1 s timeout and runs off the pad
loop, only while such a key is shown.

`streamdock features --json` lists what this service supports (`pad-actions`,
`toggles`, `folders`, `timer`, `agents`, `info`, `hold`, `agent-slots`, `agent-machines`, `agent-warnings`, `toggle-file`, `animation`, `agent_ignore`, `agents_peek`, `agent_jump_by_title`, `only_if_app`, `toggle_dim`, `app_rule_globs`, `knob_reverse`, `agents_answer`); Berth turns off
anything not listed.

### Answering an agent from the pad (`agents:answer`)

The answer page is drawn by the service over the key grid (it is not a page
of the set, and `set.yaml` is not changed): the rows above the last show the
agent's kind and machine ("Claude · this computer", or its machine tag) and
the question (the command or file, then the question line). The text runs
across the keys cell by cell with whole words in each key, so no word crosses
the gap between two keys (a word too long for one key is cut after `=`, `/`,
`-` and the like); it is as large as fits, and cut with "…" when it does not. The last row starts with **Yes** (green), **No** (red)
and **Open**; **Back** is the last key of the row above. Other keys of the
last row are blank; the indicator strip and the screenless buttons keep
their faces. While the page is open the knob, the round buttons and every
other key do nothing.

- **Yes** / **No** work 1 s after the page opens (drawn dimmed until then),
  so a quick second tap never answers a question not seen yet. They read the agent's pane again, off the pad loop, and send
  the answer (`herdr [--machine <label>] agent send-keys <pane> <key>`:
  Claude `1`, Codex `y`, No `esc`) only if it still shows the very same menu.
  Answered at the keyboard meanwhile, or a different question now: nothing is
  sent and the page says "Already answered" for 1.5 s, then closes. A pane
  that cannot be read (another machine not answering, 4 s at most) says
  "Couldn't reach" and the page stays. One answer at a time: presses while
  one is being sent are ignored. After an answer the next agent asking (in
  slot order) gets the page; none: it closes. One tiny race is left: an
  answer typed at the keyboard in the instant between the pad's re-check and
  its send cannot be detected; the pad's key then reaches whatever the agent
  shows next.
- **Open** jumps to the agent (as a plain agent key) and closes the page.
  **Back** closes it.
- The page closes, sending nothing, after 30 s without a press, when the pad
  sleeps or goes dark for away, when the computer locks, when the agent no
  longer asks (answered at the keyboard), and on a set reload, set switch or
  page change.

Only Claude and Codex permission menus with a plain Yes and a No option are
recognised; open questions and other agents never get Yes/No. A Codex menu
must show the command it would run or name the file it edits (its
`• Edited <file>` line, shown first on the page); otherwise it is left to the
keyboard.

### Several machines

Besides the local herdr, the agent screens can read herdr on other machines
(`herdr --machine <label>`, over ssh). List them in `pad.yaml`, each as `label` or `label=tag`:

```yaml
agent_machines:
  - local            # this machine's herdr
  - box-a            # label only: its tag is the first 4 letters ("box-")
  - box-b=B          # label "box-b", shown with the tag "B"
```

List `local` to keep this machine's agents.

A `live: agent` key then shows the machine's tag in its status line, and a press
jumps to the right machine (the same pane id on two machines is two slots): it
focuses the pane in that machine's herdr, then opens a window attached to it
(`herdr --remote`, one window per machine, brought back on the next press). Each
remote call has a 4 s timeout; a machine that is asleep or asks for a password is
skipped, and its agents drop off after a short while instead of freezing. Without
`agent_machines` only the local herdr is read. A `live: agent_warnings` screen
shows warnings read from the agents' panes (missing or odd footers give none).

## Library

The CLI is a thin wrapper over the same public API:

```python
from streamdock import StreamDock

with StreamDock() as sd:
    sd.initialize()                          # REQUIRED: software mode + handshake
    print(sd.firmware_version())
    sd.set_brightness(80)

    sd.set_position_color(0, (0, 200, 0))    # top-left key green
    sd.set_position_image(4, "icon.png")     # image file / PIL.Image / bytes
    sd.set_position_color(14, (255, 0, 0))   # bottom-right key red

    while True:
        ev = sd.read_position(timeout_ms=500)   # (position, is_down) | None
        if ev:
            pos, down = ev
            print(pos, "down" if down else "up")
```

Lower-level helpers (`set_slot_color`, `set_slot_image`, `read_key`, `set_mode`,
`clear_slot`) are available if you want raw device ids instead of positions.

## Physical layout (this unit)

**15 keys** in a 3×5 grid, all with LCD screens, plus **3 screenless buttons**
below the screen:

```
 0   1   2   3   4      key_id 1-5,   image slots 11-15
 5   6   7   8   9      key_id 6-10,  image slots 6-10
10  11  12  13  14      key_id 11-15, image slots 1-5
    15  16  17          key_id 0x25 / 0x30 / 0x31, no screens
```

- Grid `key_id`s are already reading-order (`key_id = position + 1`); image
  *slots* are not, so the driver's `Layout.position_to_slot` handles the remap.
- The three bottom buttons report vendor key ids `0x25`/`0x30`/`0x31`
  (left→right, captured on hardware) and map to positions **15/16/17**. Both
  runtimes bind them to paging by default — **left = previous page, middle =
  first page, right = next page** — and a configured key at one of those
  positions overrides the default (they can run commands, just never draw).
- The `Layout` type also supports screenless keys inside the grid
  (`slot = None`) for other models; this unit just happens to have a screen on
  every grid key.

Other models require a `DeviceProfile` containing both their `Layout` and exact
key-image size; pass it as `StreamDock(..., profile=profile)`. Unknown USB IDs
are deliberately rejected instead of borrowing another model's geometry.

## How it talks (the reverse-engineering notes)

- **Transport is hidapi, not libusb.** On macOS `IOHIDFamily` claims interface 0,
  so `libusb`/`pyusb` can't `claim_interface` it (`Access denied`). Going through
  the OS HID stack sidesteps that.
- **Open interface 0 by usage page `0xFFA0`** (both HID interfaces share VID:PID;
  interface 1 is a fake keyboard).
- **Packets are 1024 bytes** (protocol v3). Reports shorter than 1024 are silently
  ignored — the single most confusing gotcha.
- **Switch to Software mode first** (`MOD` = `3`). The device boots emulating a
  keyboard and won't report presses on interface 0 until switched. `initialize()`
  does this, then the `DIS` + `LIG` handshake.

### Command framing

Every command is `CRT\x00\x00` (`43 52 54 00 00`) + verb + payload, padded to 1024:

| Verb | Bytes | Meaning |
|---|---|---|
| `MOD` | `4d 4f 44 00 00 <0x30+mode>` | mode (1=keyboard, 2=calc, 3=software) |
| `DIS` | `44 49 53 00 00` | wake / display on |
| `LIG` | `4c 49 47 00 00 <0..100>` | brightness percent |
| `CLE` | `43 4c 45 00 00 00 <target>` | clear (`0xff`=all, or a slot id) |
| `BAT` | `42 41 54 <len:u32 BE> <slot>` | begin image; stream JPEG in 1024-byte reports |
| `STP` | `53 54 50 00 00` | flush / commit pending image |

For the default VSD Inside M18 / HOTSPOTEK `0x5548:0x1000` profile, each key
image is a **64×64 JPEG**. Button input reports are framed
`41 43 4b 00 00  4f 4b 00 00  <key_id> <state>` (`ACK…OK…`), key id at byte 9,
state at byte 10 (`1`=press, `0`=release; both edges reported).

## Credits / prior art

The wire protocol was reverse-engineered by the community — this project ports it
to Python and adds the macOS transport handling + layout calibration:

- [4ndv/mirajazz](https://github.com/4ndv/mirajazz) — Rust lib; source of the
  command framing, the mode enum, and protocol-v3 details.
- [ibanks42/opendeck-m18](https://github.com/ibanks42/opendeck-m18) — OpenDeck
  plugin for the M18 family; independently confirms the bottom-button key ids
  `0x25`/`0x30`/`0x31` (left/middle/right).
- [rigor789/mirabox-streamdock-node](https://github.com/rigor789/mirabox-streamdock-node)
- [Uriziel01/Ajazz-AKP153-reverse-engineering](https://github.com/Uriziel01/Ajazz-AKP153-reverse-engineering)

## License

MIT — see [LICENSE](LICENSE).
