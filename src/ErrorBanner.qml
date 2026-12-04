import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Something that went wrong, said in a card that slides down under the
// toolbar. Closing it hides that message until a different one comes.
Item {
    id: banner

    property int unit: 8
    property string text: ""
    // Amber for a warning; red otherwise.
    property bool warning: false

    // The close button was clicked.
    signal dismissed()

    // The message closed by hand; cleared once the message goes away.
    property string dismissedText: ""
    readonly property bool shown: text !== "" && text !== dismissedText
    // What the card says, kept while it slides away.
    property string shownText: text

    onTextChanged: {
        if (text !== "")
            shownText = text
        else
            dismissedText = ""
    }

    readonly property color tone: warning ? "#ffb340" : "#ff6961"

    implicitHeight: shown ? card.height + unit : 0
    Behavior on implicitHeight { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
    clip: true
    visible: implicitHeight > 0

    Rectangle {
        id: card
        anchors.left: parent.left
        anchors.right: parent.right
        // Pinned to the bottom edge, so it slides down as the banner opens.
        anchors.bottom: parent.bottom
        anchors.bottomMargin: banner.unit
        height: Math.max(banner.unit * 5, row.implicitHeight + banner.unit * 2)
        radius: theme.radius
        color: Qt.rgba(0.11, 0.09, 0.10, 0.94)
        border.width: 1
        border.color: Qt.rgba(banner.tone.r, banner.tone.g, banner.tone.b, 0.35)

        // A thin bar of the tone along the leading edge.
        Rectangle {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.margins: banner.unit
            width: 3
            radius: 1.5
            color: banner.tone
        }

        RowLayout {
            id: row
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.leftMargin: banner.unit * 3
            anchors.rightMargin: banner.unit / 2
            spacing: banner.unit

            Label {
                objectName: "bannerText"
                Layout.fillWidth: true
                text: banner.shownText
                color: "#f2f2f5"
                font.pixelSize: 13
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
            }

            AbstractButton {
                id: close
                objectName: "bannerClose"
                focusPolicy: Qt.TabFocus
                Accessible.name: qsTr("Dismiss")
                Layout.preferredWidth: banner.unit * 4
                Layout.preferredHeight: banner.unit * 4
                onClicked: {
                    banner.dismissedText = banner.text
                    banner.dismissed()
                }
                contentItem: Label {
                    text: "×"
                    color: close.hovered ? "#f2f2f5" : "#9a9aa2"
                    font.pixelSize: 20
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
                }
                background: Rectangle {
                    radius: Math.min(4, theme.radius)
                    color: Qt.rgba(1, 1, 1, close.pressed ? 0.12 : close.hovered ? 0.07 : 0)
                    border.width: close.visualFocus ? 1 : 0
                    border.color: theme.accent
                    Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
                }
            }
        }
    }
}
