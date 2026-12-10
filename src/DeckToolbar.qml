import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "greys.js" as Greys

// The strip across the top of the window: the open set (a menu), how the pad
// is doing, how many changes are not saved yet, and Revert and Save. It is
// transparent; the window lays a frosted surface under it.
Item {
    id: toolbar

    property int unit: 8
    // The live (picked) set, and the set on the pad, which an app rule may
    // have chosen instead.
    property string liveFolder: ""
    property string padFolder: ""
    // Edits waiting anywhere, typed-but-not-applied ones included.
    property bool unsaved: false

    readonly property alias setMenu: setMenu
    readonly property bool openIsLive: deck.folder !== "" && deck.folder === liveFolder
    readonly property string status: statusHelper.stateFor(sets.serviceMissing, sets.serviceTooOld, live.serviceRunning,
                                                            live.connected, live.asleep, openIsLive)
    // No pad program, or one too old: said at once, whatever else is known.
    readonly property bool serviceBlocked: status === "missing" || status === "tooOld"

    signal saveRequested()
    signal revertRequested()
    signal makeLiveRequested()
    signal shortcutsRequested()
    signal aboutBerthRequested()

    objectName: "toolbar"
    implicitHeight: unit * 7

    // A compact toolbar button; `primary` fills it with the theme's accent.
    component ToolbarButton: AbstractButton {
        id: button
        property bool primary: false
        focusPolicy: Qt.TabFocus
        implicitHeight: toolbar.unit * 4
        implicitWidth: Math.max(toolbar.unit * 9, label.implicitWidth + leftPadding + rightPadding)
        leftPadding: toolbar.unit * 2
        rightPadding: toolbar.unit * 2
        // A disabled primary button goes neutral, not a dimmed accent.
        readonly property bool filled: primary && enabled

        contentItem: Label {
            id: label
            text: button.text
            color: button.filled ? theme.accentForeground : button.enabled ? Greys.text : Greys.textDisabled
            font.pixelSize: 13
            font.weight: button.filled ? Font.DemiBold : Font.Medium
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        background: Rectangle {
            radius: Math.min(4, theme.radius)
            color: button.filled ? (button.pressed ? Qt.darker(theme.accent, 1.15)
                                     : button.hovered ? Qt.lighter(theme.accent, 1.08) : theme.accent)
                 : Qt.rgba(1, 1, 1, button.pressed ? 0.16 : button.hovered ? 0.12 : 0.08)
            border.width: button.visualFocus ? 1 : 0
            border.color: button.filled ? theme.accentForeground : theme.accent
            Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: toolbar.unit * 2
        anchors.rightMargin: toolbar.unit * 2
        spacing: toolbar.unit * 2

        SetMenu {
            id: setMenu
            unit: toolbar.unit
            liveFolder: toolbar.liveFolder
            Layout.fillWidth: true
            Layout.minimumWidth: toolbar.unit * 12
            Layout.maximumWidth: toolbar.unit * 30
            Layout.preferredWidth: implicitWidth
            // Nothing to open, make or switch without the pad program.
            enabled: !toolbar.serviceBlocked
        }

        // Nothing is said about the pad until the first service check has
        // answered, so a running service never flashes "stopped" at start.
        // With no set open (not arrived yet, or none at all) "not live" has
        // nothing to be about: the pill stays hidden, keeping its room. No
        // pad program, or one too old, shows at once.
        StatusPill {
            id: pill
            readonly property bool shown: toolbar.serviceBlocked
                                          || live.checked && (deck.folder !== "" || toolbar.status !== "notLive")
            unit: toolbar.unit
            status: toolbar.status
            byApp: live.byApp
            padSetName: live.setName || (sets.count, sets.nameOf(toolbar.padFolder)) || toolbar.padFolder
            openOnPad: deck.folder !== "" && deck.folder === toolbar.padFolder
            Layout.maximumWidth: implicitWidth
            Layout.fillWidth: true
            opacity: shown ? 1 : 0
            enabled: shown
            Behavior on opacity { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
            onStartRequested: live.startService()
            onMakeLiveRequested: toolbar.makeLiveRequested()
        }

        RowLayout {
            objectName: "unsavedCount"
            visible: deck.unsavedCount > 0
            spacing: toolbar.unit
            Layout.fillWidth: true
            Layout.maximumWidth: implicitWidth
            Rectangle {
                Layout.preferredWidth: 6
                Layout.preferredHeight: 6
                radius: width / 2
                color: "#ff9f0a"
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("%n changes not saved", "", deck.unsavedCount)
                color: "#ff9f0a"
                font.pixelSize: 13
                elide: Text.ElideRight
            }
        }

        Item { Layout.fillWidth: true }

        ToolbarButton {
            text: qsTr("Revert")
            enabled: toolbar.unsaved && !toolbar.serviceBlocked
            onClicked: toolbar.revertRequested()
        }
        ToolbarButton {
            objectName: "saveButton"
            primary: true
            // Only a save that reaches the pad right now says so.
            text: toolbar.status === "live" ? qsTr("Save to pad") : qsTr("Save")
            enabled: toolbar.unsaved && !toolbar.serviceBlocked
            onClicked: toolbar.saveRequested()
        }

        // A quiet way in to About Berth (also Shift+F1).
        AbstractButton {
            id: aboutButton
            objectName: "aboutBerthButton"
            text: "i"
            focusPolicy: Qt.TabFocus
            Accessible.name: qsTr("About Berth")
            implicitWidth: toolbar.unit * 4
            implicitHeight: toolbar.unit * 4
            onClicked: toolbar.aboutBerthRequested()
            ToolTip.visible: hovered
            ToolTip.delay: 600
            ToolTip.text: qsTr("About Berth")
            contentItem: Label {
                text: aboutButton.text
                color: aboutButton.hovered ? Greys.text : Greys.textDim
                font.pixelSize: 13
                font.weight: Font.DemiBold
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
            }
            background: Rectangle {
                radius: height / 2
                color: Qt.rgba(1, 1, 1, aboutButton.pressed ? 0.14 : aboutButton.hovered ? 0.10 : 0)
                border.width: 1
                border.color: aboutButton.visualFocus ? theme.accent : Qt.rgba(1, 1, 1, 0.14)
                Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
            }
        }

        // A quiet way in to the keyboard shortcuts (also `?`).
        AbstractButton {
            id: help
            objectName: "shortcutsButton"
            text: "?"
            focusPolicy: Qt.TabFocus
            Accessible.name: qsTr("Keyboard shortcuts")
            implicitWidth: toolbar.unit * 4
            implicitHeight: toolbar.unit * 4
            onClicked: toolbar.shortcutsRequested()
            ToolTip.visible: hovered
            ToolTip.delay: 600
            ToolTip.text: qsTr("Keyboard shortcuts")
            contentItem: Label {
                text: help.text
                color: help.hovered ? Greys.text : Greys.textDim
                font.pixelSize: 13
                font.weight: Font.DemiBold
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
            }
            background: Rectangle {
                radius: height / 2
                color: Qt.rgba(1, 1, 1, help.pressed ? 0.14 : help.hovered ? 0.10 : 0)
                border.width: 1
                border.color: help.visualFocus ? theme.accent : Qt.rgba(1, 1, 1, 0.14)
                Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
            }
        }
    }
}
