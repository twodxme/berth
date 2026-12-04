import QtQuick
import QtQuick.Controls
import "palette.js" as Palette

// A row of colour swatches, one per palette name the service understands.
// Picking one hands back its name; the current one wears the accent ring.
Row {
    id: swatches

    property int unit: 8
    // The key's colour: a palette name, a "#hex" value, or "".
    property string current: ""

    signal picked(string name)

    function title(name) {
        switch (name) {
        case "red": return qsTr("Red")
        case "orange": return qsTr("Orange")
        case "yellow": return qsTr("Yellow")
        case "green": return qsTr("Green")
        case "cyan": return qsTr("Cyan")
        case "blue": return qsTr("Blue")
        case "magenta": return qsTr("Magenta")
        case "muted": return qsTr("Muted")
        case "foreground": return qsTr("Foreground")
        }
        return name
    }

    spacing: 2

    Repeater {
        model: Palette.names

        AbstractButton {
            id: swatch
            required property string modelData
            readonly property bool chosen: swatches.current === modelData

            objectName: "swatch-" + modelData
            width: swatches.unit * 2.5
            height: width
            focusPolicy: Qt.TabFocus
            Accessible.name: swatches.title(modelData)
            ToolTip.visible: hovered
            ToolTip.delay: 600
            ToolTip.text: swatches.title(modelData)
            onClicked: swatches.picked(modelData)

            // The accent ring round the chosen one (and round the focused one).
            background: Rectangle {
                radius: width / 2
                color: "transparent"
                border.width: 2
                border.color: theme.accent
                opacity: swatch.chosen || swatch.visualFocus ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
            }
            contentItem: Item {
                Rectangle {
                    anchors.centerIn: parent
                    width: swatch.width - 6
                    height: width
                    radius: width / 2
                    color: Palette.colorOf(swatch.modelData)
                    border.width: 1
                    border.color: Qt.rgba(0, 0, 0, 0.35)
                    scale: swatch.pressed ? 0.88 : swatch.hovered ? 1.08 : 1
                    Behavior on scale { NumberAnimation { duration: 90; easing.type: Easing.OutCubic } }
                }
            }
        }
    }
}
