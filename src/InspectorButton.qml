import QtQuick
import QtQuick.Controls
import "greys.js" as Greys

// A compact inspector button. `flat` shows no fill until hovered; `primary`
// fills it with the theme's accent.
AbstractButton {
    id: button

    property int unit: 8
    property bool flat: false
    property bool primary: false
    property bool monospace: false
    // A disabled primary button goes neutral, not a dimmed accent.
    readonly property bool filled: primary && enabled

    focusPolicy: Qt.TabFocus
    implicitHeight: unit * 3
    implicitWidth: label.implicitWidth + leftPadding + rightPadding
    leftPadding: unit * 1.5
    rightPadding: unit * 1.5
    Accessible.name: text

    contentItem: Text {
        id: label
        text: button.text
        color: button.filled ? theme.accentForeground : button.enabled ? Greys.text : Greys.textDisabled
        font.pixelSize: button.monospace ? 11 : 13
        font.family: button.monospace ? "monospace" : Qt.application.font.family
        font.weight: button.filled ? Font.DemiBold : Font.Medium
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    background: Rectangle {
        radius: Math.min(4, theme.radius)
        color: button.filled ? (button.pressed ? Qt.darker(theme.accent, 1.15)
                                 : button.hovered ? Qt.lighter(theme.accent, 1.08) : theme.accent)
             : Qt.rgba(1, 1, 1, button.pressed ? 0.16 : button.hovered ? 0.12 : button.flat ? 0 : 0.08)
        border.width: button.visualFocus ? 1 : 0
        border.color: button.filled ? theme.accentForeground : theme.accent
        Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
    }
}
