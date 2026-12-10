import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Shapes
import "greys.js" as Greys

// The big knob that overhangs the top-right corner: a knurled ring round a
// spun-metal cap. It turns one 15° detent for every turn the pad reports.
Item {
    id: knob

    // The knob's press; its two turns (control + 1, control + 2) go with it.
    property int control: 102
    property Item view
    objectName: "padKnob"

    readonly property bool selected: deck.selected === control
    readonly property bool hovered: mouse.containsMouse
    readonly property bool dragOver: drop.containsDrag
    property bool edited: false
    readonly property string name: (translator.language, deck.controlLabel(control))

    // Where the knob points, in degrees clockwise; the face animates to it.
    property real angle: 0
    readonly property real shownAngle: face.rotation
    readonly property bool turning: turnAnim.running

    Accessible.role: Accessible.Button
    Accessible.name: edited ? qsTr("%1, edited").arg(name) : name

    function readEdited() {
        edited = deck.isEdited(control) || deck.isEdited(control + 1) || deck.isEdited(control + 2)
    }
    Component.onCompleted: readEdited()
    Connections {
        target: deck
        function onItemChanged(index) {
            if (index >= knob.control && index <= knob.control + 2)
                knob.readEdited()
        }
    }

    // One detent per turn: +1 clockwise, -1 anticlockwise. A turn while the
    // last one is still moving starts from where the face is, never queued.
    function turn(steps) {
        angle += 15 * steps
        turnAnim.from = face.rotation
        turnAnim.to = angle
        turnAnim.restart()
    }

    property real settleScale: 1
    NumberAnimation {
        id: turnAnim
        target: face
        property: "rotation"
        duration: 90
        easing.type: Easing.OutCubic
    }
    NumberAnimation {
        id: settleAnim
        target: knob
        property: "settleScale"
        from: 1.06
        to: 1
        duration: 200
        easing.type: Easing.OutBack
    }

    readonly property real ring: width * 0.085

    Item {
        anchors.fill: parent
        scale: knob.settleScale
        transform: Translate {
            y: knob.hovered || knob.dragOver ? -1 : 0
            Behavior on y { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }

        // The knob's footprint, for its shadow on the slab.
        Rectangle {
            id: footprint
            anchors.fill: parent
            radius: width / 2
            color: Greys.shade11
            visible: false
        }
        MultiEffect {
            source: footprint
            anchors.fill: footprint
            shadowEnabled: true
            shadowColor: Greys.black
            shadowOpacity: 0.8
            shadowBlur: 0.8
            blurMax: 32
            shadowVerticalOffset: knob.width * 0.07
        }

        // Everything that turns.
        Item {
            id: face
            anchors.fill: parent

            // Knurling: fine ridges all round the rim.
            Repeater {
                model: 96
                Rectangle {
                    required property int index
                    x: knob.width / 2 - width / 2
                    y: 0
                    width: Math.max(1, knob.width * 0.014)
                    height: knob.ring
                    color: index % 2 ? Greys.shade3c : Greys.shade26
                    transform: Rotation {
                        origin.x: width / 2
                        origin.y: knob.height / 2
                        angle: index * 360 / 96
                    }
                }
            }

            // The spun cap.
            Shape {
                anchors.fill: parent
                preferredRendererType: Shape.CurveRenderer
                ShapePath {
                    strokeColor: Qt.rgba(1, 1, 1, 0.16)
                    strokeWidth: 1
                    fillGradient: ConicalGradient {
                        centerX: knob.width / 2; centerY: knob.height / 2
                        angle: 200
                        GradientStop { position: 0.0; color: Greys.shade6d }
                        GradientStop { position: 0.13; color: Greys.shade34 }
                        GradientStop { position: 0.25; color: Greys.shade25 }
                        GradientStop { position: 0.38; color: Greys.shade4a }
                        GradientStop { position: 0.5; color: Greys.shade8c }
                        GradientStop { position: 0.63; color: Greys.shade3a }
                        GradientStop { position: 0.75; color: Greys.shade23 }
                        GradientStop { position: 0.88; color: Greys.shade45 }
                        GradientStop { position: 1.0; color: Greys.shade6d }
                    }
                    PathAngleArc {
                        centerX: knob.width / 2; centerY: knob.height / 2
                        radiusX: knob.width / 2 - knob.ring; radiusY: radiusX
                        startAngle: 0; sweepAngle: 360
                    }
                }
            }
        }

        // Light that stays put while the knob turns: the ring's shading,
        // a few fine spun circles, and a soft hotspot.
        Shape {
            anchors.fill: parent
            preferredRendererType: Shape.CurveRenderer
            ShapePath {
                fillColor: "transparent"
                strokeWidth: knob.ring
                strokeColor: Greys.black
                strokeGradient: LinearGradient {
                    x1: 0; y1: 0
                    x2: knob.width; y2: knob.height
                    GradientStop { position: 0.0; color: Qt.rgba(1, 1, 1, 0.16) }
                    GradientStop { position: 0.5; color: Qt.rgba(0, 0, 0, 0.05) }
                    GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0.45) }
                }
                PathAngleArc {
                    centerX: knob.width / 2; centerY: knob.height / 2
                    radiusX: knob.width / 2 - knob.ring / 2; radiusY: radiusX
                    startAngle: 0; sweepAngle: 360
                }
            }
            ShapePath {
                fillColor: "transparent"
                strokeWidth: 1
                strokeColor: Qt.rgba(0, 0, 0, 0.6)
                PathAngleArc {
                    centerX: knob.width / 2; centerY: knob.height / 2
                    radiusX: knob.width / 2 - 0.5; radiusY: radiusX
                    startAngle: 0; sweepAngle: 360
                }
            }
            ShapePath {
                fillColor: "transparent"
                strokeWidth: 1
                strokeColor: Qt.rgba(1, 1, 1, 0.05)
                PathAngleArc {
                    centerX: knob.width / 2; centerY: knob.height / 2
                    radiusX: (knob.width / 2 - knob.ring) * 0.72; radiusY: radiusX
                    startAngle: 0; sweepAngle: 360
                }
            }
            ShapePath {
                fillColor: "transparent"
                strokeWidth: 1
                strokeColor: Qt.rgba(1, 1, 1, 0.04)
                PathAngleArc {
                    centerX: knob.width / 2; centerY: knob.height / 2
                    radiusX: (knob.width / 2 - knob.ring) * 0.42; radiusY: radiusX
                    startAngle: 0; sweepAngle: 360
                }
            }
            ShapePath {
                strokeColor: "transparent"
                fillGradient: RadialGradient {
                    centerX: knob.width / 2; centerY: knob.height / 2
                    centerRadius: knob.width * 0.1
                    focalX: centerX; focalY: centerY
                    GradientStop { position: 0.0; color: Qt.rgba(1, 1, 1, 0.10) }
                    GradientStop { position: 1.0; color: Qt.rgba(1, 1, 1, 0) }
                }
                PathAngleArc {
                    centerX: knob.width / 2; centerY: knob.height / 2
                    radiusX: knob.width * 0.1; radiusY: radiusX
                    startAngle: 0; sweepAngle: 360
                }
            }
        }

        Rectangle {
            anchors.fill: parent
            radius: width / 2
            color: theme.accent
            opacity: knob.dragOver ? 0.22 : 0
            Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }
        Rectangle {
            anchors.fill: parent
            radius: width / 2
            color: "transparent"
            border.width: 2
            border.color: theme.accent
            opacity: knob.dragOver ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }
    }

    Rectangle {
        readonly property real gap: Math.max(3, knob.width * 0.05)
        anchors.fill: parent
        anchors.margins: -gap
        radius: width / 2
        color: "transparent"
        border.width: 2
        border.color: theme.accent
        opacity: knob.selected ? 1 : 0
        scale: knob.selected ? 1 : 1.08
        Behavior on opacity { NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
        Behavior on scale { NumberAnimation { duration: 200; easing.type: Easing.OutBack } }
    }

    Rectangle {
        visible: knob.edited
        width: Math.max(8, Math.round(knob.width * 0.1))
        height: width
        radius: width / 2
        x: parent.width * 0.854 - width / 2
        y: parent.height * 0.146 - width / 2
        color: "#ff9f0a"
        border.width: 2
        border.color: Greys.shade1d
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onClicked: (mouse) => {
            if (mouse.button === Qt.RightButton) {
                knob.view.openMenu(knob.control, knob, mouse.x, mouse.y)
                return
            }
            knob.view.forceActiveFocus()
            deck.selected = knob.control
        }
        onDoubleClicked: (mouse) => {
            if (mouse.button !== Qt.LeftButton)
                return
            knob.view.forceActiveFocus()
            deck.selected = knob.control
            knob.view.activated(knob.control)
        }
    }

    DropArea {
        id: drop
        anchors.fill: parent
        keys: knob.view.dropKeys
        onEntered: (drag) => drag.accepted = knob.view.accepts(drag, knob.control)
        onDropped: (event) => {
            if (knob.view.take(event, knob.control))
                settleAnim.restart()
        }
    }
}
