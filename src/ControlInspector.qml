import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "greys.js" as Greys

// Edits a control and the strip cell under it as one unit: a row per input
// (the knob's Turn right, Turn left and Press; a round button's Press), each
// a chip that takes a dropped library action, and a row for the label
// picture, which opens the cell's face editor in place. The knob also gets
// "Knob does": one choice that fills all three of its rows.
Item {
    id: inspector

    property int unit: 8
    // The control: 100 or 101 (round buttons) or 102 (the knob's press).
    property int control: -1
    property bool previewsOnly: false

    signal chooseImage(int index)
    signal pictureDropped(int index, string path)
    signal chooseAnimation(int index)
    signal animationDropped(int index, string path)
    signal changeRequested()
    // Change… on the hold row: the library fills the hold.
    signal holdChangeRequested()
    // Something the user should hear about, for the window's error banner.
    signal failed(string message)

    readonly property bool knob: control === deck.controlBase + 2
    readonly property int strip: control >= 0 ? deck.gridCount + control - deck.controlBase : -1
    // The rows' items, top to bottom; Press is the knob's own index.
    readonly property var inputs: knob ? [control + 1, control + 2, control] : [control]
    // The row the library's Enter fills: the one last focused, else Press.
    property int targetIndex: control
    // The hold row, not a press row, was last used.
    property bool targetHold: false
    // The two round buttons and the knob press can be held, on a service
    // that lists it; the knob's turns never are.
    readonly property bool holdOffered: control >= 0 && deck.features.indexOf("hold") >= 0
    // The label picture's editor is open.
    property bool editingLabel: false
    // The row names' column: as wide as the longest name, within reason.
    readonly property real labelWidth: {
        let widest = metrics.advanceWidth(qsTr("Label picture"))
        if (holdOffered)
            widest = Math.max(widest, metrics.advanceWidth(qsTr("When held")))
        if (knob)
            widest = Math.max(widest, metrics.advanceWidth(qsTr("Knob does")))
        for (const index of inputs)
            widest = Math.max(widest, metrics.advanceWidth(inputName(index)))
        return Math.ceil(Math.min(unit * 18, Math.max(unit * 10, widest + 2)))
    }
    FontMetrics {
        id: metrics
        font.pixelSize: 13
    }

    // What "Knob does" offers: Pad brightness only on a service with the
    // pad's own brightness actions; Custom is the rows as they are.
    readonly property var knobChoices: {
        const choices = [{kind: "volume", text: qsTr("Volume")}, {kind: "screen", text: qsTr("Screen brightness")}]
        if ((deck.features, deck.hasFeature("pad-actions")))
            choices.push({kind: "pad", text: qsTr("Pad brightness")})
        choices.push({kind: "custom", text: qsTr("Custom")})
        return choices
    }
    // The choice the three moves match; Custom when none is offered.
    readonly property int knobIndex: {
        const at = knobChoices.findIndex(c => c.kind === deck.knobPreset)
        return at >= 0 ? at : knobChoices.length - 1
    }
    function applyKnobPreset(kind) {
        // A command typed and not applied yet goes in first.
        commit()
        if (kind !== "custom" && kind !== deck.knobPreset)
            deck.setKnobPreset(kind)
    }

    readonly property bool uncommitted: label.uncommitted || rowsUncommitted() || holdChip.uncommitted

    function rowsUncommitted() {
        for (let i = 0; i < rows.count; ++i)
            if (rows.itemAt(i) && rows.itemAt(i).chip.uncommitted)
                return true
        return false
    }
    function commit() {
        label.commit()
        holdChip.commit()
        for (let i = 0; i < rows.count; ++i)
            if (rows.itemAt(i))
                rows.itemAt(i).chip.commit()
    }
    function reload(selectionChanged, force) {
        label.reload(selectionChanged, force)
        holdChip.reload(selectionChanged || force)
        for (let i = 0; i < rows.count; ++i)
            if (rows.itemAt(i))
                rows.itemAt(i).chip.reload(selectionChanged || force)
    }
    function chipFor(index) {
        for (let i = 0; i < rows.count; ++i)
            if (rows.itemAt(i) && rows.itemAt(i).chip.index === index)
                return rows.itemAt(i).chip
        return null
    }
    function focusFirst() {
        if (editingLabel) {
            label.focusFirst()
            return
        }
        const chip = chipFor(targetIndex)
        if (chip)
            chip.forceActiveFocus()
    }
    function focusCommand() {
        editingLabel = false
        const chip = chipFor(targetIndex)
        if (chip)
            chip.focusCommand()
    }
    function focusHoldCommand() {
        editingLabel = false
        if (holdOffered)
            holdChip.focusCommand()
    }
    function inputName(index) {
        return index === control ? qsTr("Press") : (translator.language, deck.controlLabel(index))
    }

    onControlChanged: {
        targetIndex = control
        targetHold = false
        editingLabel = false
    }

    // The control and its strip cell, drawn small.
    component MiniDrawing: Column {
        spacing: inspector.unit
        Item {
            anchors.horizontalCenter: parent.horizontalCenter
            width: inspector.unit * 6
            height: inspector.knob ? width : inspector.unit * 4
            // The knob: a knurled ring round a spun cap.
            Rectangle {
                visible: inspector.knob
                anchors.centerIn: parent
                width: parent.width
                height: width
                radius: width / 2
                color: Greys.shade18
                border.width: 3
                border.color: Greys.shade2b
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 6
                    radius: width / 2
                    gradient: Gradient {
                        GradientStop { position: 0.0; color: Greys.shade8a }
                        GradientStop { position: 0.5; color: Greys.shade3a }
                        GradientStop { position: 1.0; color: Greys.shade6b }
                    }
                    border.width: 1
                    border.color: Qt.rgba(1, 1, 1, 0.15)
                }
            }
            // A round button.
            Rectangle {
                visible: !inspector.knob
                anchors.centerIn: parent
                width: inspector.unit * 4
                height: width
                radius: width / 2
                gradient: Gradient {
                    GradientStop { position: 0.0; color: Greys.shade5a }
                    GradientStop { position: 1.0; color: Greys.shade2c }
                }
                border.width: 1
                border.color: Qt.rgba(1, 1, 1, 0.08)
            }
        }
        // The strip cell: the label picture.
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            width: inspector.unit * 5
            height: width
            radius: Math.min(4, theme.radius)
            color: Greys.shade05
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.08)
            Image {
                anchors.fill: parent
                anchors.margins: 2
                fillMode: Image.PreserveAspectFit
                smooth: true
                mipmap: true
                sourceSize: Qt.size(64, 64)
                source: label.info.edited || inspector.previewsOnly ? label.info.previewUrl
                      : (live.revision, live.serviceRunning ? live.slotUrl(inspector.strip) : "")
            }
        }
    }

    // The inputs and the label picture.
    Item {
        id: rowsView
        anchors.fill: parent
        opacity: inspector.editingLabel ? 0 : 1
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }

        RowLayout {
            anchors.fill: parent
            anchors.margins: inspector.unit * 2
            spacing: inspector.unit * 2
            enabled: deck.folder !== ""

            ColumnLayout {
                Layout.alignment: Qt.AlignTop
                Layout.preferredWidth: inspector.unit * 9
                Layout.fillWidth: false
                spacing: inspector.unit
                MiniDrawing {
                    Layout.alignment: Qt.AlignHCenter
                }
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: inspector.knob ? qsTr("Knob") : (translator.language, deck.controlLabel(inspector.control))
                    color: Greys.text
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                }
            }

            ColumnLayout {
                Layout.alignment: Qt.AlignTop
                Layout.fillWidth: true
                spacing: inspector.unit / 2

                // What the knob does as a whole.
                RowLayout {
                    visible: inspector.knob
                    Layout.fillWidth: true
                    Layout.bottomMargin: inspector.unit / 2
                    spacing: inspector.unit * 2
                    Text {
                        Layout.preferredWidth: inspector.labelWidth
                        text: qsTr("Knob does")
                        color: Greys.textHint
                        font.pixelSize: 13
                        elide: Text.ElideRight
                    }
                    ChoicePicker {
                        id: knobDoes
                        objectName: "knobDoes"
                        Layout.maximumWidth: implicitWidth
                        Layout.fillWidth: true
                        unit: inspector.unit
                        title: qsTr("Knob does")
                        choices: inspector.knobChoices
                        currentIndex: inspector.knobIndex
                        onActivated: (choice) => {
                            inspector.applyKnobPreset(inspector.knobChoices[choice].kind)
                            currentIndex = Qt.binding(() => inspector.knobIndex)
                        }
                    }
                    Item {
                        Layout.fillWidth: true
                    }
                }

                Repeater {
                    id: rows
                    model: inspector.inputs
                    RowLayout {
                        id: row
                        required property int modelData
                        property alias chip: rowChip
                        objectName: "controlRow-" + modelData
                        Layout.fillWidth: true
                        spacing: inspector.unit * 2
                        Text {
                            Layout.preferredWidth: inspector.labelWidth
                            text: inspector.inputName(row.modelData)
                            color: Greys.textHint
                            font.pixelSize: 13
                            elide: Text.ElideRight
                        }
                        ActionChip {
                            id: rowChip
                            unit: inspector.unit
                            Layout.fillWidth: true
                            compact: true
                            index: row.modelData
                            target: inspector.knob && inspector.targetIndex === row.modelData && !inspector.targetHold
                            onActiveFocusChanged: if (activeFocus) {
                                inspector.targetIndex = row.modelData
                                inspector.targetHold = false
                            }
                            onChangeRequested: inspector.changeRequested()
                        }
                    }
                }

                // What it does when held down.
                RowLayout {
                    objectName: "controlHoldRow"
                    visible: inspector.holdOffered
                    Layout.fillWidth: true
                    spacing: inspector.unit * 2
                    Text {
                        Layout.preferredWidth: inspector.labelWidth
                        text: qsTr("When held")
                        color: Greys.textHint
                        font.pixelSize: 13
                        elide: Text.ElideRight
                    }
                    ActionChip {
                        id: holdChip
                        unit: inspector.unit
                        Layout.fillWidth: true
                        compact: true
                        hold: true
                        index: inspector.holdOffered ? inspector.control : -1
                        target: inspector.knob && inspector.targetHold
                        onActiveFocusChanged: if (activeFocus) {
                            inspector.targetIndex = inspector.control
                            inspector.targetHold = true
                        }
                        onChangeRequested: inspector.holdChangeRequested()
                    }
                }

                // The label picture: what the strip cell shows.
                RowLayout {
                    Layout.fillWidth: true
                    spacing: inspector.unit * 2
                    Text {
                        Layout.preferredWidth: inspector.labelWidth
                        text: qsTr("Label picture")
                        color: Greys.textHint
                        font.pixelSize: 13
                        elide: Text.ElideRight
                    }
                    AbstractButton {
                        id: labelRow
                        objectName: "labelPictureRow"
                        Layout.fillWidth: true
                        implicitHeight: inspector.unit * 3.5
                        focusPolicy: Qt.StrongFocus
                        Accessible.name: qsTr("Label picture")
                        onClicked: {
                            inspector.editingLabel = true
                            label.focusFirst()
                        }
                        Keys.onReturnPressed: clicked()
                        Keys.onEnterPressed: clicked()
                        background: Rectangle {
                            radius: Math.min(4, theme.radius)
                            color: labelDrop.containsDrag ? Qt.alpha(theme.accent, 0.16)
                                 : Qt.rgba(1, 1, 1, labelRow.hovered ? 0.08 : 0.06)
                            border.width: 1
                            border.color: labelDrop.containsDrag || labelRow.visualFocus ? theme.accent : Qt.rgba(1, 1, 1, 0.06)
                            Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
                        }
                        contentItem: Item {
                            Text {
                                x: inspector.unit
                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.width - x - edit.width - inspector.unit
                                text: label.info.kind === "image" ? qsTr("Picture")
                                    : label.info.kind === "animation" ? qsTr("Animation")
                                    : label.info.label || label.info.icon || qsTr("Nothing shown")
                                color: label.info.kind === "empty" ? Greys.textHint : Greys.textSoft
                                font.pixelSize: 13
                                font.weight: label.info.kind === "empty" ? Font.Normal : Font.Medium
                                elide: Text.ElideRight
                            }
                            Text {
                                id: edit
                                anchors.right: parent.right
                                anchors.rightMargin: inspector.unit * 1.5
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Edit…")
                                color: Greys.text
                                font.pixelSize: 13
                                font.weight: Font.Medium
                            }
                        }
                        // A picture file dropped here goes on the strip cell.
                        DropArea {
                            id: labelDrop
                            anchors.fill: parent
                            keys: ["text/uri-list"]
                            function path(drag) {
                                return drag.hasUrls && drag.urls.length > 0 ? images.localPicturePath(drag.urls[0]) : ""
                            }
                            onEntered: (drag) => drag.accepted = deck.folder !== "" && path(drag) !== ""
                            onDropped: (drop) => {
                                const file = path(drop)
                                if (!file)
                                    return
                                drop.accept(Qt.CopyAction)
                                inspector.pictureDropped(inspector.strip, file)
                            }
                        }
                    }
                }
            }

            InspectorButton {
                objectName: "clearItem"
                Layout.alignment: Qt.AlignTop
                unit: inspector.unit
                text: qsTr("Clear")
                onClicked: deck.clearItem(inspector.control)
            }
        }
    }

    // The label picture's editor: the strip cell, edited like a key face.
    KeyInspector {
        id: label
        objectName: "labelInspector"
        anchors.fill: parent
        unit: inspector.unit
        index: inspector.strip
        showAction: false
        name: qsTr("Label")
        previewsOnly: inspector.previewsOnly
        opacity: inspector.editingLabel ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
        onChooseImage: (index) => inspector.chooseImage(index)
        onPictureDropped: (index, path) => inspector.pictureDropped(index, path)
        onChooseAnimation: (index) => inspector.chooseAnimation(index)
        onAnimationDropped: (index, path) => inspector.animationDropped(index, path)
        onFailed: (message) => inspector.failed(message)
        onDone: {
            inspector.editingLabel = false
            inspector.focusFirst()
        }
    }
}
