import QtQuick
import QtQuick.Controls
import QtQuick.Shapes
import QtQuick.Templates as T
import "greys.js" as Greys

// The library of ready-made actions down the right of the window: a search
// field over the entries, grouped by category. Drag an entry onto a key or
// control; or highlight it (arrows in the search field) and press Enter, or
// double-click it, to apply it to the selection.
FocusScope {
    id: panel

    property int unit: 8
    // What Enter and double-click apply to: a key, or a control's input.
    property int target: deck.selected
    // They fill the target's hold, not its press (the hold chip was the one
    // last used). The list leaves out "Open folder" meanwhile.
    property bool holdMode: false

    // A "Run a command" entry was applied: its command is still to be typed
    // (or a jump to an agent: its machine and title).
    signal commandRequested()
    // Something the user should hear about, for the window's error banner.
    signal failed(string message)

    objectName: "actionLibrary"

    function focusSearch() {
        search.forceActiveFocus()
        search.selectAll()
    }

    // Applies the entry in `row` to the selection.
    function apply(row) {
        const entry = library.entry(row)
        if (entry.title === undefined)
            return
        if (target < 0) {
            failed(qsTr("Select a key first"))
            return
        }
        if (holdMode)
            deck.applyHoldAction(target, entry)
        else
            deck.applyAction(target, entry)
        afterApply(entry)
    }

    function afterApply(entry) {
        if (entry.kind === "command" && entry.value === "" || entry.kind === "agent")
            commandRequested()
    }

    // The highlight stays on a row while the panel has the keyboard.
    readonly property bool keyboard: search.activeFocus || list.activeFocus
    Binding {
        target: library
        property: "forHold"
        value: panel.holdMode
    }
    // What the target key shows ("agent", "timer", ...): some entries are for
    // one kind of live screen only.
    property string targetLive: target >= 0 ? deck.item(target).live || "" : ""
    Connections {
        target: deck
        function onItemChanged(changed) {
            if (changed === panel.target)
                panel.targetLive = deck.item(panel.target).live || ""
        }
        function onChanged() { panel.targetLive = panel.target >= 0 ? deck.item(panel.target).live || "" : "" }
    }
    onTargetChanged: targetLive = target >= 0 ? deck.item(target).live || "" : ""
    Binding {
        target: library
        property: "liveKind"
        value: panel.targetLive
    }

    Item {
        id: header
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: panel.unit * 6

        T.TextField {
            id: search
            objectName: "librarySearch"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.leftMargin: panel.unit
            anchors.rightMargin: panel.unit
            implicitHeight: panel.unit * 4
            leftPadding: panel.unit * 4
            rightPadding: text ? panel.unit * 4 : panel.unit
            verticalAlignment: TextInput.AlignVCenter
            color: Greys.text
            selectionColor: Qt.alpha(theme.accent, 0.45)
            selectedTextColor: Greys.textWhite
            placeholderText: qsTr("Search actions")
            placeholderTextColor: Greys.textHint
            font.pixelSize: 13
            selectByMouse: true
            text: library.query
            onTextEdited: library.query = text
            Accessible.name: placeholderText

            Keys.onUpPressed: list.decrementCurrentIndex()
            Keys.onDownPressed: list.incrementCurrentIndex()
            onAccepted: panel.apply(list.currentIndex)

            background: Rectangle {
                radius: Math.min(4, theme.radius)
                color: Qt.rgba(1, 1, 1, search.activeFocus ? 0.09 : search.hovered ? 0.08 : 0.06)
                border.width: 1
                border.color: search.activeFocus ? theme.accent : Qt.rgba(1, 1, 1, 0.06)
                Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
                Behavior on border.color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
            }

            Text {
                x: search.leftPadding
                width: search.width - search.leftPadding - search.rightPadding
                anchors.verticalCenter: parent.verticalCenter
                text: search.placeholderText
                color: search.placeholderTextColor
                font: search.font
                elide: Text.ElideRight
                visible: !search.length && !search.preeditText
            }

            // A magnifying glass.
            Shape {
                x: panel.unit * 1.5
                anchors.verticalCenter: parent.verticalCenter
                width: 13
                height: 13
                preferredRendererType: Shape.CurveRenderer
                ShapePath {
                    strokeColor: Greys.textHint
                    strokeWidth: 1.5
                    fillColor: "transparent"
                    capStyle: ShapePath.RoundCap
                    PathAngleArc { centerX: 5.5; centerY: 5.5; radiusX: 4.5; radiusY: 4.5; startAngle: 0; sweepAngle: 360 }
                }
                ShapePath {
                    strokeColor: Greys.textHint
                    strokeWidth: 1.5
                    fillColor: "transparent"
                    capStyle: ShapePath.RoundCap
                    startX: 9; startY: 9
                    PathLine { x: 12.5; y: 12.5 }
                }
            }

            // Clears the search.
            AbstractButton {
                objectName: "librarySearchClear"
                anchors.right: parent.right
                anchors.rightMargin: panel.unit / 2
                anchors.verticalCenter: parent.verticalCenter
                width: panel.unit * 3
                height: width
                focusPolicy: Qt.NoFocus
                opacity: search.text ? 1 : 0
                visible: opacity > 0
                Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
                Accessible.name: qsTr("Clear search")
                onClicked: {
                    library.query = ""
                    search.forceActiveFocus()
                }
                contentItem: Item {}
                background: Rectangle {
                    radius: width / 2
                    color: Qt.rgba(1, 1, 1, parent.hovered ? 0.14 : 0)
                    Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
                    Text {
                        anchors.centerIn: parent
                        text: "✕"
                        color: Greys.textHint
                        font.pixelSize: 11
                    }
                }
            }
        }
    }

    ListView {
        id: list
        objectName: "libraryList"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.bottom: parent.bottom
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        bottomMargin: panel.unit
        model: library
        // No rows made ahead off screen: those are made asynchronously, and a
        // search typed meanwhile resets the list under them (Qt then warns).
        // The rows are light; scrolling makes them as they come.
        cacheBuffer: 0
        keyNavigationWraps: false
        highlightMoveDuration: 0
        currentIndex: 0
        activeFocusOnTab: false

        Keys.onReturnPressed: panel.apply(currentIndex)
        Keys.onEnterPressed: panel.apply(currentIndex)

        // A new search highlights its first match.
        Connections {
            target: library
            function onModelReset() { list.currentIndex = library.rowCount() > 0 ? 0 : -1 }
        }

        delegate: ActionRow {
            required property int index
            required property string title
            required property string icon
            required property string color
            required property string kind
            required property string value
            required property string category
            required property string desktopId
            required property url iconUrl
            required property string help
            width: ListView.view.width
            unit: panel.unit
            entry: ({title: title, icon: icon, color: color, kind: kind, value: value, category: category,
                     desktopId: desktopId, iconUrl: iconUrl, help: help})
            current: panel.keyboard && ListView.isCurrentItem
            onPressed: {
                list.currentIndex = index
                if (!panel.keyboard)
                    list.forceActiveFocus()
            }
            onActivated: panel.apply(index)
            onDropped: panel.afterApply(entry)
        }

        section.property: "category"
        section.delegate: Item {
            required property string section
            width: ListView.view.width
            height: panel.unit * 4
            Text {
                anchors.left: parent.left
                anchors.leftMargin: panel.unit * 2
                anchors.bottom: parent.bottom
                anchors.bottomMargin: panel.unit / 2
                text: parent.section
                font.capitalization: Font.AllUppercase
                color: Greys.textHint
                font.pixelSize: 11
                font.weight: Font.DemiBold
                font.letterSpacing: 0.6
            }
        }

        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            y: panel.unit * 3
            width: parent.width - panel.unit * 4
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            visible: list.count === 0 && library.query !== ""
            text: qsTr("No actions match “%1”").arg(library.query)
            color: Greys.textHint
            font.pixelSize: 13
        }
    }

    // More below: the list fades out rather than ending on a cut row.
    Rectangle {
        anchors.left: list.left
        anchors.right: list.right
        anchors.bottom: list.bottom
        height: panel.unit * 6
        opacity: list.contentHeight > list.height && !list.atYEnd ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        gradient: Gradient {
            GradientStop { position: 0.0; color: Qt.rgba(0.078, 0.078, 0.090, 0) }
            GradientStop { position: 1.0; color: Greys.shade14 }
        }
    }
}
