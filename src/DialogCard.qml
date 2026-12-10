import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import "greys.js" as Greys

// The window's one dialog look: a dark card over a dark veil, centred, with a
// title on the type scale's 20 px that wraps, so a long translation reads
// whole. Escape closes it.
Dialog {
    id: card

    property int unit: 8

    parent: Overlay.overlay
    anchors.centerIn: parent
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    Material.roundedScale: theme.radius
    // Material's dark theme dims with a light veil; a dark app wants a dark one.
    Overlay.modal: Rectangle { color: Greys.veil }

    background: Rectangle {
        color: Greys.shade18
        radius: theme.radius
        border.width: 1
        border.color: Greys.shade2c
    }

    header: Label {
        text: card.title
        visible: card.title !== ""
        wrapMode: Text.Wrap
        padding: card.unit * 3
        bottomPadding: 0
        font.pixelSize: 20
        font.weight: Font.DemiBold
    }
}
