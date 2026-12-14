import QtQuick
import QtQuick.Controls
import "greys.js" as Greys

// No pad program, or one too old: nothing can be edited, so the canvas says
// what is missing and where to get it, in place of the pad. This is the
// first thing someone without the pad program sees.
Item {
    id: state

    property int unit: 8
    // "missing" or "tooOld".
    property string kind: "missing"

    // Where the pad program comes from, as the README says.
    readonly property string source: "https://github.com/twodxme/berth/tree/main/pad"

    objectName: "serviceState"

    readonly property string title: kind !== "tooOld" ? qsTr("Berth needs the streamdock pad program")
        : sets.serviceVersion ? qsTr("Berth needs streamdock %1 or newer, this is %2.")
                                    .arg(sets.minimumServiceVersion).arg(sets.serviceVersion)
        : qsTr("Berth needs streamdock %1 or newer.").arg(sets.minimumServiceVersion)
    readonly property string hint: kind !== "tooOld"
        ? qsTr("Install the pad program and its user service. Berth notices it within a few seconds:")
        : qsTr("Update the pad program and its user service, then open Berth again:")

    Column {
        anchors.centerIn: parent
        width: Math.min(parent.width - state.unit * 8, state.unit * 64)
        spacing: state.unit * 2

        Label {
            objectName: "serviceStateTitle"
            width: parent.width
            text: state.title
            color: Greys.textSoft
            font.pixelSize: 20
            font.weight: Font.Medium
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
        }
        Label {
            objectName: "serviceStateHint"
            width: parent.width
            text: state.hint
            color: Greys.textDim
            font.pixelSize: 13
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
        }
        // The address, selectable, so it can be copied.
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(parent.width, address.implicitWidth + state.unit * 4)
            height: address.implicitHeight + state.unit * 2
            radius: Math.min(4, theme.radius)
            color: Qt.rgba(1, 1, 1, 0.06)
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.08)
            TextEdit {
                id: address
                objectName: "serviceStateSource"
                anchors.centerIn: parent
                width: Math.min(implicitWidth, parent.width - state.unit * 2)
                text: state.source
                readOnly: true
                selectByMouse: true
                color: Greys.textSoft
                selectionColor: theme.accent
                selectedTextColor: theme.accentForeground
                font.family: "monospace"
                font.pixelSize: 13
                wrapMode: TextEdit.WrapAnywhere
                Accessible.role: Accessible.StaticText
                Accessible.name: text
            }
        }
    }
}
