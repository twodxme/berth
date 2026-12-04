#include "padlayout.h"

#include <QCoreApplication>

namespace PadLayout {

const Control Controls[5] = {
    {"circle_1", QT_TRANSLATE_NOOP("PadLayout", "Round button 1")},
    {"circle_2", QT_TRANSLATE_NOOP("PadLayout", "Round button 2")},
    {"knob_press", QT_TRANSLATE_NOOP("PadLayout", "Knob press")},
    {"knob_ccw", QT_TRANSLATE_NOOP("PadLayout", "Turn right")},
    {"knob_cw", QT_TRANSLATE_NOOP("PadLayout", "Turn left")},
};

int stripForControl(int index)
{
    switch (index) {
    case ControlBase: return GridCount;
    case ControlBase + 1: return GridCount + 1;
    case ControlBase + 2:
    case ControlBase + 3:
    case ControlBase + 4: return GridCount + 2;
    default: return -1;
    }
}

int controlForStrip(int index)
{
    return index >= GridCount && index < GridCount + StripCount ? ControlBase + (index - GridCount) : -1;
}

int pairOf(int index)
{
    if (const int control = controlForStrip(index); control != -1)
        return control;
    return index == ControlBase + 3 || index == ControlBase + 4 ? ControlBase + 2 : index;
}

}  // namespace PadLayout
