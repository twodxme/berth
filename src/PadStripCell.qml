import QtQuick
import QtQuick.Controls
import "greys.js" as Greys

// One of the three small screens in the black strip. It belongs to the round
// button or knob above it: clicking either selects the pair, and a press of
// that control on the pad makes the cell glow.
Item {
    id: cell

    property int position: 15
    property Item view

    property var info: deck.item(position)
    readonly property bool edited: info.edited
    readonly property bool selected: deck.selected === deck.pairOf(position)
    readonly property url liveUrl: (live.revision, view.blank ? "" : live.slotUrl(position))
    readonly property bool preview: edited || view.previewsOnly
    readonly property url source: preview ? info.previewUrl : liveUrl
    readonly property bool empty: String(source) === ""
    readonly property bool hovered: mouse.containsMouse
    readonly property bool dragOver: drop.containsDrag
    readonly property real radius: width * 0.06

    Accessible.role: Accessible.Button
    Accessible.name: edited ? qsTr("%1, edited").arg(qsTr("Strip screen %1").arg(position - deck.gridCount + 1))
                            : qsTr("Strip screen %1").arg(position - deck.gridCount + 1)

    Connections {
        target: deck
        function onItemChanged(index) {
            if (index === cell.position)
                cell.info = deck.item(cell.position)
        }
    }

    // The control above was pressed or turned on the pad.
    function glow() { glowAnim.restart() }

    property real settleScale: 1
    NumberAnimation {
        id: settleAnim
        target: cell
        property: "settleScale"
        from: 1.06
        to: 1
        duration: 200
        easing.type: Easing.OutBack
    }

    Rectangle {
        id: screen
        objectName: "screen" + cell.position
        readonly property url source: cell.source
        readonly property bool empty: cell.empty
        anchors.fill: parent
        radius: cell.radius
        color: Greys.black
        border.width: cell.empty ? 1 : 0
        border.color: Greys.shade1c
        clip: true
        scale: cell.settleScale

        Image {
            anchors.fill: parent
            source: cell.source
            fillMode: Image.PreserveAspectFit
            smooth: true
            mipmap: true
            opacity: cell.view.dimmed && !cell.preview ? 0.3 : 1
            visible: !cell.empty
        }

        Rectangle {
            anchors.fill: parent
            color: Greys.textWhite
            opacity: cell.hovered ? 0.07 : 0
            Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }

        Rectangle {
            id: glowFill
            anchors.fill: parent
            color: Greys.textWhite
            opacity: 0
        }

        Rectangle {
            anchors.fill: parent
            radius: cell.radius
            color: theme.accent
            opacity: cell.dragOver ? 0.25 : 0
            Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }
    }

    // The glow spills a little past the cell, like a lit screen behind glass.
    Rectangle {
        id: glowRing
        anchors.fill: parent
        anchors.margins: -2
        radius: cell.radius + 2
        color: "transparent"
        border.width: 2
        border.color: Greys.textWhite
        opacity: 0
    }
    ParallelAnimation {
        id: glowAnim
        NumberAnimation { target: glowFill; property: "opacity"; from: 0.45; to: 0; duration: 160; easing.type: Easing.OutCubic }
        NumberAnimation { target: glowRing; property: "opacity"; from: 0.6; to: 0; duration: 160; easing.type: Easing.OutCubic }
    }

    Rectangle {
        anchors.fill: parent
        radius: cell.radius
        color: "transparent"
        border.width: 2
        border.color: theme.accent
        opacity: cell.dragOver ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
    }

    Rectangle {
        readonly property real gap: Math.max(3, cell.width * 0.08)
        anchors.fill: parent
        anchors.margins: -gap
        radius: cell.radius + gap
        color: "transparent"
        border.width: 2
        border.color: theme.accent
        opacity: cell.selected ? 1 : 0
        scale: cell.selected ? 1 : 1.12
        Behavior on opacity { NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
        Behavior on scale { NumberAnimation { duration: 200; easing.type: Easing.OutBack } }
    }

    Rectangle {
        visible: cell.edited
        width: Math.max(8, Math.round(cell.width * 0.22))
        height: width
        radius: width / 2
        x: parent.width - width * 0.6
        y: -width * 0.4
        color: "#ff9f0a"
        border.width: 2
        border.color: Greys.shade05
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onClicked: (mouse) => {
            if (mouse.button === Qt.RightButton) {
                cell.view.openMenu(cell.position, cell, mouse.x, mouse.y)
                return
            }
            cell.view.forceActiveFocus()
            deck.selected = cell.position
        }
        onDoubleClicked: (mouse) => {
            if (mouse.button !== Qt.LeftButton)
                return
            cell.view.forceActiveFocus()
            deck.selected = cell.position
            cell.view.activated(cell.position)
        }
        ToolTip.visible: cell.empty && containsMouse
        ToolTip.delay: 500
        ToolTip.text: qsTr("Drop an action or picture")
    }

    DropArea {
        id: drop
        anchors.fill: parent
        keys: cell.view.dropKeys
        onEntered: (drag) => drag.accepted = cell.view.accepts(drag, cell.position)
        onDropped: (event) => {
            if (cell.view.take(event, cell.position))
                settleAnim.restart()
        }
    }
}
