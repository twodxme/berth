![Berth showing a Stream Dock N1 drawn front-on with its Play key selected, the action library on the right and the inspector along the bottom](docs/screenshot.png)

# Berth

Edit what your Stream Dock N1 shows. Berth draws the pad as it is right now, lets you pick any key or control, and change its picture, label, colour and action. Save, and the pad follows. More at [twodxme.com/berth](https://twodxme.com/berth/).

## The window

- **Toolbar:** the set menu (open, new, save as, rename, duplicate, delete, make live), a status pill saying whether the open set is live, Revert, Save, and `?` for the shortcuts.
- **Pad:** the N1 drawn front-on. Click a key, round button, the knob or a strip screen to edit it; click the case for the pad's own settings.
- **Action library** (right): ready-made actions with a search field. Drag one onto a key, or highlight it and press Enter.
- **Inspector** (bottom): the selection's picture or icon, title, colour, what it shows and what it does when pressed or held.
- **Folders, holds, animations, timers, agent screens:** offered where the pad service lists them.
- **Moving and copying:** drag a key onto another to swap them; Ctrl+X, Ctrl+C and Ctrl+V work across sets, pictures included.
- **Pad settings:** brightness, night dimming, key style, knob direction and app rules. They change the pad at once and are not part of a set.
- **About this pad:** which pad is attached and how (F1, or under `?`).
- **About Berth:** version, who made it, links, credits and the detected pad program version (Shift+F1, the `i` button in the toolbar, or under `?`); it opens while the pad program is missing too.
- **Safe saves:** if the set was changed or deleted somewhere else since you opened it (another editor, an agent, the command line), Save asks first: Reload, Overwrite or Cancel (for a deleted set: Save as a new set or Cancel).
- **One window:** opening Berth again brings the open window to the front.
- Problems show in a banner under the toolbar; only questions that need an answer open a dialog.
- The window follows Omarchy's theme and language (English and German for now).

## How it fits with the streamdock service

The `streamdock` service is what drives the pad. Berth never talks to the hardware.

- **Editing:** Berth reads and writes sets in `~/.config/streamdock/sets` by calling the `streamdock` command (`streamdock sets ...`, `streamdock render-key`). It never edits those files itself; it only checks a set's `set.yaml` (size, time and checksum) before saving, to notice changes made elsewhere.
- **Seeing the pad:** the window shows a live mirror of the pad from `$XDG_RUNTIME_DIR/streamdock/live` (`state.json` and one picture per screen), which the service keeps up to date; Berth watches the folder (and its parent, for when the service starts) rather than polling it. Whether the service runs is asked with `systemctl --user is-active streamdock` at start and every 10 s. If the service is not running, the screens are empty and a Start button appears.
- **Features:** Berth asks `streamdock features --json` once and offers only what the service lists (folders, timers, agents, agent slots, holds, animations, pad brightness actions, About this pad, the knob's direction, peek, the jump by title and Answer agents); with an older service those stay hidden.
- **Pad settings:** read and changed with `streamdock sets pad`, the app rules with `streamdock sets rules` (and the open apps listed with `streamdock sets apps`). About this pad asks `streamdock info --json` when it opens and every 10 s while it stays open; it never opens the device. Berth watches `~/.config/streamdock/pad.yaml` (which it never writes) and follows changes made elsewhere, such as Omarchy's Appearance panel.
- **Answer agents:** an action for keys that show one agent (Agents in the library). When that agent asks for permission with a Yes/No menu, the key shows a "?" and pressing it opens an answer page on the pad; otherwise it jumps to the agent. It needs pad program 0.7.0; with an older one the entry is hidden, and a key that already holds it still shows "Answer agents", with "Needs a newer pad program" in the line under it. It only goes on an agent key's press: not on a hold, another key or the knob.
- **Going live:** the set you edit is not on the pad until you make it live (Space, or "Make live").

## Requirements

- Arch Linux with Wayland, Qt 6 (`qt6-base`, `qt6-declarative`, `qt6-svg`, `qt6-wayland`).
- The `streamdock` pad program (0.2.0 or newer; 0.6.0 for the knob's direction, peek and the jump by title; 0.7.0 for Answer agents) and its user service. It lives in this repository under [`pad/`](pad/) and is packaged separately (see its README). Until it is installed, the window says so in place of the pad and nothing can be edited. With no sets yet, the window offers "New set".
- Live screens and app icons need a pad service whose `render-key` has `--live` and `--icon-image`. With an older one Berth turns both off and says so.
- `xdg-desktop-portal`: needed for the picture and animation chooser; Omarchy normally ships it.
- `qt6-multimedia` (optional): plays video animations in the inspector; without it the inspector shows their first frame.

## Install

- **From a release:** download `berth-<version>-x86_64.pkg.tar.zst` from [Releases](https://github.com/twodxme/berth/releases) and install it with `sudo pacman -U berth-<version>-x86_64.pkg.tar.zst`.
- **Omarchy package:** coming; it is not published yet. Once it is, installing it will pull in nothing but Berth, and `streamdock` is listed as an optional dependency.
- **From source:** `bin/build` builds `build/berth`, and `bin/install` builds the package with makepkg and installs it (needs sudo).

Either way, Berth needs the `streamdock` pad program and its user service (see Requirements) to have anything to edit. Its install steps are in [`pad/README.md`](pad/README.md).

## Build, test, install

```sh
bin/build      # build/berth
bin/test       # unit tests, offscreen, against a fake streamdock
tests/harness/run.sh   # drives the real window offscreen through every scenario and saves screenshots
bin/install    # builds the package with makepkg and installs it (needs sudo)
```

## Shortcuts

The same list is in the window: press `?`.

| Key | What it does |
| --- | --- |
| ← ↑ → ↓ | Move between keys and controls |
| Enter | Edit the selected item in the inspector |
| P | Select the pad, to change its own settings |
| Space | Make the open set live |
| / | Search the actions |
| Ctrl+O | Choose an image for the selected screen |
| Delete | Clear the selected key or control |
| Ctrl+X | Cut the selected key or control |
| Ctrl+C | Copy the selected key or control |
| Ctrl+V | Paste onto the selected key or control |
| Ctrl+click | Open the folder a key opens |
| Ctrl+S | Save the set |
| Ctrl+R | Revert to the saved set (asks first) |
| Ctrl+P | Open the set menu, to switch sets |
| Ctrl+N | Make a new set |
| F2 | Rename the open set |
| Ctrl+Shift+Delete | Delete the open set (asks first) |
| Ctrl+Z | Undo (also after Revert) |
| Ctrl+Shift+Z | Redo |
| Esc | Leave a field (keeps what you typed), close a menu, or clear the selection |
| F1 | About this pad |
| Shift+F1 | About Berth |
| ? | Show or hide this list |
| Q | Quit (asks first with unsaved edits) |

Drop a picture file on a screen to use it there. Drag a key onto another to swap them. Right-click an item for Cut, Copy, Paste and Clear.

## Command line

These need no display and make it easy to script or to let an agent drive Berth. Errors go to stderr and the exit code is 0 or 1.

```sh
berth                       # open the window (same as: berth open)
berth set list              # one line per set; * marks the live one
berth set list --json       # the same as a compact JSON array
berth set activate <folder> # make a set live on the pad
berth help
berth --version             # prints "berth 0.10.0"
```

For trying things without the real service, `BERTH_STREAMDOCK` (the command to run), `BERTH_SETS_ROOT` (the streamdock folder) and `BERTH_LIVE_DIR` (the live mirror folder) override the defaults.

## Open questions about the hardware

- The strip screens show a picture only for now. Whether they can take presses, and how they map to the controls, is still being worked out.
- The knob's turn directions are reported reversed by this unit, so "Turn right" edits `knob_ccw` and "Turn left" edits `knob_cw`. This is kept in one place (`src/padlayout.h`) in case other units differ. If turning still feels backwards, switch on "Reverse knob turn" in the pad's settings (pad program 0.6.0 or newer); it flips every set at once.

## Credits

- Made by Tim Steuer.
- The pad program in [`pad/`](pad/) is based on [stevemurr/streamdock](https://github.com/stevemurr/streamdock) by Steve Murr.
- Built with Qt 6, made for [Omarchy](https://omarchy.org).

## License

MIT, see `LICENSE`. The pad program in `pad/` keeps its own MIT license, `pad/LICENSE`.
