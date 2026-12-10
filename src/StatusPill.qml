import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts
import "appname.js" as AppName
import "greys.js" as Greys

// One line on how the pad is doing, most important first: no pad program,
// one too old, the service stopped, the pad unplugged or asleep, the open set not live, or
// live. Stopped offers Start; not live offers Make live. While an app rule
// has put its set on the pad, the line names that set and the app instead
// ("On your pad: Work, for Code"); green only when that is the open set.
Rectangle {
    id: pill

    property int unit: 8
    // "missing", "tooOld", "stopped", "unplugged", "asleep", "notLive" or "live".
    property string status: "live"
    // The window class whose rule chose the set on the pad, or "".
    property string byApp: ""
    // The name of the set on the pad.
    property string padSetName: ""
    // The open set is the one on the pad.
    property bool openOnPad: false

    readonly property bool forApp: byApp !== "" && (status === "live" || status === "notLive")

    signal startRequested()
    signal makeLiveRequested()

    readonly property color tone: status === "missing" || status === "tooOld" || status === "stopped" ? "#ff6961"
                                : status === "unplugged" ? "#ff9f0a"
                                : forApp ? (openOnPad ? "#32d74b" : Greys.textDim)
                                : status === "live" ? "#32d74b" : Greys.textDim
    readonly property bool glows: forApp ? openOnPad : status === "live"
    readonly property string text: forApp ? qsTr("On your pad: %1, for %2").arg(padSetName).arg(AppName.label(byApp))
                                 : status === "missing" ? qsTr("Not installed")
                                 : status === "tooOld" ? qsTr("Too old")
                                 : status === "stopped" ? qsTr("Pad service stopped")
                                 : status === "unplugged" ? qsTr("Pad unplugged")
                                 : status === "asleep" ? qsTr("Pad asleep")
                                 : status === "notLive" ? qsTr("Not live, just editing")
                                 : qsTr("Live on your pad")
    readonly property string actionText: status === "stopped" ? qsTr("Start")
                                       : status === "notLive" ? qsTr("Make live") : ""

    objectName: "statusPill"
    // Inside the pill, 4 px steps: the Start / Make live button sits close to its end.
    readonly property real ends: unit * 2 + (action.visible ? unit / 2 : unit * 2)
    // Whole pixels: the toolbar's layout rounds down, which would cut the words short.
    implicitWidth: Math.ceil(row.implicitWidth) + ends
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
        width: Math.min(Math.ceil(implicitWidth), pill.width - pill.ends)
        spacing: pill.unit

        Item {
            Layout.preferredWidth: pill.unit
            Layout.preferredHeight: pill.unit

            // Live glows softly round its dot.
            MultiEffect {
                source: dot
                anchors.fill: dot
                visible: pill.glows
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
            // A long set name is cut short, never the pill's room for the rest.
            Layout.fillWidth: true
            Layout.maximumWidth: Math.ceil(implicitWidth)
            Layout.minimumWidth: pill.unit * 6
            elide: Text.ElideRight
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
                color: Greys.text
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
