import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "greys.js" as Greys

// Picks the square of a picture that becomes a key image. The square starts
// as the largest one in the middle; drag it to move it, and use the wheel or
// the corner handle (or the keyboard) to resize it.
DialogCard {
    id: dialog

    property string path: ""
    property int target: -1

    signal chosen(string path, int target, rect crop)

    // The picture as drawn inside the stage.
    readonly property real imageX: (stage.width - picture.paintedWidth) / 2
    readonly property real imageY: (stage.height - picture.paintedHeight) / 2
    readonly property real imageW: picture.paintedWidth
    readonly property real imageH: picture.paintedHeight
    readonly property real minSide: Math.min(unit * 3, Math.min(imageW, imageH))
    readonly property real maxSide: Math.min(imageW, imageH)

    function openFor(file, index) {
        path = file
        target = index
        open()
    }

    function fileUrl(file) {
        return "file://" + encodeURI(file).replace(/#/g, "%23").replace(/\?/g, "%3F")
    }

    function resetSquare() {
        if (picture.status !== Image.Ready)
            return
        square.side = maxSide
        square.x = imageX + (imageW - maxSide) / 2
        square.y = imageY + (imageH - maxSide) / 2
    }

    // Keeps the square whole and inside the picture.
    function place(x, y, side) {
        side = Math.max(minSide, Math.min(maxSide, side))
        square.side = side
        square.x = Math.max(imageX, Math.min(imageX + imageW - side, x))
        square.y = Math.max(imageY, Math.min(imageY + imageH - side, y))
    }

    // Resizes around the square's middle.
    function resize(factor) {
        const side = Math.max(minSide, Math.min(maxSide, square.side * factor))
        const cx = square.x + square.side / 2, cy = square.y + square.side / 2
        place(cx - side / 2, cy - side / 2, side)
    }

    function accept() {
        if (picture.status !== Image.Ready || imageW <= 0 || imageH <= 0)
            return
        const crop = Qt.rect((square.x - imageX) / imageW, (square.y - imageY) / imageH,
                             square.side / imageW, square.side / imageH)
        close()
        chosen(path, target, crop)
    }

    title: qsTr("Crop the picture")

    onOpened: stage.forceActiveFocus()
    onClosed: picture.source = ""
    onAboutToShow: picture.source = fileUrl(path)

    ColumnLayout {
        spacing: dialog.unit

        Item {
            id: stage
            // As large as fits, shaped like the picture once it is known.
            readonly property real maxW: Math.min(dialog.unit * 56, (dialog.parent ? dialog.parent.width : 800) - dialog.unit * 16)
            readonly property real maxH: Math.min(dialog.unit * 56, (dialog.parent ? dialog.parent.height : 600) - dialog.unit * 30)
            // Natural size after EXIF rotation, like the importer sees it.
            readonly property real aspect: picture.implicitWidth > 0
                ? picture.implicitHeight / picture.implicitWidth : 1
            Layout.preferredWidth: Math.min(maxW, maxH / aspect)
            Layout.preferredHeight: Math.min(maxH, maxW * aspect)
            focus: true
            onWidthChanged: dialog.resetSquare()
            onHeightChanged: dialog.resetSquare()

            Keys.onPressed: (event) => {
                const step = event.modifiers & Qt.ShiftModifier ? dialog.unit * 4 : dialog.unit
                if (event.key === Qt.Key_Left)
                    dialog.place(square.x - step, square.y, square.side)
                else if (event.key === Qt.Key_Right)
                    dialog.place(square.x + step, square.y, square.side)
                else if (event.key === Qt.Key_Up)
                    dialog.place(square.x, square.y - step, square.side)
                else if (event.key === Qt.Key_Down)
                    dialog.place(square.x, square.y + step, square.side)
                else if (event.key === Qt.Key_Plus || event.key === Qt.Key_Equal)
                    dialog.resize(1.1)
                else if (event.key === Qt.Key_Minus)
                    dialog.resize(1 / 1.1)
                else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                    dialog.accept()
                else
                    return
                event.accepted = true
            }

            Image {
                id: picture
                anchors.fill: parent
                fillMode: Image.PreserveAspectFit
                autoTransform: true
                asynchronous: true
                // Shown, not cropped from: a big photo is decoded small.
                sourceSize: Qt.size(1024, 1024)
                smooth: true
                onStatusChanged: dialog.resetSquare()
            }

            // Shade everything outside the square.
            Rectangle {
                x: dialog.imageX; y: dialog.imageY
                width: dialog.imageW; height: square.y - dialog.imageY
                color: Greys.scrim
            }
            Rectangle {
                x: dialog.imageX; y: square.y + square.side
                width: dialog.imageW; height: dialog.imageY + dialog.imageH - y
                color: Greys.scrim
            }
            Rectangle {
                x: dialog.imageX; y: square.y
                width: square.x - dialog.imageX; height: square.side
                color: Greys.scrim
            }
            Rectangle {
                x: square.x + square.side; y: square.y
                width: dialog.imageX + dialog.imageW - x; height: square.side
                color: Greys.scrim
            }

            Rectangle {
                id: square
                property real side: 0
                width: side
                height: side
                color: "transparent"
                border.width: 2
                border.color: theme.accent
                visible: picture.status === Image.Ready

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.SizeAllCursor
                    preventStealing: true
                    property point grab
                    onPressed: (mouse) => grab = Qt.point(mouse.x, mouse.y)
                    onPositionChanged: (mouse) => dialog.place(square.x + mouse.x - grab.x,
                                                               square.y + mouse.y - grab.y, square.side)
                }

                // The resize handle, bottom right.
                Rectangle {
                    width: dialog.unit * 2
                    height: width
                    x: parent.width - width / 2
                    y: parent.height - height / 2
                    radius: Math.min(theme.radius, 4)
                    color: theme.accent
                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -dialog.unit
                        cursorShape: Qt.SizeFDiagCursor
                        preventStealing: true
                        onPositionChanged: (mouse) => {
                            const p = mapToItem(stage, mouse.x, mouse.y)
                            const side = Math.max(p.x - square.x, p.y - square.y)
                            const fit = Math.min(dialog.imageX + dialog.imageW - square.x,
                                                 dialog.imageY + dialog.imageH - square.y)
                            square.side = Math.max(dialog.minSide, Math.min(fit, side))
                        }
                    }
                }
            }

            WheelHandler {
                onWheel: (event) => dialog.resize(event.angleDelta.y > 0 ? 1.08 : 1 / 1.08)
            }

            BusyIndicator {
                anchors.centerIn: parent
                running: picture.status === Image.Loading
            }
        }

        Label {
            Layout.fillWidth: true
            Layout.preferredWidth: stage.width
            wrapMode: Text.Wrap
            color: Greys.textHint
            font.pixelSize: 11
            text: qsTr("Drag the square to move it. The wheel, the corner or + and − resize it.")
        }
    }

    footer: RowLayout {
        spacing: dialog.unit
        Item { Layout.fillWidth: true }
        Button {
            Material.roundedScale: Math.min(4, theme.radius)
            text: qsTr("Cancel")
            flat: true
            onClicked: dialog.close()
        }
        Button {
            Material.roundedScale: Math.min(4, theme.radius)
            text: qsTr("Use this square")
            highlighted: true
            enabled: picture.status === Image.Ready
            onClicked: dialog.accept()
        }
        Item { implicitWidth: dialog.unit }
    }
}
