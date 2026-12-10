import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Shapes
import "greys.js" as Greys

// One of the fifteen keys: a lit square screen sunk in a translucent glass
// frame. It shows what the pad shows right now, unless the key has unsaved
// edits: then its preview with an orange dot, so live and pending never mix.
// When the open set is not the live one it shows its preview too. Inside a
// folder, position 0 is the folder's back key: greyed, it goes back up.
// Dragged onto another key it trades places with it; a right click opens
// the pad's Cut, Copy, Paste and Clear menu.
Item {
    id: key

    property int position: 0
    // The PadView: what the pictures can be trusted for, and where drops go.
    property Item view
    objectName: "padKey" + position

    property var info: deck.item(position)
    // The service's back key, not the set's: never selected or edited.
    readonly property bool back: view.isBackKey(position)
    readonly property bool edited: info.edited && !back
    readonly property bool selected: deck.selected === position
    readonly property url liveUrl: (live.revision, view.blank ? "" : live.slotUrl(position))
    readonly property bool preview: edited || view.previewsOnly
    readonly property url source: back ? "" : preview ? info.previewUrl : liveUrl
    readonly property bool empty: String(source) === ""
    readonly property bool hovered: mouse.containsMouse
    readonly property bool dragOver: drop.containsDrag

    // Times the pad's own press flash was seen on this key.
    property int presses: 0

    // Frame geometry, all from the key's size.
    readonly property real frameRadius: width * 0.07
    readonly property real screenSize: width * 0.74

    Accessible.role: Accessible.Button
    Accessible.name: back ? qsTr("Back")
                   : edited ? qsTr("%1, edited").arg(qsTr("Key %1").arg(position + 1))
                            : qsTr("Key %1").arg(position + 1)

    Connections {
        target: deck
        function onItemChanged(index) {
            if (index === key.position)
                key.info = deck.item(key.position)
        }
    }

    // A press on the pad: the service flashes the key white, then puts its
    // picture back. Each new live picture is sampled small; a turn to mostly
    // white is a press.
    property bool wasWhite: false
    property bool sampled: false
    onLiveUrlChanged: {
        if (key.preview || String(key.liveUrl) === "")
            return
        if (String(probe.pending) !== "")
            probe.unloadImage(probe.pending)
        probe.pending = key.liveUrl
        probe.loadImage(key.liveUrl)
    }
    Canvas {
        id: probe
        width: 8
        height: 8
        opacity: 0
        enabled: false
        property url pending
        onImageLoaded: requestPaint()
        onPaint: {
            if (String(pending) === "" || !isImageLoaded(pending))
                return
            const ctx = getContext("2d")
            ctx.clearRect(0, 0, width, height)
            ctx.drawImage(pending, 0, 0, width, height)
            const data = ctx.getImageData(0, 0, width, height).data
            let bright = 0
            for (let i = 0; i < data.length; i += 4)
                if (data[i] > 220 && data[i + 1] > 220 && data[i + 2] > 220)
                    ++bright
            unloadImage(pending)
            pending = ""
            const white = bright * 4 * 2 > data.length
            if (white && !key.wasWhite && key.sampled) {
                key.presses++
                pressPulse.restart()
            }
            key.wasWhite = white
            key.sampled = true
        }
    }

    function settle() { settleAnim.restart() }

    property real pressScale: 1
    property real settleScale: 1
    SequentialAnimation {
        id: pressPulse
        NumberAnimation { target: key; property: "pressScale"; to: 0.96; duration: 45; easing.type: Easing.OutCubic }
        NumberAnimation { target: key; property: "pressScale"; to: 1; duration: 45; easing.type: Easing.OutCubic }
    }
    NumberAnimation {
        id: settleAnim
        target: key
        property: "settleScale"
        from: 1.06
        to: 1
        duration: 200
        easing.type: Easing.OutBack
    }

    // Hover lifts the key a pixel.
    transform: Translate {
        y: key.hovered || key.dragOver ? -1 : 0
        Behavior on y { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
    }

    Item {
        id: face
        anchors.fill: parent
        scale: key.pressScale * key.settleScale

        // Shadow on the slab: soft below, tight at the edge.
        Rectangle {
            anchors.fill: parent
            anchors.topMargin: key.width * 0.05
            anchors.bottomMargin: -key.width * 0.06
            anchors.leftMargin: -key.width * 0.01
            anchors.rightMargin: -key.width * 0.01
            radius: key.frameRadius * 1.6
            color: Greys.black
            opacity: 0.22
        }
        Rectangle {
            anchors.fill: parent
            anchors.topMargin: key.width * 0.02
            anchors.bottomMargin: -key.width * 0.025
            radius: key.frameRadius
            color: Greys.black
            opacity: 0.5
        }

        // The frame's dark body.
        Rectangle {
            id: frame
            anchors.fill: parent
            radius: key.frameRadius
            color: Greys.shade0c
        }

        // The screen's light, caught and spread by the glass. It blurs its
        // own small copy of the picture, so the screen itself stays untouched.
        // Drawn at one fixed size and scaled to the key: MultiEffect keeps
        // stale blur buffers when its source changes size (a window resized
        // small and back smeared every glow to the right and clipped it).
        Item {
            readonly property real base: 64
            anchors.centerIn: parent
            width: base
            height: base
            scale: key.width / base
            visible: !key.empty

            Image {
                id: glowSource
                anchors.centerIn: parent
                width: parent.base * 0.74
                height: width
                source: key.source
                sourceSize: Qt.size(32, 32)
                visible: false
            }
            MultiEffect {
                source: glowSource
                anchors.centerIn: parent
                width: parent.base
                height: width
                blurEnabled: true
                blur: 1.0
                // Small enough that the light never reaches a neighbour's screen.
                blurMax: 12
                saturation: 0.4
                opacity: picture.opacity * 0.7
            }
        }

        // Clear glass: bright at the top-left edge, darker towards the bottom right.
        Shape {
            anchors.fill: parent
            preferredRendererType: Shape.CurveRenderer
            ShapePath {
                strokeColor: Qt.rgba(1, 1, 1, 0.13)
                strokeWidth: 1
                fillGradient: LinearGradient {
                    x1: 0; y1: 0
                    x2: key.width * 0.55; y2: key.height * 1.1
                    GradientStop { position: 0.0; color: Qt.rgba(1, 1, 1, 0.20) }
                    GradientStop { position: 0.38; color: Qt.rgba(1, 1, 1, 0.04) }
                    GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0.30) }
                }
                PathRectangle {
                    x: 0.5; y: 0.5
                    width: key.width - 1
                    height: key.height - 1
                    radius: key.frameRadius
                }
            }
        }

        // The well the screen sits in.
        Rectangle {
            anchors.centerIn: parent
            width: key.screenSize + key.width * 0.05
            height: width
            radius: key.width * 0.035
            color: Greys.shade02
            border.width: 1
            border.color: Qt.rgba(0, 0, 0, 0.9)
        }

        // The screen.
        Rectangle {
            id: screen
            objectName: "screen" + key.position
            readonly property url source: key.source
            readonly property bool empty: key.empty
            anchors.centerIn: parent
            width: key.screenSize
            height: width
            radius: key.width * 0.02
            color: Greys.black
            clip: true

            Image {
                id: picture
                anchors.fill: parent
                source: key.source
                fillMode: Image.PreserveAspectFit
                smooth: true
                mipmap: true
                // Disconnected or asleep: a memory of the pad, not the pad.
                opacity: key.view.dimmed && !key.preview ? 0.3 : 1
                visible: !key.empty
            }

            // Hover brightens the screen a little.
            Rectangle {
                anchors.fill: parent
                color: Greys.textWhite
                opacity: key.hovered ? 0.07 : 0
                Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
            }

            // The back key, greyed: the pad draws it, Berth only shows where.
            Column {
                objectName: "backKey"
                anchors.centerIn: parent
                visible: key.back
                opacity: 0.45
                spacing: 0
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "‹"
                    color: Greys.textSecondary
                    font.pixelSize: Math.round(screen.width * 0.4)
                    font.weight: Font.Light
                }
                // The word only where it fits whole; the arrow says it anyway.
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: implicitWidth <= screen.width - 4
                    text: qsTr("Back")
                    color: Greys.textSecondary
                    font.pixelSize: screen.width >= 64 ? 13 : 11
                }
            }

            // An empty key invites a drop.
            Text {
                anchors.centerIn: parent
                text: "+"
                color: Greys.textHint
                font.pixelSize: Math.round(parent.width * 0.45)
                font.weight: Font.Light
                opacity: key.empty && !key.back && (key.hovered || key.dragOver) ? 0.6 : 0
                Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
            }
        }

        // The glass's polished edges catch the light: brightest along the top,
        // a fainter line along the bottom.
        Rectangle {
            x: key.frameRadius
            y: 1
            width: key.width - key.frameRadius * 2
            height: 1
            color: Qt.rgba(1, 1, 1, 0.22)
        }
        Rectangle {
            x: key.frameRadius
            y: key.height - 2
            width: key.width - key.frameRadius * 2
            height: 1
            color: Qt.rgba(1, 1, 1, 0.08)
        }

        // A sliver of reflection across the glass's top-left corner.
        Shape {
            anchors.fill: parent
            preferredRendererType: Shape.CurveRenderer
            ShapePath {
                strokeColor: "transparent"
                fillGradient: LinearGradient {
                    x1: 0; y1: 0
                    x2: key.width * 0.3; y2: key.height * 0.3
                    GradientStop { position: 0.0; color: Qt.rgba(1, 1, 1, 0.16) }
                    GradientStop { position: 1.0; color: Qt.rgba(1, 1, 1, 0) }
                }
                startX: key.frameRadius; startY: 1
                PathLine { x: key.width * 0.42; y: 1 }
                PathLine { x: 1; y: key.height * 0.42 }
                PathLine { x: 1; y: key.frameRadius }
                PathArc { x: key.frameRadius; y: 1; radiusX: key.frameRadius - 1; radiusY: key.frameRadius - 1 }
            }
        }

        // A drop target lights up in the accent colour.
        Rectangle {
            anchors.fill: parent
            radius: key.frameRadius
            color: theme.accent
            opacity: key.dragOver ? 0.18 : 0
            Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }
        Rectangle {
            anchors.fill: parent
            radius: key.frameRadius
            color: "transparent"
            border.width: 2
            border.color: theme.accent
            opacity: key.dragOver ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }
    }

    // The selection ring springs in around the frame.
    Rectangle {
        readonly property real gap: Math.max(3, key.width * 0.06)
        anchors.fill: parent
        anchors.margins: -gap
        radius: key.frameRadius + gap
        color: "transparent"
        border.width: 2
        border.color: theme.accent
        opacity: key.selected ? 1 : 0
        scale: key.selected ? 1 : 1.1
        Behavior on opacity { NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
        Behavior on scale { NumberAnimation { duration: 200; easing.type: Easing.OutBack } }
    }

    // Does something when held: a small accent mark in the lower right corner.
    Rectangle {
        objectName: "holdMark"
        visible: key.info.hasHold && !key.back
        readonly property real size: Math.max(6, Math.round(key.width * 0.12))
        width: size
        height: size
        radius: size / 2
        x: parent.width - size - key.width * 0.08
        y: parent.height - size - key.width * 0.08
        color: theme.accent
        border.width: 1
        border.color: Greys.shade2a
    }

    // Edited, not saved yet.
    Rectangle {
        visible: key.edited
        width: Math.max(8, Math.round(key.width * 0.17))
        height: width
        radius: width / 2
        x: parent.width - width * 0.6
        y: -width * 0.4
        color: "#ff9f0a"
        border.width: 2
        border.color: Greys.shade2a
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        preventStealing: true
        // A key that holds something can be dragged onto another; a short
        // threshold, so a plain click still selects.
        readonly property bool draggable: !key.back && deck.folder !== "" && (key.info, deck.canCopy(key.position))
        drag.target: draggable && (pressedButtons & Qt.LeftButton) ? proxy : null
        drag.threshold: 4
        property bool dragged: false
        onPressed: (event) => {
            dragged = false
            proxy.x = event.x - proxy.width / 2
            proxy.y = event.y - proxy.height / 2
        }
        // The key's screen rides centred under the pointer.
        onPositionChanged: (event) => {
            if (!drag.active)
                return
            dragged = true
            const at = mouse.mapToItem(proxy.parent, event.x, event.y)
            proxy.x = at.x - proxy.width / 2
            proxy.y = at.y - proxy.height / 2
        }
        onReleased: {
            if (proxy.Drag.active && proxy.Drag.drop() === Qt.IgnoreAction)
                key.view.forceActiveFocus()
        }
        // Focus moves first, so a field being edited in the inspector is
        // applied to the item it belongs to before the selection changes.
        // The back key goes back up; Ctrl+click opens a folder key's folder.
        onClicked: (mouse) => {
            if (dragged)
                return
            if (mouse.button === Qt.RightButton) {
                if (!key.back)
                    key.view.openMenu(key.position, key, mouse.x, mouse.y)
                return
            }
            key.view.forceActiveFocus()
            if (key.back) {
                deck.closeFolder()
                return
            }
            if ((mouse.modifiers & Qt.ControlModifier) && key.view.openFolderAt(key.position))
                return
            deck.selected = key.position
        }
        onDoubleClicked: (mouse) => {
            if (key.back || mouse.button !== Qt.LeftButton)
                return
            key.view.forceActiveFocus()
            deck.selected = key.position
            key.view.activated(key.position)
        }
        readonly property bool opensFolder: key.view.foldersOffered && key.info.action === "folder"
        ToolTip.visible: (key.empty || key.back || opensFolder) && containsMouse && !drag.active
        ToolTip.delay: 500
        ToolTip.text: key.back ? qsTr("Back") : opensFolder ? qsTr("Ctrl+click opens the folder")
                                                            : qsTr("Drop an action or picture")
    }

    // What the hand carries while dragging the key: its screen, a little
    // smaller. It rises to the top of the window so nothing covers it.
    Item {
        id: proxy
        objectName: "keyDragProxy" + key.position
        readonly property int keyPosition: key.position
        width: Math.round(key.width * 0.8)
        height: width
        visible: Drag.active
        z: 1000
        Drag.active: mouse.drag.active
        Drag.keys: ["berth/key"]
        Drag.supportedActions: Qt.MoveAction
        Drag.hotSpot.x: width / 2
        Drag.hotSpot.y: height / 2

        states: State {
            when: mouse.drag.active
            ParentChange { target: proxy; parent: key.Window.contentItem }
        }

        Rectangle {
            anchors.fill: parent
            anchors.topMargin: 4
            anchors.bottomMargin: -6
            radius: key.frameRadius + 2
            color: Greys.black
            opacity: 0.35
        }
        Rectangle {
            anchors.fill: parent
            radius: key.frameRadius
            color: Greys.shade0c
            border.width: 2
            border.color: theme.accent
            Image {
                anchors.fill: parent
                anchors.margins: parent.width * 0.1
                source: key.source
                fillMode: Image.PreserveAspectFit
                smooth: true
                mipmap: true
            }
        }
    }

    DropArea {
        id: drop
        anchors.fill: parent
        keys: key.view.dropKeys
        onEntered: (drag) => drag.accepted = key.view.accepts(drag, key.position)
        onDropped: (event) => {
            if (key.view.take(event, key.position))
                key.settle()
        }
    }
}
