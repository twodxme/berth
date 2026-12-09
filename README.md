![Berth showing a Stream Dock N1 drawn front-on with its Play key selected, the action library on the right and the inspector along the bottom](docs/screenshot.png)

# Berth

Edit what your Stream Dock N1 shows. Berth draws the pad as it is right now, lets you pick any key or control, and change its picture, label, colour and action. Save, and the pad follows. More at [twodxme.com/berth](https://twodxme.com/berth/).

## The window

- **Toolbar** (top): the set menu (open, make live, new, save as, rename, duplicate, delete), a status pill that says whether the open set is live on your pad, Revert (Ctrl+Z brings the edits back) and Save, and `?` for the shortcuts.
- **Pad** (middle): the N1 drawn front-on, as it sits on the desk. The two round buttons and the knob sit on top, each over one of the strip's three small screens; below them are the 3 x 5 keys. Each strip screen is the label of the control above it: the two round buttons carry their names underneath, and picking a button, the knob or its strip screen selects that control and its label together. Keys lift on hover; an empty key shows a faint "+".
- **Action library** (right): ready-made actions (apps, media, volume, Omarchy, and your other sets), with a search field at the top. Drag one onto a key or control, or highlight it and press Enter to apply it to the selection. Where the pad service offers them there are also **Pad brighter** and **Pad dimmer** (the pad's own brightness, a step at a time), **Next agent** (jump to the agent waiting on you), **Peek at agent** (a notification with the last lines of the key's agent), **Jump to agent by title** (type the machine's label and a title, where `*` matches any text, under the action) and **Open folder** (see Folders).
- **Inspector** (bottom): edits the selection. For a key, its picture or icon, title, colour and action; for a round button, its press and its label picture; for the knob, **Knob does** (Volume, Screen brightness, Pad brightness where offered, or Custom), then Turn right, Turn left, Press and its label picture.
- **Folders** (where the pad service offers them): a key can open a folder, a page of keys of its own. Drop **Open folder** from the library on a key to make one, named after the key. Open it with the inspector's **Open folder** button or Ctrl+click on the key; a breadcrumb above the pad ("Main › Tools") and **Back** lead out again, and so does the folder's first key, which the pad draws as its Back key. Clearing a folder key, or giving it another action or a timer, asks first: **Delete folder** removes the folder (and folders only it led to) together with the change, as one undo step; Cancel leaves both alone.
- **When held** (where the pad service offers it): next to **When pressed**, a key, a round button or the knob press can do something else when held for half a second: drop a library entry on **When held**, or press its **Change…** and pick one. Once a key has a hold, a tap acts when you let go rather than when you press. A key with a hold wears a small accent dot in its lower right corner. Timer keys and the knob's turns take no hold, and **Open folder** is not offered for one. Clear takes the hold with the press, and Cut carries it.
- **Moving and copying**: drag a key onto another key and the two trade places, with everything they hold (picture or face, action, live screen, timer length, and fields Berth does not show); dropped on an empty key, it moves. Ctrl+X, Ctrl+C and Ctrl+V cut, copy and paste the selected key, round button (with its label picture) or the knob (its three moves and its label picture), and a right click on any of them offers Cut, Copy, Paste and Clear. A key pastes onto keys, a round button onto the other round button, the knob onto the knob. Each move, cut or paste is one undo step. What you copied stays while you open other sets: pasting into another set copies the pictures it uses into that set's folder (a name already taken by a different picture gets a number, such as `app-2.png`), and a folder key pasted there arrives without its folder, which stays in its own set; the banner says so. Cutting a folder key moves it: its folder stays, and pasted in the same set the key opens that folder again (a cut folder key never pasted leaves its folder in the set, opened by no key). Pasted in the same set, a copied folder key opens the same folder too; if that folder is gone meanwhile, or a picture cannot be copied, the key is pasted without it and the banner says so.
- **Animations** (where the pad service offers them): a key or strip screen can play a GIF, WebP, APNG or short video. Pick **Animation** next to Icon & label and Picture, then **Choose animation…** or drop the file there. The file (up to 64 MiB) is copied unchanged into the set's `animations/` folder; your own file is only read. The inspector plays it (videos muted, looping; what it cannot play shows its first frame), and the pad canvas shows the first frame as the service draws it, or the pad's live mirror once saved. The key's icon and title stay underneath as the still the pad shows until the frames are ready. Choosing a picture, an icon, a colour, a title or a live screen ends the animation, and Clear removes it. The service plays animations at up to 8 frames a second per key; videos need `ffmpeg` on the service's side.
- **On/off keys**: a key that toggles mute, the microphone, night light, do not disturb, screen recording or staying awake (the library's Omarchy and volume actions) is drawn dimmed on the pad while that feature is off.
- **Shows**: any key or strip screen can show something live instead of its own picture: the volume, the song playing, the clock, or CPU and memory. The service draws it in the screen's colour and keeps it up to date; a key still runs its action when pressed. The preview draws it with sample values; the pad shows the real ones once saved. Where the pad service offers them, a key can also be a **timer** (a tap starts or pauses it, holding resets it; you set its length in minutes, and it runs no action) or show your **agents** (how many need you and how many are working; a press jumps to the waiting one unless the key already does something else). With **One agent** (where the service lists agent slots) a key or strip screen shows one agent: set its **Agent number** (1 to 15; slots fill most urgent first, and a new one-agent screen takes the lowest number no other one in the set uses). A press jumps to that agent unless the key has its own action; switching Shows to something else, or Clear, drops the number. With **Warnings** (where the service lists agent warnings) a key or strip screen shows your agents' warnings, drawn by the service. A strip screen can show agents but cannot be a timer, since it cannot be pressed.
- **Pad settings**: click the pad's case (or press Esc, then P) and the inspector shows the pad's own settings: brightness, dimming at night (to its own night brightness, while night light is on), key style (Slate, Neon or Vivid), turning off while the screen is locked or off, whether the pad goes blank when the pad program stops, **Reverse knob turn** (where the pad service offers it), and switching sets by app: rules such as "while Code is in front, show Work", picked from the open apps or typed as a window class. They change the pad at once and belong to the pad, not to a set, so they are not part of Save, Revert or undo. While an app rule has switched the pad, the status pill says so ("On your pad: Work, for Code"); the set you are editing stays open, and your own set comes back when you leave the app.
- **About this pad** (in Pad settings, and under `?`): which pad is attached and how: its name, maker, USB id, serial number (with its own copy button), firmware, USB port and speed; whether it is connected and for how long, how long the pad program has been running, and the Berth and pad program versions; its layout, key picture size, set, page, brightness and key style. The uptimes count on while it is open, and Copy puts every line on the clipboard. The N1 is a USB device, so it has no network (MAC) address. A pad service from before this feature cannot tell, and the dialog says so.
- Problems slide down in a banner under the toolbar, and the pad moves down to make room; with more than one, the banner shows the first and how many more, and **Show all** unfolds them. Only questions that need an answer (unsaved edits, deleting a set) open a dialog.
- Without the pad program, or with one too old, the window says so in place of the pad, with where to get it, and nothing can be edited until it is there.
- The window follows Omarchy's language: English and German for now; other languages show English.

## How it fits with the streamdock service

The `streamdock` service is what drives the pad. Berth never talks to the hardware.

- **Editing:** Berth reads and writes sets in `~/.config/streamdock/sets` by calling the `streamdock` command (`streamdock sets ...`, `streamdock render-key`). It never edits those files itself.
- **Seeing the pad:** the window shows a live mirror of the pad from `$XDG_RUNTIME_DIR/streamdock/live` (`state.json` and one picture per screen), which the service keeps up to date; Berth watches the folder (and its parent, for when the service starts) rather than polling it. Whether the service runs is asked with `systemctl --user is-active streamdock` at start and every 10 s. If the service is not running, the screens are empty and a Start button appears.
- **Features:** Berth asks `streamdock features --json` once and offers only what the service lists (folders, timers, agents, agent slots, holds, animations, pad brightness actions, About this pad, the knob's direction, peek and the jump by title); with an older service those stay hidden.
- **Pad settings:** read and changed with `streamdock sets pad`, the app rules with `streamdock sets rules` (and the open apps listed with `streamdock sets apps`). About this pad asks `streamdock info --json` when it opens and every 10 s while it stays open; it never opens the device. Berth watches `~/.config/streamdock/pad.yaml` (which it never writes) and follows changes made elsewhere, such as Omarchy's Appearance panel.
- **Going live:** the set you edit is not on the pad until you make it live (Space, or "Make live").

## Requirements

- Arch Linux with Wayland, Qt 6 (`qt6-base`, `qt6-declarative`, `qt6-svg`, `qt6-wayland`).
- The `streamdock` pad program (0.2.0 or newer; 0.6.0 for the knob's direction, peek and the jump by title) and its user service. It is not part of this package (it will live at https://github.com/twodxme/streamdock). Until it is installed, the window says so in place of the pad and nothing can be edited. With no sets yet, the window offers "New set".
- Live screens and app icons need a pad service whose `render-key` has `--live` and `--icon-image`. With an older one Berth turns both off and says so.
- `xdg-desktop-portal`: needed for the picture and animation chooser; Omarchy normally ships it.
- `qt6-multimedia` (optional): plays video animations in the inspector; without it the inspector shows their first frame.

## Install

- **Omarchy package:** coming; it is not published yet. Once it is, installing it will pull in nothing but Berth, and `streamdock` is listed as an optional dependency.
- **From source:** `bin/build` builds `build/berth`, and `bin/install` builds the package with makepkg and installs it (needs sudo).

Either way, Berth needs the `streamdock` pad program and its user service (see Requirements) to have anything to edit.

## Build, test, install

```sh
bin/build      # build/berth
bin/test       # unit tests, offscreen, against a fake streamdock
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
| Ctrl+Z | Undo (also after Revert) |
| Ctrl+Shift+Z | Redo |
| Esc | Leave a field (keeps what you typed), close a menu, or clear the selection |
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
berth --version             # prints "berth 0.9.0"
```

For trying things without the real service, `BERTH_STREAMDOCK` (the command to run), `BERTH_SETS_ROOT` (the streamdock folder) and `BERTH_LIVE_DIR` (the live mirror folder) override the defaults.

## Open questions about the hardware

- The strip screens show a picture only for now. Whether they can take presses, and how they map to the controls, is still being worked out.
- The knob's turn directions are reported reversed by this unit, so "Turn right" edits `knob_ccw` and "Turn left" edits `knob_cw`. This is kept in one place (`src/padlayout.h`) in case other units differ.

## License

MIT, see `LICENSE`.
