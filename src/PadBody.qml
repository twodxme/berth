import QtQuick
import QtQuick.Effects
import QtQuick.Shapes
import "greys.js" as Greys

// The N1's aluminium slab: rounded corners, a matte vertical sheen, a hairline
// rim, and a round bite out of the top-right corner where the knob sits. It
// casts a long, soft shadow onto the canvas. A click on the slab itself (keys,
// screens and controls sit above it and take their own) selects the pad.
Item {
    id: body

    // Corner rounding, and the circle cut out for the knob (in this item's
    // coordinates; its centre may lie outside the slab).
    property real radius: 24
    property real notchX: width
    property real notchY: 0
    property real notchRadius: 0
    // The pad is selected: an accent ring follows the outline.
    property bool selected: false
    readonly property bool hovered: mouse.containsMouse

    signal clicked()

    // The outline as an SVG path, so the fill, the sheen and the rim share it.
    readonly property string outline: outlineOf(width, height, radius, notchX, notchY, notchRadius)

    function outlineOf(w, h, radius, cx, cy, rn) {
        const r = Math.min(radius, w / 2, h / 2)
        // Where the notch circle crosses the top edge and the right edge.
        const top = cx - Math.sqrt(Math.max(0, rn * rn - cy * cy))
        const right = cy + Math.sqrt(Math.max(0, rn * rn - (w - cx) * (w - cx)))
        // The arc runs from the top edge round the slab's side of the circle to
        // the right edge: anticlockwise on screen, the long way when it passes
        // more than half the circle.
        const a1 = Math.atan2(0 - cy, top - cx), a2 = Math.atan2(right - cy, w - cx)
        let sweep = a1 - a2
        while (sweep < 0)
            sweep += 2 * Math.PI
        const large = sweep > Math.PI ? 1 : 0
        return "M " + r + " 0 L " + top + " 0"
             + " A " + rn + " " + rn + " 0 " + large + " 0 " + w + " " + right
             + " L " + w + " " + (h - r)
             + " A " + r + " " + r + " 0 0 1 " + (w - r) + " " + h
             + " L " + r + " " + h
             + " A " + r + " " + r + " 0 0 1 0 " + (h - r)
             + " L 0 " + r
             + " A " + r + " " + r + " 0 0 1 " + r + " 0 Z"
    }

    Shape {
        id: slab
        anchors.fill: parent
        visible: false
        preferredRendererType: Shape.CurveRenderer
        // Clicks count inside the outline only, not in the corners or the bite.
        containsMode: Shape.FillContains

        ShapePath {
            strokeColor: "transparent"
            fillGradient: LinearGradient {
                x1: body.width * 0.2; y1: 0
                x2: body.width * 0.8; y2: body.height
                GradientStop { position: 0.0; color: Greys.shade3e }
                GradientStop { position: 0.35; color: Greys.shade30 }
                GradientStop { position: 1.0; color: Greys.shade25 }
            }
            PathSvg { path: body.outline }
        }
        // A cool sheen across the top, as light falls on brushed metal.
        ShapePath {
            strokeColor: "transparent"
            fillGradient: LinearGradient {
                x1: 0; y1: 0
                x2: 0; y2: body.height * 0.45
                GradientStop { position: 0.0; color: Qt.rgba(1, 1, 1, 0.07) }
                GradientStop { position: 1.0; color: Qt.rgba(1, 1, 1, 0) }
            }
            PathSvg { path: body.outline }
        }
        // The hairline rim that catches the light, a touch brighter on hover.
        ShapePath {
            fillColor: "transparent"
            strokeWidth: 1
            strokeColor: body.hovered ? Greys.shade5e : Greys.shade4b
            Behavior on strokeColor { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
            PathSvg { path: body.outline }
        }
    }

    // A tight contact shadow and a long, soft one beneath it.
    MultiEffect {
        source: slab
        anchors.fill: slab
        shadowEnabled: true
        shadowColor: Greys.black
        shadowOpacity: 1.0
        shadowBlur: 1.0
        blurMax: 64
        shadowVerticalOffset: body.width * 0.12
        shadowScale: 0.98
    }
    MultiEffect {
        source: slab
        anchors.fill: slab
        shadowEnabled: true
        shadowColor: Greys.black
        shadowOpacity: 0.6
        shadowBlur: 0.25
        blurMax: 32
        shadowVerticalOffset: 2
    }

    // The selection ring, a few pixels out from the outline all round (the
    // bite's circle shrinks by as much), springing in as the keys' do.
    Shape {
        id: ring
        readonly property real gap: Math.max(3, body.width * 0.014)
        x: -gap
        y: -gap
        width: body.width + gap * 2
        height: body.height + gap * 2
        preferredRendererType: Shape.CurveRenderer
        opacity: body.selected ? 1 : 0
        scale: body.selected ? 1 : 1.015
        Behavior on opacity { NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
        Behavior on scale { NumberAnimation { duration: 200; easing.type: Easing.OutBack } }
        ShapePath {
            fillColor: "transparent"
            strokeWidth: 2
            strokeColor: theme.accent
            PathSvg {
                path: body.outlineOf(ring.width, ring.height, body.radius + ring.gap, body.notchX + ring.gap,
                                     body.notchY + ring.gap, Math.max(0, body.notchRadius - ring.gap))
            }
        }
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        containmentMask: slab
        onClicked: body.clicked()
    }
}
