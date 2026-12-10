import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "greys.js" as Greys

// Something that went wrong, said in a card that slides down under the
// toolbar. Closing it hides that message until a different one comes.
// In a BannerStack it may be folded away behind the first, which then says
// how many more there are and offers to show them all.
Item {
    id: banner

    property int unit: 8
    property string text: ""
    // Amber for a warning; red otherwise.
    property bool warning: false
    // Folded behind another banner: takes no room while its message stays.
    property bool folded: false
    // How many banners are folded behind this one; with any, the text says
    // so and a button shows them all.
    property int more: 0
    // The others are shown under this one: the button folds them again.
    property bool expanded: false

    // The close button was clicked.
    signal dismissed()
    // Show all / Show less was clicked.
    signal expandToggled()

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

    implicitHeight: shown && !folded ? card.height + unit : 0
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
            radius: Math.min(width / 2, theme.radius)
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
                text: banner.more > 0 ? qsTr("%1 (+%n more)", "", banner.more).arg(banner.shownText)
                                      : banner.shownText
                color: Greys.text
                font.pixelSize: 13
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
            }

            AbstractButton {
                id: toggle
                objectName: "bannerMore"
                visible: banner.more > 0 || banner.expanded
                focusPolicy: Qt.TabFocus
                text: banner.expanded ? qsTr("Show less") : qsTr("Show all")
                Accessible.name: text
                Layout.preferredHeight: banner.unit * 3
                leftPadding: banner.unit
                rightPadding: banner.unit
                onClicked: banner.expandToggled()
                contentItem: Label {
                    text: toggle.text
                    color: toggle.hovered ? Greys.text : Greys.textSecondary
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
                }
                background: Rectangle {
                    radius: Math.min(4, theme.radius)
                    color: Qt.rgba(1, 1, 1, toggle.pressed ? 0.16 : toggle.hovered ? 0.12 : 0.08)
                    border.width: toggle.visualFocus ? 1 : 0
                    border.color: theme.accent
                    Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
                }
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
                    color: close.hovered ? Greys.text : Greys.textDim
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
