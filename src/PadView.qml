import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Effects
import QtQuick.Layouts
import "greys.js" as Greys

// The N1 drawn front-on, as it sits on the desk: two round buttons and the
// knob on top, each over one of the strip's three small screens, then the
// 3 x 5 keys. It fills its parent and scales to fit, keeping the pad's
// proportions. Every key, strip cell, round button and the knob takes a
// dropped library action (or, on a screen, a dropped picture file). Inside a
// folder a breadcrumb sits above the pad ("Main › Apps"), with Back, and
// position 0 is the folder's back key (greyed: the service draws it).
// A key dragged onto another trades places with it; a right click offers
// Cut, Copy, Paste and Clear.
FocusScope {
    id: pad

    property int unit: 8
    // The set on the pad right now.
    property string liveFolder: ""

    // A double click on a key, strip cell or control.
    signal activated(int index)
    signal pictureDropped(int index, string path)
    // Something to tell in the window's banner (a paste refused or trimmed).
    signal problem(string message)

    readonly property int columns: deck.gridColumns
    readonly property int rows: Math.ceil(deck.gridCount / deck.gridColumns)
    readonly property int stripStart: deck.gridCount
    readonly property int controlStart: deck.controlBase

    // The folders open for editing, outermost first; folders are offered
    // only on a pad service that has them.
    readonly property var folderPath: deck.folderPath
    readonly property bool inFolder: folderPath.length > 0
    readonly property bool foldersOffered: deck.features.indexOf("folders") >= 0
    // The page the pad shows (the service's `page`); empty when unknown.
    property string livePage: ""
    // The open set is not the one on the pad, or the pad shows another page
    // than the one being edited (main or the open folder): its own previews,
    // never the live pictures. A service that names no page: main only.
    readonly property bool previewsOnly: deck.folder !== ""
        && (deck.folder !== liveFolder || (livePage !== "" ? livePage !== deck.pageName : inFolder))
    // What the live pictures can be trusted for.
    readonly property bool blank: !live.serviceRunning
    readonly property bool dimmed: live.serviceRunning && (!live.connected || live.asleep)

    // What a drop may carry: a library action, another key of the pad, or
    // picture files from outside.
    readonly property var dropKeys: ["berth/action", "berth/key", "text/uri-list"]

    function isAction(drag) {
        return drag.keys.indexOf("berth/action") >= 0 && !!drag.source && drag.source.entry !== undefined
    }
    // A key of this pad, dragged: its position, else -1.
    function draggedKey(drag) {
        return drag.keys.indexOf("berth/key") >= 0 && !!drag.source && drag.source.keyPosition !== undefined
            ? drag.source.keyPosition : -1
    }
    function picturePath(drag) {
        return drag.hasUrls && drag.urls.length > 0 ? images.localPicturePath(drag.urls[0]) : ""
    }
    function accepts(drag, index) {
        if (!deck.folder || isBackKey(index))
            return false
        // A key goes onto another key only.
        const from = draggedKey(drag)
        if (from >= 0)
            return index < deck.gridCount && index !== from
        if (isAction(drag))
            return true
        // Only a screen shows a picture.
        return index < controlStart && picturePath(drag) !== ""
    }
    function isBackKey(index) { return inFolder && index === 0 }
    // A click with Ctrl held on a folder key opens the folder.
    function openFolderAt(index) {
        if (!foldersOffered || deck.folderOf(index) === "")
            return false
        deck.openFolder(index)
        return true
    }

    // Takes a drop on `index`; true when it changed something.
    function take(drop, index) {
        if (!accepts(drop, index))
            return false
        const from = draggedKey(drop)
        if (from >= 0) {
            drop.accept(Qt.MoveAction)
            // Focus first, so a field being edited applies to its own key.
            pad.forceActiveFocus()
            const moved = deck.moveItem(from, index)
            deck.selected = index
            return moved
        }
        if (isAction(drop)) {
            drop.accept(Qt.CopyAction)
            deck.applyAction(index, drop.source.entry)
            pad.forceActiveFocus()
            deck.selected = index
            return true
        }
        drop.accept(Qt.CopyAction)
        pad.pictureDropped(index, picturePath(drop))
        return false
    }

    // Cut, copy and paste the item at `index` (a strip screen means its
    // control). A paste that is refused or leaves something out says why.
    function cutItem(index) {
        if (deck.cutItem(index))
            deck.selected = index
    }
    function copyItem(index) { deck.copyItem(index) }
    function pasteItem(index) {
        const message = deck.pasteItem(index)
        if (message)
            pad.problem(message)
        else
            deck.selected = index
    }

    // The right-click menu of a key, strip screen, round button or the knob.
    function openMenu(index, item, x, y) {
        if (!deck.folder || isBackKey(index))
            return
        pad.forceActiveFocus()
        deck.selected = index
        itemMenu.index = index
        itemMenu.canCopy = deck.canCopy(index)
        itemMenu.popup(item, x, y)
    }

    // A row of the menu: its words, and the keys that do the same.
    component MenuEntry: MenuItem {
        id: entry
        property string keys: ""
        implicitHeight: pad.unit * 5
        font.pixelSize: 13
        contentItem: RowLayout {
            spacing: pad.unit * 2
            Label {
                Layout.fillWidth: true
                text: entry.text
                font: entry.font
                color: entry.enabled ? Greys.textMenu : Greys.textDisabled
            }
            Label {
                visible: entry.keys !== ""
                text: entry.keys
                font.pixelSize: 11
                color: entry.enabled ? Greys.textHint : Greys.textDisabled
            }
        }
    }

    Menu {
        id: itemMenu
        objectName: "itemMenu"
        property int index: -1
        property bool canCopy: false
        topPadding: pad.unit
        bottomPadding: pad.unit
        Material.roundedScale: theme.radius
        onClosed: pad.forceActiveFocus()

        background: Rectangle {
            implicitWidth: pad.unit * 26
            color: Greys.shade1d
            radius: theme.radius
            border.width: 1
            border.color: Greys.shade30
            layer.enabled: true
            layer.effect: MultiEffect {
                shadowEnabled: true
                shadowColor: Greys.black
                shadowOpacity: 0.55
                shadowBlur: 1
                shadowVerticalOffset: 6
                autoPaddingEnabled: true
            }
        }

        MenuEntry {
            objectName: "itemMenuCut"
            text: qsTr("Cut")
            keys: qsTr("Ctrl+X")
            enabled: itemMenu.canCopy
            onTriggered: pad.cutItem(itemMenu.index)
        }
        MenuEntry {
            objectName: "itemMenuCopy"
            text: qsTr("Copy")
            keys: qsTr("Ctrl+C")
            enabled: itemMenu.canCopy
            onTriggered: pad.copyItem(itemMenu.index)
        }
        MenuEntry {
            objectName: "itemMenuPaste"
            text: qsTr("Paste")
            keys: qsTr("Ctrl+V")
            enabled: keyClipboard.hasEntry
            onTriggered: pad.pasteItem(itemMenu.index)
        }
        MenuSeparator {}
        MenuEntry {
            objectName: "itemMenuClear"
            text: qsTr("Clear")
            keys: qsTr("Delete")
            enabled: itemMenu.canCopy
            onTriggered: deck.clearItem(itemMenu.index)
        }
    }

    // Feedback for the controls pressed and turned on the pad. The hand's
    // "Turn right" arrives as knob_ccw (the ids are crossed on this unit).
    Connections {
        target: live
        function onInput(id) {
            if (id === "circle_1" || id === "circle_2") {
                const button = id === "circle_1" ? button1 : button2
                button.press()
                stripRepeater.itemAt(button.control - pad.controlStart).glow()
            } else if (id === "knob_ccw" || id === "knob_cw" || id === "knob_press") {
                if (id !== "knob_press")
                    knob.turn(id === "knob_ccw" ? 1 : -1)
                stripRepeater.itemAt(2).glow()
            }
        }
    }

    // Arrows move over the grid; up from the top row goes to the pair
    // (control and strip cell) above that column, and down comes back.
    function moveSelection(dx, dy) {
        const s = deck.selected
        // Nothing, or the pad itself: the arrows start at the first key.
        if (s < 0 || s === deck.padIndex) {
            deck.selected = inFolder ? 1 : 0
            return
        }
        const pairs = deck.stripCount
        if (s >= controlStart) {
            const col = Math.min(s - controlStart, pairs - 1)
            if (dx !== 0)
                deck.selected = controlStart + Math.max(0, Math.min(pairs - 1, col + dx))
            else if (dy > 0)
                deck.selected = Math.min(col, columns - 1)
            return
        }
        const col = Math.max(0, Math.min(columns - 1, s % columns + dx))
        const row = Math.floor(s / columns) + dy
        if (row < 0)
            deck.selected = deck.pairOf(stripStart + Math.min(col, pairs - 1))
        else
            deck.selected = Math.min(row, rows - 1) * columns + col
    }

    // The pad's proportions, as fractions of the body's width, measured from
    // the real unit front-on.
    readonly property real aspect: 2.06
    readonly property real keyFrac: 0.21
    readonly property real gapFrac: 0.048
    readonly property real gridTopFrac: 0.558
    readonly property real stripTopFrac: 0.354
    readonly property real stripHeightFrac: 0.147
    readonly property real cellFrac: 0.126
    readonly property real buttonFrac: 0.137
    readonly property real buttonYFrac: 0.192
    readonly property real knobXFrac: 0.867
    readonly property real knobYFrac: 0.126
    readonly property real knobFrac: 0.298

    // Room over the pad for the breadcrumb, kept wherever folders are
    // offered so the pad does not jump on opening one.
    readonly property int crumbSpace: foldersOffered ? unit * 4 : 0

    // The body's width: as large as fits, with room for the knob's overhang
    // and the shadow.
    readonly property real bodyWidth: {
        const byWidth = (width - unit * 6) / 1.04
        const byHeight = (height - unit * 6 - crumbSpace) / (aspect + 0.08)
        return Math.max(unit * 16, Math.floor(Math.min(byWidth, byHeight)))
    }

    MouseArea {
        // A click on empty space gives the pad the keyboard back.
        anchors.fill: parent
        onClicked: pad.forceActiveFocus()
    }

    Item {
        id: drawing
        readonly property real w: pad.bodyWidth
        width: w
        height: Math.round(w * pad.aspect)
        x: Math.round((pad.width - width) / 2)
        // A touch above centre, leaving room for the shadow below.
        y: Math.round(pad.crumbSpace + (pad.height - pad.crumbSpace - height) / 2 + w * 0.01)

        readonly property real keySize: Math.round(w * pad.keyFrac)
        readonly property real gap: Math.round(w * pad.gapFrac)
        readonly property real gridWidth: keySize * pad.columns + gap * (pad.columns - 1)
        readonly property real gridLeft: Math.round((w - gridWidth) / 2)
        function columnCentre(col) { return gridLeft + col * (keySize + gap) + keySize / 2 }

        PadBody {
            objectName: "padBody"
            anchors.fill: parent
            radius: drawing.w * 0.095
            notchX: drawing.w * pad.knobXFrac
            notchY: drawing.w * pad.knobYFrac
            notchRadius: drawing.w * pad.knobFrac / 2 * 1.09
            selected: deck.selected === deck.padIndex
            // The case itself: the pad's own settings.
            onClicked: {
                pad.forceActiveFocus()
                deck.selected = deck.padIndex
            }
        }

        // The black strip, as wide as the grid.
        Rectangle {
            id: strip
            x: drawing.gridLeft
            y: Math.round(drawing.w * pad.stripTopFrac)
            width: drawing.gridWidth
            height: Math.round(drawing.w * pad.stripHeightFrac)
            radius: Math.max(1, drawing.w * 0.008)
            color: Greys.shade05
            border.width: 1
            border.color: Greys.black

            // A click between its screens is a near miss, not the case.
            MouseArea {
                anchors.fill: parent
                hoverEnabled: true
                onClicked: pad.forceActiveFocus()
            }

            // Its lower lip catches a line of light.
            Rectangle {
                anchors.top: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: parent.radius
                anchors.rightMargin: parent.radius
                height: 1
                color: Qt.rgba(1, 1, 1, 0.07)
            }
        }

        Repeater {
            id: stripRepeater
            model: deck.stripCount
            PadStripCell {
                required property int index
                position: pad.stripStart + index
                view: pad
                width: Math.round(drawing.w * pad.cellFrac)
                height: width
                x: Math.round(drawing.columnCentre(index) - width / 2)
                y: Math.round(strip.y + (strip.height - height) / 2)
            }
        }

        // The gaps between the keys are near misses too, not the case.
        MouseArea {
            objectName: "gridGuard"
            x: drawing.gridLeft
            y: Math.round(drawing.w * pad.gridTopFrac)
            width: drawing.gridWidth
            height: pad.rows * drawing.keySize + (pad.rows - 1) * drawing.gap
            hoverEnabled: true
            onClicked: pad.forceActiveFocus()
        }

        Repeater {
            id: gridRepeater
            model: deck.gridCount
            PadKey {
                required property int index
                position: index
                view: pad
                width: drawing.keySize
                height: width
                x: drawing.gridLeft + (index % pad.columns) * (drawing.keySize + drawing.gap)
                y: Math.round(drawing.w * pad.gridTopFrac)
                   + Math.floor(index / pad.columns) * (drawing.keySize + drawing.gap)
            }
        }

        PadRoundButton {
            id: button1
            control: pad.controlStart
            view: pad
            width: Math.round(drawing.w * pad.buttonFrac)
            height: width
            x: Math.round(drawing.columnCentre(0) - width / 2)
            y: Math.round(drawing.w * pad.buttonYFrac - height / 2)
            // The button's whole column of the slab.
            captionWidth: drawing.keySize + drawing.gap
            // Midway between the button and the strip.
            captionOffset: (strip.y - (y + height)) / 2
            captionSize: drawing.w >= 300 ? 13 : 11
        }

        PadRoundButton {
            id: button2
            control: pad.controlStart + 1
            view: pad
            width: button1.width
            height: width
            x: Math.round(drawing.columnCentre(1) - width / 2)
            y: button1.y
            captionWidth: button1.captionWidth
            captionOffset: button1.captionOffset
            captionSize: button1.captionSize
        }

        PadKnob {
            id: knob
            control: pad.controlStart + 2
            view: pad
            width: Math.round(drawing.w * pad.knobFrac)
            height: width
            x: Math.round(drawing.w * pad.knobXFrac - width / 2)
            y: Math.round(drawing.w * pad.knobYFrac - height / 2)
        }
    }

    // Where the editing is: Back, then "Main › Apps › …"; a folder further
    // out goes back up to it.
    Row {
        id: breadcrumb
        objectName: "breadcrumb"
        visible: pad.inFolder
        x: Math.max(pad.unit, drawing.x)
        y: Math.max(0, drawing.y - pad.crumbSpace - pad.unit)
        width: Math.min(pad.width - x - pad.unit, Math.max(drawing.width, implicitWidth))
        height: pad.unit * 3
        spacing: pad.unit

        InspectorButton {
            id: backButton
            objectName: "folderBack"
            unit: pad.unit
            leftPadding: pad.unit
            text: "‹ " + qsTr("Back")
            Accessible.name: qsTr("Back")
            onClicked: {
                pad.forceActiveFocus()
                deck.closeFolder()
            }
        }

        Row {
            id: trail
            objectName: "breadcrumbTrail"
            anchors.verticalCenter: parent.verticalCenter
            spacing: pad.unit / 2
            // Main, then every folder open; the last is where the editing is.
            readonly property var names: [qsTr("Main")].concat(pad.folderPath)
            Repeater {
                model: trail.names
                Row {
                    id: crumb
                    required property string modelData
                    required property int index
                    readonly property bool last: index === trail.names.length - 1
                    spacing: pad.unit / 2
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        visible: crumb.index > 0
                        text: "›"
                        color: Greys.textHint
                        font.pixelSize: 13
                    }
                    Text {
                        objectName: "crumb-" + crumb.index
                        anchors.verticalCenter: parent.verticalCenter
                        // A long folder name is cut short.
                        width: Math.min(implicitWidth, pad.unit * 20)
                        elide: Text.ElideRight
                        text: crumb.modelData
                        color: crumb.last ? Greys.text : crumbMouse.containsMouse ? Greys.textBody : Greys.textHint
                        font.pixelSize: 13
                        font.weight: crumb.last ? Font.DemiBold : Font.Medium
                        Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
                        MouseArea {
                            id: crumbMouse
                            anchors.fill: parent
                            enabled: !crumb.last
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                pad.forceActiveFocus()
                                for (let open = pad.folderPath.length; open > crumb.index; --open)
                                    deck.closeFolder()
                            }
                        }
                    }
                }
            }
        }
    }
}
