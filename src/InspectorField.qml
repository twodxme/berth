import QtQuick
import QtQuick.Templates as T
import "greys.js" as Greys

// A compact text field for the inspector: a quiet fill, the accent on focus,
// and its placeholder drawn inside it (no floating label).
T.TextField {
    id: field

    property int unit: 8
    property bool monospace: false

    implicitWidth: unit * 20
    implicitHeight: unit * 3
    leftPadding: unit
    rightPadding: unit
    topPadding: 0
    bottomPadding: 0
    verticalAlignment: TextInput.AlignVCenter
    color: Greys.text
    selectionColor: Qt.alpha(theme.accent, 0.45)
    selectedTextColor: Greys.textWhite
    placeholderTextColor: Greys.textHint
    font.pixelSize: 13
    font.family: monospace ? "monospace" : Qt.application.font.family
    selectByMouse: true
    Accessible.name: placeholderText

    background: Rectangle {
        radius: Math.min(4, theme.radius)
        color: Qt.rgba(1, 1, 1, field.activeFocus ? 0.09 : field.hovered ? 0.08 : 0.06)
        border.width: 1
        border.color: field.activeFocus ? theme.accent : Qt.rgba(1, 1, 1, 0.06)
        Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
        Behavior on border.color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
    }

    Text {
        x: field.leftPadding
        width: field.width - field.leftPadding - field.rightPadding
        anchors.verticalCenter: parent.verticalCenter
        text: field.placeholderText
        color: field.placeholderTextColor
        font: field.font
        elide: Text.ElideRight
        visible: !field.length && !field.preeditText
    }
}
