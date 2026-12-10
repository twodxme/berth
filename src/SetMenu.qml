import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Effects
import QtQuick.Layouts
import QtQuick.Shapes
import "greys.js" as Greys

// The open set's name in the toolbar. Clicked, it lists every set (a dot on
// the live one) and what can be done with the open set: New set, Save as,
// Rename, Duplicate, Delete, and Make live when it is not live yet.
AbstractButton {
    id: setMenu

    property int unit: 8
    property string liveFolder: ""
    // The name of a "Save as" or "New set" waiting for its folder to be created.
    property string saveAsName: ""
    property string newSetName: ""
    readonly property bool dialogOpen: namePrompt.visible || deleteConfirm.visible
    readonly property bool popupOpen: menu.visible

    // Opens the name question of New set, for the empty window's button too.
    function askNewSet() { namePrompt.ask("new", qsTr("New set"), qsTr("Create"), "") }
    // The list of sets and what can be done with the open one (Ctrl+P).
    function openMenu() {
        if (!menu.visible)
            menu.popup(setMenu, 0, setMenu.height + unit)
    }
    // Rename the open set (F2).
    function askRename() {
        if (hasSet)
            namePrompt.ask("rename", qsTr("Rename “%1”").arg(setMenu.setName), qsTr("Rename"), deck.name)
    }
    // Delete the open set, asking first (Ctrl+Shift+Delete).
    function askDelete() {
        if (!hasSet)
            return
        // Worded when asked, for the set as it is at that moment.
        deleteConfirm.title = qsTr("Delete “%1”?").arg(setMenu.setName)
        deleteConfirm.text = setMenu.openIsLive
            ? qsTr("This set is live on the pad. Make another set live before deleting it.")
            : qsTr("The set and its pictures are removed from disk.")
        // The live set cannot be deleted: only Cancel.
        deleteConfirm.showAccept = !setMenu.openIsLive
        deleteConfirm.open()
    }

    signal openRequested(string folder)
    signal makeLiveRequested()
    signal newRequested(string name)
    signal saveAsRequested(string name)
    signal renameRequested(string name)
    signal duplicateRequested(string name)
    signal deleteConfirmed()
    // The menu closed: the keyboard goes back to the pad.
    signal done()

    readonly property bool hasSet: deck.folder !== ""
    readonly property bool openIsLive: hasSet && deck.folder === liveFolder
    readonly property string setName: deck.name || deck.folder

    objectName: "setMenuButton"
    text: setName || qsTr("No set open")
    focusPolicy: Qt.TabFocus
    Accessible.role: Accessible.ButtonMenu
    Accessible.name: qsTr("Set: %1").arg(text)
    implicitHeight: unit * 4
    leftPadding: unit * 2
    rightPadding: unit
    onClicked: menu.visible ? menu.close() : openMenu()

    contentItem: RowLayout {
        spacing: setMenu.unit
        Label {
            objectName: "setName"
            Layout.fillWidth: true
            text: setMenu.text
            elide: Text.ElideMiddle
            color: Greys.text
            font.pixelSize: 13
            font.weight: Font.DemiBold
        }
        // A small chevron, turned up while the menu is open.
        Shape {
            Layout.preferredWidth: 8
            Layout.preferredHeight: 5
            preferredRendererType: Shape.CurveRenderer
            rotation: menu.visible ? 180 : 0
            Behavior on rotation { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
            ShapePath {
                strokeColor: Greys.textDim
                strokeWidth: 1.5
                fillColor: "transparent"
                capStyle: ShapePath.RoundCap
                joinStyle: ShapePath.RoundJoin
                startX: 0.75
                startY: 0.75
                PathLine { x: 4; y: 4.25 }
                PathLine { x: 7.25; y: 0.75 }
            }
        }
    }
    background: Rectangle {
        radius: Math.min(4, theme.radius)
        color: Qt.rgba(1, 1, 1, setMenu.pressed || menu.visible ? 0.13 : setMenu.hovered ? 0.10 : 0.07)
        border.width: setMenu.visualFocus ? 1 : 0
        border.color: theme.accent
        Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
    }

    // A row of the menu: compact, 13 px, eliding long names in the middle.
    component Entry: MenuItem {
        id: entry
        property bool dot: false
        property bool current: false
        implicitHeight: setMenu.unit * 5
        font.pixelSize: 13
        height: visible ? implicitHeight : 0
        contentItem: RowLayout {
            spacing: setMenu.unit
            Item {
                Layout.preferredWidth: setMenu.unit
                Layout.preferredHeight: setMenu.unit
                Rectangle {
                    anchors.centerIn: parent
                    width: 6
                    height: 6
                    radius: width / 2
                    visible: entry.dot
                    color: "#32d74b"
                }
            }
            Label {
                Layout.fillWidth: true
                text: entry.text
                elide: Text.ElideMiddle
                font: entry.font
                color: !entry.enabled ? Greys.textDisabled : entry.current ? theme.accent : Greys.textMenu
            }
        }
    }

    Menu {
        id: menu
        objectName: "setMenu"
        width: Math.max(setMenu.width, setMenu.unit * 34)
        topPadding: setMenu.unit
        bottomPadding: setMenu.unit
        Material.roundedScale: theme.radius
        // Closing hands the keyboard back; picking a set that asks first
        // keeps it with the question.
        onClosed: setMenu.done()

        background: Rectangle {
            implicitWidth: setMenu.unit * 34
            color: Greys.shade1d
            radius: theme.radius
            border.width: 1
            border.color: Greys.shade30
            layer.enabled: true
            layer.effect: MultiEffect {
                shadowEnabled: true
                shadowColor: Greys.black
                shadowOpacity: 0.55
                shadowBlur: 1
                shadowVerticalOffset: 6
                autoPaddingEnabled: true
            }
        }

        Instantiator {
            model: sets
            delegate: Entry {
                required property string folder
                required property string name
                required property bool live
                objectName: "setEntry-" + folder
                text: name
                dot: live
                current: folder === deck.folder
                Accessible.name: live ? qsTr("%1, live").arg(name) : name
                onTriggered: setMenu.openRequested(folder)
            }
            onObjectAdded: (index, object) => menu.insertItem(index, object)
            onObjectRemoved: (index, object) => menu.removeItem(object)
        }

        MenuSeparator {}

        Entry {
            text: qsTr("New set…")
            onTriggered: setMenu.askNewSet()
        }
        Entry {
            text: qsTr("Save as…")
            enabled: setMenu.hasSet
            onTriggered: namePrompt.ask("saveAs", qsTr("Save as a new set"), qsTr("Save"), "")
        }
        Entry {
            text: qsTr("Rename…")
            enabled: setMenu.hasSet
            onTriggered: setMenu.askRename()
        }
        Entry {
            text: qsTr("Duplicate…")
            enabled: setMenu.hasSet
            onTriggered: namePrompt.ask("duplicate", qsTr("Duplicate “%1”").arg(setMenu.setName), qsTr("Duplicate"),
                                        qsTr("%1 copy").arg(deck.name))
        }
        Entry {
            text: qsTr("Delete…")
            enabled: setMenu.hasSet
            onTriggered: setMenu.askDelete()
        }

        MenuSeparator {
            visible: makeLiveEntry.visible
            height: visible ? implicitHeight : 0
        }
        Entry {
            id: makeLiveEntry
            text: qsTr("Make live")
            visible: setMenu.hasSet && !setMenu.openIsLive
            onTriggered: setMenu.makeLiveRequested()
        }
    }

    // Asks for a set name for New set, Save as, Rename and Duplicate.
    DialogCard {
        id: namePrompt
        objectName: "setNamePrompt"
        property string purpose: ""
        unit: setMenu.unit
        width: Math.min(parent ? parent.width - setMenu.unit * 8 : setMenu.unit * 50, setMenu.unit * 56)

        function ask(purpose, title, okText, name) {
            namePrompt.purpose = purpose
            namePrompt.title = title
            okButton.text = okText
            nameField.text = name
            open()
        }
        function accept() {
            const name = nameField.text.trim()
            if (!name)
                return
            close()
            if (purpose === "new")
                setMenu.newRequested(name)
            else if (purpose === "saveAs")
                setMenu.saveAsRequested(name)
            else if (purpose === "rename")
                setMenu.renameRequested(name)
            else if (purpose === "duplicate")
                setMenu.duplicateRequested(name)
        }
        onOpened: {
            nameField.forceActiveFocus()
            nameField.selectAll()
        }

        TextField {
            id: nameField
            width: parent.width
            placeholderText: qsTr("Set name")
            onAccepted: namePrompt.accept()
        }

        footer: RowLayout {
            spacing: setMenu.unit
            Item { Layout.fillWidth: true }
            Button {
                Material.roundedScale: Math.min(4, theme.radius)
                text: qsTr("Cancel")
                flat: true
                onClicked: namePrompt.close()
            }
            Button {
                id: okButton
                Material.roundedScale: Math.min(4, theme.radius)
                highlighted: true
                enabled: nameField.text.trim() !== ""
                onClicked: namePrompt.accept()
            }
            Item { implicitWidth: setMenu.unit }
        }
    }

    ConfirmDialog {
        id: deleteConfirm
        objectName: "deleteSetConfirm"
        unit: setMenu.unit
        acceptText: qsTr("Delete")
        showDiscard: false
        destructive: true
        onSaveChosen: setMenu.deleteConfirmed()
    }
}
