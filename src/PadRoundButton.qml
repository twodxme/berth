import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Shapes
import "greys.js" as Greys

// A round button on the top row: a matte dome with a caption under it saying
// what it does. It dips when pressed on the pad.
Item {
    id: button

    property int control: 100
    property Item view
    // Room the caption may take (the button's whole column), centred under
    // it, and how far below the button its middle sits.
    property real captionWidth: width * 2
    property real captionOffset: width * 0.4
    property int captionSize: 11
    objectName: "padButton" + control

    property var info: deck.item(control)
    readonly property int strip: control - deck.controlBase + deck.gridCount
    property var stripInfo: deck.item(strip)
    readonly property bool edited: info.edited
    readonly property bool selected: deck.selected === control
    readonly property bool hovered: mouse.containsMouse
    readonly property bool dragOver: drop.containsDrag
    // Reads the language so the name follows a language switch.
    readonly property string name: (translator.language, deck.controlLabel(control))
    // A short word for what it does: its strip cell's label, its own label,
    // the set it switches to, or the command's program. Nothing when it has
    // no action (the long control name does not fit under the button).
    readonly property string caption: {
        if (stripInfo.label)
            return stripInfo.label
        if (info.label)
            return info.label
        if (info.action === "set")
            return (sets.count, sets.nameOf(info.target)) || info.target
        if (info.action === "command" && info.command)
            return info.command.trim().split(/\s+/)[0].split("/").pop()
        return ""
    }

    Accessible.role: Accessible.Button
    Accessible.name: edited ? qsTr("%1, edited").arg(name) : name

    Connections {
        target: deck
        function onItemChanged(index) {
            if (index === button.control)
                button.info = deck.item(button.control)
            if (index === button.strip)
                button.stripInfo = deck.item(button.strip)
        }
    }

    // Pressed on the pad.
    function press() { dipAnim.restart() }

    property real dip: 0
    // The hover lift eases in and out; the press dip keeps its own 90 ms run.
    property real lift: hovered || dragOver ? -1 : 0
    Behavior on lift { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
    property real settleScale: 1
    SequentialAnimation {
        id: dipAnim
        NumberAnimation { target: button; property: "dip"; to: 2; duration: 45; easing.type: Easing.OutCubic }
        NumberAnimation { target: button; property: "dip"; to: 0; duration: 45; easing.type: Easing.OutCubic }
    }
    NumberAnimation {
        id: settleAnim
        target: button
        property: "settleScale"
        from: 1.06
        to: 1
        duration: 200
        easing.type: Easing.OutBack
    }

    Item {
        id: cap
        anchors.fill: parent
        scale: button.settleScale
        transform: Translate { y: button.dip + button.lift }

        Shape {
            id: dome
            anchors.fill: parent
            visible: false
            preferredRendererType: Shape.CurveRenderer
            ShapePath {
                strokeColor: Qt.rgba(0, 0, 0, 0.55)
                strokeWidth: 1
                fillGradient: RadialGradient {
                    centerX: button.width * 0.45; centerY: button.height * 0.32
                    centerRadius: button.width * 0.75
                    focalX: centerX; focalY: centerY
                    GradientStop { position: 0.0; color: button.hovered ? Greys.shade64 : Greys.shade5a }
                    GradientStop { position: 0.6; color: Greys.shade3b }
                    GradientStop { position: 1.0; color: Greys.shade2a }
                }
                PathAngleArc {
                    centerX: button.width / 2; centerY: button.height / 2
                    radiusX: button.width / 2 - 0.5; radiusY: button.height / 2 - 0.5
                    startAngle: 0; sweepAngle: 360
                }
            }
            // The rim catches light along its top.
            ShapePath {
                fillColor: "transparent"
                strokeWidth: 1
                strokeColor: Qt.rgba(1, 1, 1, 0.14)
                PathAngleArc {
                    centerX: button.width / 2; centerY: button.height / 2
                    radiusX: button.width / 2 - 1.5; radiusY: button.height / 2 - 1.5
                    startAngle: 200; sweepAngle: 140
                }
            }
        }
        MultiEffect {
            source: dome
            anchors.fill: dome
            shadowEnabled: true
            shadowColor: Greys.black
            shadowOpacity: 0.7
            shadowBlur: 0.5
            blurMax: 16
            shadowVerticalOffset: Math.max(2, button.width * 0.08) - button.dip
        }

        Rectangle {
            anchors.fill: parent
            radius: width / 2
            color: theme.accent
            opacity: button.dragOver ? 0.25 : 0
            border.width: 2
            border.color: theme.accent
            Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }
    }

    Rectangle {
        readonly property real gap: Math.max(2, button.width * 0.08)
        anchors.fill: parent
        anchors.margins: -gap
        radius: width / 2
        color: "transparent"
        border.width: 2
        border.color: theme.accent
        opacity: button.selected ? 1 : 0
        scale: button.selected ? 1 : 1.12
        Behavior on opacity { NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
        Behavior on scale { NumberAnimation { duration: 200; easing.type: Easing.OutBack } }
    }

    Rectangle {
        visible: button.edited
        width: Math.max(8, Math.round(button.width * 0.2))
        height: width
        radius: width / 2
        x: parent.width * 0.85 - width / 2
        y: parent.height * 0.15 - width / 2
        color: "#ff9f0a"
        border.width: 2
        border.color: Greys.shade34
    }

    Label {
        objectName: "padCaption" + button.control
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.verticalCenter: parent.bottom
        anchors.verticalCenterOffset: button.captionOffset
        width: button.captionWidth
        // Left out when the pad is drawn too small to fit it above the strip.
        visible: button.captionOffset * 2 >= button.captionSize + 2
        horizontalAlignment: Text.AlignHCenter
        text: button.caption
        elide: Text.ElideRight
        color: Greys.textBody
        font.pixelSize: button.captionSize
        font.weight: Font.DemiBold
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onClicked: (mouse) => {
            if (mouse.button === Qt.RightButton) {
                button.view.openMenu(button.control, button, mouse.x, mouse.y)
                return
            }
            button.view.forceActiveFocus()
            deck.selected = button.control
        }
        onDoubleClicked: (mouse) => {
            if (mouse.button !== Qt.LeftButton)
                return
            button.view.forceActiveFocus()
            deck.selected = button.control
            button.view.activated(button.control)
        }
    }

    DropArea {
        id: drop
        anchors.fill: parent
        keys: button.view.dropKeys
        onEntered: (drag) => drag.accepted = button.view.accepts(drag, button.control)
        onDropped: (event) => {
            if (button.view.take(event, button.control))
                settleAnim.restart()
        }
    }
}
