import QtQuick
import QtQuick.Controls
import "greys.js" as Greys

// The service's built-in icons as a searchable grid of small pictures, tinted
// with the key's colour; the names stay behind the pictures (tooltips). The
// current icon wears the accent ring. Clicking the current one again clears
// it; the keyboard (Return in the search, Return or Space in the grid) always
// sets the icon, never clears it.
FocusScope {
    id: grid

    property int unit: 8
    // The key's icon name, or "".
    property string current: ""
    // The key's colour (palette name or "#hex"), for the tint.
    property string tint: ""
    property int rows: 2

    // `toggle`: a click, which clears the icon when it is the current one.
    signal picked(string name, bool toggle)

    readonly property int cell: unit * 4
    readonly property var names: {
        const q = search.text.trim().toLowerCase()
        return q ? icons.names.filter(n => n.toLowerCase().indexOf(q) >= 0) : icons.names
    }

    implicitWidth: cell * 8
    implicitHeight: search.height + unit + cell * rows

    InspectorField {
        id: search
        objectName: "iconSearch"
        unit: grid.unit
        anchors.left: parent.left
        anchors.right: parent.right
        placeholderText: qsTr("Search icons")
        Keys.onDownPressed: {
            view.currentIndex = Math.max(0, view.currentIndex)
            view.forceActiveFocus()
        }
        onAccepted: if (grid.names.length > 0) grid.picked(grid.names[0], false)
    }

    GridView {
        id: view
        objectName: "iconGridView"
        anchors.left: parent.left
        anchors.top: search.bottom
        anchors.topMargin: grid.unit
        // Whole rows only, as many as fit (at least `rows`).
        height: Math.max(grid.rows, Math.floor((grid.height - y) / grid.cell)) * grid.cell
        // Whole cells only, and the rows as even as they can be: no last row
        // with one or two icons left over. The rest of the width stays empty.
        readonly property int fit: Math.max(1, Math.floor(grid.width / grid.cell))
        readonly property int columns: count > 0 ? Math.ceil(count / Math.ceil(count / fit)) : fit
        width: columns * grid.cell
        clip: true
        cellWidth: grid.cell
        cellHeight: grid.cell
        boundsBehavior: Flickable.StopAtBounds
        model: grid.names
        currentIndex: -1
        highlightMoveDuration: 0
        keyNavigationWraps: false
        activeFocusOnTab: true
        // Shown only when the icons overflow: a narrowed search leaves one
        // column, and an idle bar over it would take the clicks meant for it.
        ScrollBar.vertical: ScrollBar {
            policy: ScrollBar.AsNeeded
            visible: size < 1
        }

        // The current icon comes into view when the key changes.
        function reveal() {
            const at = grid.names.indexOf(grid.current)
            if (at >= 0)
                positionViewAtIndex(at, GridView.Contain)
        }
        onCountChanged: reveal()
        Connections {
            target: grid
            function onCurrentChanged() { view.reveal() }
        }

        Keys.onReturnPressed: if (currentIndex >= 0) grid.picked(grid.names[currentIndex], false)
        Keys.onEnterPressed: if (currentIndex >= 0) grid.picked(grid.names[currentIndex], false)
        Keys.onSpacePressed: if (currentIndex >= 0) grid.picked(grid.names[currentIndex], false)
        Keys.onUpPressed: (event) => {
            if (currentIndex < Math.floor(width / cellWidth))
                search.forceActiveFocus()
            else
                moveCurrentIndexUp()
        }

        delegate: AbstractButton {
            id: cellButton
            required property string modelData
            required property int index
            readonly property bool chosen: grid.current === modelData
            readonly property bool keyboard: view.activeFocus && GridView.isCurrentItem

            objectName: "icon-" + modelData
            width: grid.cell
            height: grid.cell
            focusPolicy: Qt.NoFocus
            Accessible.name: modelData
            ToolTip.visible: hovered
            ToolTip.delay: 600
            ToolTip.text: modelData
            onClicked: {
                view.currentIndex = index
                grid.picked(modelData, true)
            }
            // The grid hands its keyboard focus to the current cell; the keys
            // that would press the button there (Space, and Return or Enter
            // where the platform says so) are the keyboard picking, not a click.
            function pickByKey(event) {
                event.accepted = true
                grid.picked(modelData, false)
            }
            Keys.onSpacePressed: (event) => pickByKey(event)
            Keys.onReturnPressed: (event) => pickByKey(event)
            Keys.onEnterPressed: (event) => pickByKey(event)

            background: Rectangle {
                anchors.fill: parent
                anchors.margins: 1
                radius: Math.min(4, theme.radius) + 2
                color: Qt.rgba(1, 1, 1, cellButton.hovered ? 0.08 : 0)
                border.width: cellButton.chosen || cellButton.keyboard ? 2 : 0
                border.color: cellButton.chosen ? theme.accent : Qt.alpha(theme.accent, 0.5)
                Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
            }
            contentItem: Item {
                ActionRow.ActionIcon {
                    anchors.centerIn: parent
                    size: grid.unit * 3
                    entry: ({icon: cellButton.modelData, color: grid.tint})
                    scale: cellButton.pressed ? 0.92 : 1
                    Behavior on scale { NumberAnimation { duration: 90; easing.type: Easing.OutCubic } }
                }
            }
        }
    }

    Text {
        anchors.centerIn: view
        visible: view.count === 0
        text: icons.names.length === 0 ? qsTr("No icons yet") : qsTr("No icons match “%1”").arg(search.text.trim())
        color: Greys.textHint
        font.pixelSize: 13
    }
}
