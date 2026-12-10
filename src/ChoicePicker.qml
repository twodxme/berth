import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import QtQuick.Templates as T
import "greys.js" as Greys

// A compact drop-down list of `choices` ({kind, text} each). Its list opens
// above it, as the inspectors sit at the window's foot. Its entries are
// named "<objectName>-<kind>" ("-own" for kind ""), its list
// "<objectName>List".
T.ComboBox {
    id: box

    property int unit: 8
    property var choices: []
    // What the list chooses, for screen readers and the list's own title.
    property string title

    // The list says what it is (when no caption beside it does).
    property bool titled: false
    // As wide as the choice it shows; its list as wide as the longest.
    readonly property real widest: {
        let w = 0
        for (const choice of box.choices)
            w = Math.max(w, choiceMetrics.advanceWidth(choice.text))
        return Math.ceil(w)
    }
    FontMetrics {
        id: choiceMetrics
        font.pixelSize: 13
    }

    implicitWidth: Math.ceil(choiceMetrics.advanceWidth(displayText)) + leftPadding + rightPadding
    implicitHeight: box.unit * 3
    leftPadding: box.unit * 1.5
    rightPadding: box.unit * 3.5
    font.pixelSize: 13
    focusPolicy: Qt.TabFocus
    model: choices
    textRole: "text"
    valueRole: "kind"
    Accessible.name: title

    delegate: T.ItemDelegate {
        id: entry
        required property var modelData
        required property int index
        objectName: box.objectName + "-" + (modelData.kind || "own")
        width: ListView.view ? ListView.view.width : implicitWidth
        implicitHeight: box.unit * 3.5
        leftPadding: box.unit * 1.5
        rightPadding: box.unit * 1.5
        highlighted: box.highlightedIndex === index
        hoverEnabled: true
        Accessible.role: Accessible.RadioButton
        Accessible.name: modelData.text
        Accessible.checked: box.currentIndex === index
        contentItem: RowLayout {
            spacing: box.unit
            Text {
                Layout.fillWidth: true
                text: entry.modelData.text
                color: Greys.text
                font.pixelSize: 13
                elide: Text.ElideRight
            }
            // The one it shows now.
            Shape {
                Layout.preferredWidth: 12
                Layout.preferredHeight: 12
                visible: box.currentIndex === entry.index
                preferredRendererType: Shape.CurveRenderer
                ShapePath {
                    strokeColor: theme.accent
                    strokeWidth: 1.75
                    fillColor: "transparent"
                    capStyle: ShapePath.RoundCap
                    joinStyle: ShapePath.RoundJoin
                    PathPolyline { path: [Qt.point(2, 6.5), Qt.point(5, 9.5), Qt.point(10, 3)] }
                }
            }
        }
        background: Rectangle {
            radius: Math.min(4, theme.radius)
            color: entry.highlighted || entry.hovered ? Qt.rgba(1, 1, 1, 0.08) : "transparent"
            Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }
    }

    indicator: Shape {
        x: box.width - width - box.unit
        y: (box.height - height) / 2
        width: box.unit * 1.5
        height: box.unit * 1.5
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: box.hovered || box.down ? Greys.text : Greys.textHint
            strokeWidth: 1.5
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathPolyline { path: [Qt.point(3, 4.5), Qt.point(6, 7.5), Qt.point(9, 4.5)] }
        }
    }

    contentItem: Text {
        text: box.displayText
        color: box.enabled ? Greys.text : Greys.textDisabled
        font: box.font
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    background: Rectangle {
        radius: Math.min(4, theme.radius)
        color: Qt.rgba(1, 1, 1, box.down ? 0.16 : box.hovered ? 0.12 : 0.08)
        border.width: box.visualFocus ? 1 : 0
        border.color: theme.accent
        Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
    }

    popup: T.Popup {
        objectName: box.objectName + "List"
        y: -height - box.unit / 2
        // Room for the longest choice and the tick beside it.
        width: Math.max(box.width, box.widest + box.unit * 6 + 12)
        implicitHeight: contentItem.implicitHeight + topPadding + bottomPadding
        padding: box.unit / 2

        contentItem: Column {
            Text {
                visible: box.titled
                width: parent.width
                height: box.unit * 3
                leftPadding: box.unit * 1.5
                verticalAlignment: Text.AlignVCenter
                text: box.title
                color: Greys.textHint
                font.pixelSize: 11
                font.weight: Font.DemiBold
                font.capitalization: Font.AllUppercase
                font.letterSpacing: 0.6
            }
            ListView {
                width: parent.width
                implicitHeight: contentHeight
                height: contentHeight
                model: box.popup.visible ? box.delegateModel : null
                currentIndex: box.highlightedIndex
                boundsBehavior: Flickable.StopAtBounds
            }
        }
        background: Item {
            // A soft shadow lifts it off the inspector under it.
            Rectangle {
                anchors.fill: parent
                anchors.margins: -1
                anchors.topMargin: 1
                radius: Math.min(4, theme.radius) + 3
                color: Qt.rgba(0, 0, 0, 0.35)
            }
            Rectangle {
                anchors.fill: parent
                color: Greys.shade23
                radius: Math.min(4, theme.radius) + 2
                border.width: 1
                border.color: Greys.shade34
            }
        }
        enter: Transition {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 120; easing.type: Easing.OutCubic }
        }
        exit: Transition {
            NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 90; easing.type: Easing.OutCubic }
        }
    }
}
