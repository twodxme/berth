import QtQuick
import QtQuick.Controls
import "greys.js" as Greys

// What an item does, as one chip: the action's icon and title (the library
// entry it matches, else "Command"), and Change…, which goes to the library.
// A library entry dropped on the chip becomes the item's action. The raw
// command stays editable: under a "Command" disclosure, or (compact, for the
// control rows) in place of the title. Typed text applies when the field is
// left, or through commit(). With `hold` it is the item's hold (what it does
// held down), which takes no "Open folder". A jump to an agent by title shows
// its machine and title as two fields under the chip.
FocusScope {
    id: chip

    property int unit: 8
    // The item whose action this is: a key (0-14) or a control (100-104).
    property int index: -1
    // One line: the command field takes the title's place.
    property bool compact: false
    // The command field is shown.
    property bool commandOpen: false
    // Drawn as the row the library's Enter fills.
    property bool target: false
    // The hold instead of the press.
    property bool hold: false
    // The library entry's icon before the title (off where room is short).
    property bool showIcon: true

    signal changeRequested()

    readonly property bool editable: deck.folder !== ""
    property var info: read()
    function read() { return hold ? deck.holdItem(index) : deck.item(index) }
    readonly property var match: info.action === "command" ? library.entryFor("command", info.command)
                               : info.action === "set" ? library.entryFor("set", info.target)
                               : info.action === "other" ? library.entryFor("action", info.other)
                               : info.action === "agent" ? library.entryFor("agent", "agent") : ({})
    readonly property string title: {
        if (info.action === "none")
            return qsTr("No action")
        // Its folder's name follows the title.
        if (info.action === "folder")
            return qsTr("Open folder")
        // A built-in service action the library knows ("pad:brighter") by name.
        // An action of a newer pad program, on a key that already holds it.
        if (info.action === "other")
            return match.title || (info.other === "agents:answer" ? qsTr("Answer agents")
                                                                   : qsTr("Other: %1 (kept)").arg(info.other))
        if (info.action === "agent")
            return match.title || qsTr("Jump to agent by title")
        if (match.title)
            return match.title
        return info.action === "set" ? qsTr("Switch to %1").arg(info.target) : qsTr("Command")
    }

    // Text typed in the command field that is not applied yet.
    readonly property bool uncommitted: editable && (commandField.activeFocus
                                                     && commandField.text.trim() !== info.command
                                                     || agentFields.visible && agentFields.uncommitted)

    // What the field last loaded: the action as a whole.
    property string loaded: ""
    function actionKey(item) {
        return [item.action, item.command, item.target, item.other].join("\n")
    }
    // Text being typed stays when the item changes some other way (a face
    // edit, a finished preview). An action applied meanwhile (a drop, the
    // library) wins: the field shows it, so leaving the field writes nothing
    // stale over it. `force` (revert, another item) always reloads.
    function reload(force) {
        info = read()
        const key = actionKey(info)
        if (force || !commandField.activeFocus || key !== loaded)
            commandField.text = info.command
        loaded = key
    }
    function commit() {
        if (commandField.activeFocus)
            applyCommand()
        if (agentFields.visible)
            agentFields.commit()
    }
    // Leaving the field unchanged changes nothing (an action Berth does
    // not edit stays as it is); a typed command becomes the action.
    function applyCommand() {
        const command = commandField.text.trim()
        if (!editable || command === info.command)
            return
        if (hold)
            deck.setHoldAction(index, "command", command)
        else
            deck.setAction(index, "command", command)
    }
    function focusCommand() {
        // A jump to an agent just applied: its machine is what to type.
        if (info.action === "agent" && info.machine === "" && editable) {
            agentFields.focusFirst()
            return
        }
        commandOpen = true
        commandField.forceActiveFocus()
        commandField.selectAll()
    }

    onIndexChanged: {
        commandOpen = false
        reload(true)
    }
    Component.onCompleted: reload(true)
    Connections {
        target: deck
        function onItemChanged(changed) {
            if (changed === chip.index)
                chip.reload()
        }
    }
    // Set names arrive later than the set: match titles again then.
    Connections {
        target: library
        function onModelReset() { chip.info = chip.read() }
    }

    objectName: (hold ? "holdChip-" : "actionChip-") + index
    implicitWidth: unit * 28
    // A jump to an agent: its two fields, under the chip.
    readonly property real agentExtra: agentFields.visible ? unit / 2 + agentFields.height : 0
    // What the action does, in a line under the chip, for the ones that say.
    // Answer agents says why it does nothing: held, or the pad program too old.
    readonly property string help: info.action !== "other" ? ""
        : info.other === "agents:answer" ? (hold ? qsTr("Not available when held")
                                                 : match.help || qsTr("Needs a newer pad program"))
        : match.help || ""
    readonly property real helpExtra: helpLine.visible ? unit / 2 + helpLine.height : 0
    implicitHeight: compact ? face.height + agentExtra + helpExtra
                            : face.height + agentExtra + helpExtra + unit / 2 + disclosure.height
                              + (commandOpen ? unit / 2 + commandField.height : 0)
    activeFocusOnTab: true
    Accessible.role: Accessible.Button
    Accessible.name: title

    // Return on the chip goes to the library; in the command field it only
    // applies the command (the field lets the key through afterwards).
    Keys.onReturnPressed: (event) => returnPressed(event)
    Keys.onEnterPressed: (event) => returnPressed(event)
    function returnPressed(event) {
        event.accepted = true
        if (!commandField.activeFocus)
            changeRequested()
    }

    Rectangle {
        id: face
        anchors.left: parent.left
        anchors.right: parent.right
        // A compact chip whose title does not fit gives it a second line.
        height: chip.compact ? (titleBox.twoLines ? chip.unit * 5.5 : chip.unit * 3.5) : chip.unit * 4
        radius: Math.min(4, theme.radius)
        color: drop.containsDrag ? Qt.alpha(theme.accent, 0.16) : Qt.rgba(1, 1, 1, mouse.containsMouse ? 0.08 : 0.06)
        border.width: 1
        border.color: drop.containsDrag || chip.activeFocus && !commandField.activeFocus ? theme.accent
                    : chip.target ? Qt.alpha(theme.accent, 0.45) : Qt.rgba(1, 1, 1, 0.06)
        Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
        Behavior on border.color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }

        MouseArea {
            id: mouse
            anchors.fill: parent
            hoverEnabled: true
            onClicked: chip.forceActiveFocus()
            // An empty chip says what to do; a title the chip cut short is whole here.
            ToolTip.visible: containsMouse && (chip.info.action === "none" || titleText.truncated)
            ToolTip.delay: 600
            ToolTip.text: chip.info.action !== "none" ? chip.title
                        : chip.hold ? qsTr("Drop an action here for when it is held") : qsTr("Drop an action here")
        }

        ActionRow.ActionIcon {
            id: icon
            x: chip.unit
            anchors.verticalCenter: parent.verticalCenter
            size: chip.unit * 2.5
            visible: chip.showIcon && !!chip.match.icon && !(chip.compact && chip.commandOpen)
            entry: chip.match
        }

        // The title; a command no library entry knows shows itself too.
        Item {
            id: titleBox
            readonly property bool twoLines: chip.compact && titleMetrics.advanceWidth > width
            TextMetrics {
                id: titleMetrics
                font: titleText.font
                text: chip.title
            }
            anchors.left: icon.visible ? icon.right : parent.left
            anchors.leftMargin: chip.unit
            anchors.right: compactToggle.left
            anchors.rightMargin: chip.unit
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            visible: !(chip.compact && chip.commandOpen)

            Text {
                id: titleText
                anchors.verticalCenter: parent.verticalCenter
                width: titleBox.twoLines ? parent.width : Math.min(titleMetrics.advanceWidth, parent.width)
                wrapMode: titleBox.twoLines ? Text.Wrap : Text.NoWrap
                maximumLineCount: 2
                text: chip.title
                color: chip.info.action === "none" ? Greys.textHint : Greys.textSoft
                font.pixelSize: 13
                font.weight: chip.info.action === "none" ? Font.Normal : Font.Medium
                elide: Text.ElideRight
            }
            Text {
                readonly property bool folder: chip.info.action === "folder"
                anchors.left: titleText.right
                anchors.leftMargin: chip.unit
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                visible: folder || chip.info.action === "command" && !chip.match.title
                text: folder ? chip.info.target : chip.info.command
                color: Greys.textHint
                font.pixelSize: folder ? 13 : 11
                font.family: folder ? Qt.application.font.family : "monospace"
                elide: Text.ElideRight
            }
        }

        // Compact: the command, edited in place of the title.
        Item {
            id: inlineSlot
            anchors.left: parent.left
            anchors.right: compactToggle.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.margins: 2
            anchors.rightMargin: chip.unit / 2
        }

        // Compact: shows and hides the command field.
        InspectorButton {
            id: compactToggle
            unit: chip.unit
            visible: chip.compact
            width: visible ? implicitWidth : 0
            anchors.right: change.left
            anchors.rightMargin: 2
            anchors.verticalCenter: parent.verticalCenter
            flat: true
            leftPadding: chip.unit / 2
            rightPadding: chip.unit / 2
            objectName: chip.hold ? "holdCommandToggle" : "commandToggle"
            text: chip.commandOpen ? qsTr("Done") : ">_"
            monospace: !chip.commandOpen
            Accessible.name: chip.commandOpen ? qsTr("Done") : qsTr("Edit the command")
            ToolTip.visible: hovered && !chip.commandOpen
            ToolTip.delay: 600
            ToolTip.text: qsTr("Edit the command")
            enabled: chip.editable
            onClicked: chip.commandOpen ? chip.forceActiveFocus() : chip.focusCommand()
        }

        InspectorButton {
            id: change
            objectName: chip.hold ? "holdChange" : "actionChange"
            unit: chip.unit
            anchors.right: parent.right
            anchors.rightMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            flat: true
            leftPadding: chip.compact ? chip.unit * 0.75 : chip.unit
            rightPadding: chip.compact ? chip.unit * 0.75 : chip.unit
            text: qsTr("Change…")
            enabled: chip.editable
            onClicked: {
                chip.forceActiveFocus()
                chip.changeRequested()
            }
        }

        DropArea {
            id: drop
            anchors.fill: parent
            keys: ["berth/action"]
            // A hold never makes a folder: "Open folder" is not taken.
            onEntered: (drag) => drag.accepted = chip.editable && !!drag.source && drag.source.entry !== undefined
                                                 && !(chip.hold && drag.source.entry.kind === "folder")
            onDropped: (event) => {
                event.accept(Qt.CopyAction)
                if (chip.hold)
                    deck.applyHoldAction(chip.index, event.source.entry)
                else
                    deck.applyAction(chip.index, event.source.entry)
                chip.forceActiveFocus()
                // "Run a command": its command is typed here, in this chip;
                // a jump to an agent, its machine and title.
                if (event.source.entry.kind === "agent") {
                    event.source.consumed = true
                    chip.focusCommand()
                } else if (event.source.entry.kind === "command" && event.source.entry.value === "") {
                    event.source.consumed = true
                    chip.focusCommand()
                }
            }
        }
    }

    AgentJumpFields {
        id: agentFields
        visible: chip.info.action === "agent"
        enabled: chip.editable
        unit: chip.unit
        namePrefix: chip.hold ? "holdAgent" : "agent"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: face.bottom
        anchors.topMargin: chip.unit / 2
        machine: chip.info.machine || ""
        title: chip.info.title || ""
        onApplied: (machine, title) => {
            if (!chip.editable)
                return
            if (chip.hold)
                deck.setHoldAction(chip.index, "agent", machine + ":" + title)
            else
                deck.setAction(chip.index, "agent", machine + ":" + title)
        }
    }

    Text {
        id: helpLine
        objectName: "actionHelp"
        visible: chip.help !== ""
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: face.bottom
        anchors.topMargin: chip.unit / 2
        wrapMode: Text.Wrap
        text: chip.help
        color: Greys.textHint
        font.pixelSize: 11
    }

    // Not compact: "Command", a disclosure under the chip.
    AbstractButton {
        id: disclosure
        visible: !chip.compact
        anchors.top: agentFields.visible ? agentFields.bottom : helpLine.visible ? helpLine.bottom : face.bottom
        anchors.topMargin: chip.unit / 2
        x: 0
        height: chip.unit * 2.5
        focusPolicy: Qt.TabFocus
        Accessible.name: qsTr("Command")
        enabled: chip.editable
        onClicked: chip.commandOpen ? (chip.commandOpen = false) : chip.focusCommand()
        contentItem: Row {
            spacing: chip.unit / 2
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: "›"
                color: Greys.textHint
                font.pixelSize: 15
                rotation: chip.commandOpen ? 90 : 0
                Behavior on rotation { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Command")
                color: disclosure.hovered || disclosure.visualFocus ? Greys.textSoft : Greys.textHint
                font.pixelSize: 11
                font.weight: Font.Medium
                Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
            }
        }
        background: Item {}
    }

    InspectorField {
        id: commandField
        objectName: (chip.hold ? "holdCommandField-" : "commandField-") + chip.index
        unit: chip.unit
        monospace: true
        visible: chip.commandOpen
        enabled: chip.editable
        placeholderText: chip.info.action === "other" ? qsTr("A command replaces “%1”").arg(chip.info.other)
                                                     : qsTr("Command")
        // In the chip when compact, else under the disclosure.
        parent: chip.compact ? inlineSlot : chip
        x: 0
        y: chip.compact ? (inlineSlot.height - height) / 2 : disclosure.y + disclosure.height + chip.unit / 2
        width: parent.width
        height: chip.compact ? inlineSlot.height : chip.unit * 3
        onEditingFinished: chip.applyCommand()
        // Compact: leaving the field gives the title its place back.
        onActiveFocusChanged: if (!activeFocus && chip.compact) chip.commandOpen = false
    }
}
