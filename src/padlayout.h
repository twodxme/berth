#pragma once

// The one place that knows how the Stream Dock N1's keys, screens and controls
// are numbered. Everything else asks this header.
namespace PadLayout {

// Positions 0-14 are the grid (3 columns x 5 rows, reading order from the
// top-left); positions 15-17 are the strip screens.
constexpr int GridCols = 3, GridRows = 5, GridCount = 15, StripCount = 3, KeyPx = 128;

// The window's item index of Controls[0]; Controls[i] is ControlBase + i.
constexpr int ControlBase = 100;

// The selection index of the pad itself (its case): its own settings, not an
// item of the set.
constexpr int PadIndex = 200;

// The driver numbers its image slots from 1, one past the position.
inline int slotFor(int position) { return position + 1; }

struct Control {
    const char *id;
    const char *label;
};

// In display order. The knob's turn ids are crossed on purpose: this unit
// reports turns reversed, so the hand's "Turn right" arrives as knob_ccw and
// "Turn left" as knob_cw. Labels say what the hand does; ids say what the
// device reports.
extern const Control Controls[5];

// The control that shares a strip screen with the strip, and back: the first
// round button sits by strip 15, the second by 16, the knob by 17. Turns
// (103, 104) belong to the knob's strip. -1 when there is no partner.
int stripForControl(int index);
int controlForStrip(int index);
// The pair's stored selection: strips map to their control, the knob's turns
// to the knob press, everything else to itself.
int pairOf(int index);

}  // namespace PadLayout
