import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts

// One line on how the pad is doing, most important first: the service too
// old or stopped, the pad unplugged or asleep, the open set not live, or
// live. Stopped offers Start; not live offers Make live.
Rectangle {
    id: pill

    property int unit: 8
    // "tooOld", "stopped", "unplugged", "asleep", "notLive" or "live".
    property string status: "live"

    signal startRequested()
    signal makeLiveRequested()

    readonly property color tone: status === "tooOld" || status === "stopped" ? "#ff6961"
                                : status === "unplugged" ? "#ff9f0a"
                                : status === "live" ? "#32d74b" : "#9a9aa2"
    readonly property string text: status === "tooOld" ? qsTr("Pad service too old")
                                 : status === "stopped" ? qsTr("Pad service stopped")
                                 : status === "unplugged" ? qsTr("Pad unplugged")
                                 : status === "asleep" ? qsTr("Pad asleep")
                                 : status === "notLive" ? qsTr("Not live, just editing")
                                 : qsTr("Live on your pad")
    readonly property string actionText: status === "stopped" ? qsTr("Start")
                                       : status === "notLive" ? qsTr("Make live") : ""

    objectName: "statusPill"
    // Inside the pill, 4 px steps: the Start / Make live button sits close to its end.
    implicitWidth: row.implicitWidth + unit * 2 + (action.visible ? unit / 2 : unit * 2)
    implicitHeight: unit * 4
    radius: height / 2
    color: Qt.rgba(tone.r, tone.g, tone.b, 0.13)
    border.width: 1
    border.color: Qt.rgba(tone.r, tone.g, tone.b, 0.22)
    Behavior on color { ColorAnimation { duration: 160; easing.type: Easing.OutCubic } }

    Accessible.role: Accessible.StaticText
    Accessible.name: text

    RowLayout {
        id: row
        anchors.verticalCenter: parent.verticalCenter
        anchors.left: parent.left
        anchors.leftMargin: pill.unit * 2
        spacing: pill.unit

        Item {
            Layout.preferredWidth: pill.unit
            Layout.preferredHeight: pill.unit

            // Live glows softly round its dot.
            MultiEffect {
                source: dot
                anchors.fill: dot
                visible: pill.status === "live"
                shadowEnabled: true
                shadowColor: pill.tone
                shadowBlur: 0.8
                shadowScale: 1.6
                shadowHorizontalOffset: 0
                shadowVerticalOffset: 0
                autoPaddingEnabled: true
            }
            Rectangle {
                id: dot
                anchors.fill: parent
                radius: width / 2
                color: pill.tone
                Behavior on color { ColorAnimation { duration: 160; easing.type: Easing.OutCubic } }
            }
        }

        Label {
            objectName: "statusText"
            text: pill.text
            color: pill.tone
            font.pixelSize: 13
            font.weight: Font.Medium
            Behavior on color { ColorAnimation { duration: 160; easing.type: Easing.OutCubic } }
        }

        AbstractButton {
            id: action
            objectName: "statusAction"
            visible: pill.actionText !== ""
            text: pill.actionText
            focusPolicy: Qt.TabFocus
            Layout.preferredHeight: pill.unit * 3
            leftPadding: pill.unit
            rightPadding: pill.unit
            onClicked: pill.status === "stopped" ? pill.startRequested() : pill.makeLiveRequested()

            contentItem: Label {
                text: action.text
                color: "#f2f2f5"
                font.pixelSize: 11
                font.weight: Font.DemiBold
                verticalAlignment: Text.AlignVCenter
                horizontalAlignment: Text.AlignHCenter
            }
            background: Rectangle {
                radius: height / 2
                color: Qt.rgba(1, 1, 1, action.pressed ? 0.24 : action.hovered ? 0.18 : 0.12)
                border.width: action.visualFocus ? 1 : 0
                border.color: theme.accent
                Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
            }
        }
    }
}
