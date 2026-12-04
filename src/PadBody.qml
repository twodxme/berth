import QtQuick
import QtQuick.Effects
import QtQuick.Shapes

// The N1's aluminium slab: rounded corners, a matte vertical sheen, a hairline
// rim, and a round bite out of the top-right corner where the knob sits. It
// casts a long, soft shadow onto the canvas.
Item {
    id: body

    // Corner rounding, and the circle cut out for the knob (in this item's
    // coordinates; its centre may lie outside the slab).
    property real radius: 24
    property real notchX: width
    property real notchY: 0
    property real notchRadius: 0

    // The outline as an SVG path, so the fill, the sheen and the rim share it.
    readonly property string outline: {
        const w = width, h = height, r = Math.min(radius, w / 2, h / 2)
        const cx = notchX, cy = notchY, rn = notchRadius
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

        ShapePath {
            strokeColor: "transparent"
            fillGradient: LinearGradient {
                x1: body.width * 0.2; y1: 0
                x2: body.width * 0.8; y2: body.height
                GradientStop { position: 0.0; color: "#3e3f45" }
                GradientStop { position: 0.35; color: "#303136" }
                GradientStop { position: 1.0; color: "#25262a" }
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
        // The hairline rim that catches the light.
        ShapePath {
            fillColor: "transparent"
            strokeWidth: 1
            strokeColor: "#4b4c52"
            PathSvg { path: body.outline }
        }
    }

    // A tight contact shadow and a long, soft one beneath it.
    MultiEffect {
        source: slab
        anchors.fill: slab
        shadowEnabled: true
        shadowColor: "#000000"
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
        shadowColor: "#000000"
        shadowOpacity: 0.6
        shadowBlur: 0.25
        blurMax: 32
        shadowVerticalOffset: 2
    }
}
