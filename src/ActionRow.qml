import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import "palette.js" as Palette
import "greys.js" as Greys

// One ready-made action in the library: its icon, tinted with its colour,
// and its title. Drag it onto a key or control; double-click it to apply it
// to the selection.
Item {
    id: row

    property int unit: 8
    // A library entry: title, icon, color, kind, value, category, and for an
    // installed app desktopId and iconUrl.
    property var entry: ({})
    // The keyboard highlight.
    property bool current: false

    // Double-clicked: apply to the selection.
    signal activated()
    // Pressed: becomes the highlighted row.
    signal pressed()
    // Dropped somewhere that took it.
    signal dropped()

    objectName: "actionRow-" + (entry.title || "")
    implicitHeight: unit * 4

    // An entry's icon as the pad draws it, tinted with the entry's palette
    // colour; an installed app's own icon as it is. Until the picture is
    // there, a dot in that colour.
    component ActionIcon: Item {
        id: actionIcon
        property var entry: ({})
        property real size: 24
        // Bumped when the icon's preview arrives, so the source is asked again.
        property int revision: 0
        readonly property string name: entry.icon || ""
        // An app's own icon, drawn untinted.
        readonly property url appIcon: entry.iconUrl || ""
        readonly property url source: (revision, name ? icons.previewUrl(name) : "")
        readonly property color tint: Palette.colorOf(entry.color)

        width: size
        height: size

        Connections {
            target: icons
            function onPreviewReady(name) {
                if (name === actionIcon.name)
                    actionIcon.revision++
            }
        }

        Rectangle {
            anchors.fill: parent
            radius: Math.min(4, theme.radius)
            color: Greys.shade1c
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.06)
            visible: picture.status !== Image.Ready && appPicture.status !== Image.Ready

            Rectangle {
                anchors.centerIn: parent
                width: Math.round(actionIcon.size * 0.3)
                height: width
                radius: width / 2
                color: actionIcon.tint
            }
        }
        Image {
            id: picture
            anchors.fill: parent
            source: actionIcon.source
            sourceSize: Qt.size(64, 64)
            smooth: true
            mipmap: true
            visible: false
        }
        MultiEffect {
            anchors.fill: parent
            source: picture
            visible: picture.status === Image.Ready && appPicture.status !== Image.Ready
            colorization: 1
            colorizationColor: actionIcon.tint
        }
        Image {
            id: appPicture
            anchors.fill: parent
            source: actionIcon.appIcon
            sourceSize: Qt.size(64, 64)
            smooth: true
            mipmap: true
            visible: status === Image.Ready
        }
    }

    Accessible.role: Accessible.ListItem
    Accessible.name: entry.title || ""

    // Background: a hover fade, and the highlight in the accent.
    Rectangle {
        anchors.fill: parent
        anchors.leftMargin: row.unit
        anchors.rightMargin: row.unit
        radius: Math.min(4, theme.radius)
        color: Qt.rgba(1, 1, 1, 0.06)
        opacity: mouse.containsMouse && !row.current ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
    }
    Rectangle {
        anchors.fill: parent
        anchors.leftMargin: row.unit
        anchors.rightMargin: row.unit
        radius: Math.min(4, theme.radius)
        color: Qt.alpha(theme.accent, 0.2)
        opacity: row.current ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
    }

    ActionIcon {
        id: icon
        x: row.unit * 2
        anchors.verticalCenter: parent.verticalCenter
        size: row.unit * 3
        entry: row.entry
    }

    Text {
        anchors.left: icon.right
        anchors.leftMargin: row.unit
        anchors.right: parent.right
        anchors.rightMargin: row.unit * 2
        anchors.verticalCenter: parent.verticalCenter
        text: row.entry.title || ""
        color: Greys.textSoft
        font.pixelSize: 13
        elide: Text.ElideRight
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        preventStealing: true
        cursorShape: drag.active ? Qt.ClosedHandCursor : Qt.OpenHandCursor
        drag.target: proxy
        drag.threshold: 4
        onPressed: (event) => {
            proxy.x = event.x - proxy.width / 2
            proxy.y = event.y - proxy.height / 2
            row.pressed()
        }
        // The key face rides centred under the pointer.
        onPositionChanged: (event) => {
            if (!drag.active)
                return
            const at = mouse.mapToItem(proxy.parent, event.x, event.y)
            proxy.x = at.x - proxy.width / 2
            proxy.y = at.y - proxy.height / 2
        }
        onReleased: {
            if (!proxy.Drag.active)
                return
            proxy.consumed = false
            if (proxy.Drag.drop() !== Qt.IgnoreAction && !proxy.consumed)
                row.dropped()
        }
        onDoubleClicked: row.activated()
        // What the entry does, for the ones that say.
        ToolTip.visible: containsMouse && !drag.active && !!row.entry.help
        ToolTip.delay: 600
        ToolTip.text: row.entry.help || ""
    }

    // What the hand carries while dragging: a small key face. It rises to
    // the top of the window so the list's clipping cannot cut it off.
    Item {
        id: proxy
        readonly property var entry: row.entry
        // A drop target that dealt with the entry's follow-up itself (a
        // chip opening its command field) sets this.
        property bool consumed: false
        width: row.unit * 6
        height: width
        visible: Drag.active
        z: 1000
        Drag.active: mouse.drag.active
        Drag.keys: ["berth/action"]
        Drag.hotSpot.x: width / 2
        Drag.hotSpot.y: height / 2

        states: State {
            when: mouse.drag.active
            ParentChange { target: proxy; parent: row.Window.contentItem }
        }

        Rectangle {
            anchors.fill: face
            anchors.topMargin: 4
            anchors.bottomMargin: -6
            radius: face.radius + 2
            color: Greys.black
            opacity: 0.35
        }
        Rectangle {
            id: face
            anchors.fill: parent
            radius: width * 0.16
            color: Greys.shade0c
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.16)
            scale: proxy.visible ? 1 : 0.8
            Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutBack } }

            ActionIcon {
                anchors.centerIn: parent
                size: parent.width - row.unit * 2
                entry: row.entry
            }
        }
    }
}
