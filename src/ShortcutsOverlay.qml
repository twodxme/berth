import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "greys.js" as Greys

// Every shortcut, shown with `?`.
DialogCard {
    id: overlay

    objectName: "shortcutsOverlay"
    title: qsTr("Shortcuts")
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    padding: unit * 3
    // Never taller than the window: the list scrolls instead, the notes and
    // About this pad stay in view.
    height: parent ? Math.min(implicitHeight, parent.height - unit * 4) : implicitHeight

    // About this pad was clicked: the window opens it.
    signal aboutRequested()
    // About Berth was clicked.
    signal aboutBerthRequested()

    ColumnLayout {
        // Fills the card, so a card capped to the window shrinks the list.
        anchors.fill: parent
        spacing: overlay.unit * 2

        Flickable {
            id: list
            objectName: "shortcutsList"
            readonly property bool scrolls: contentHeight > height + 0.5
            Layout.fillHeight: true
            Layout.minimumHeight: overlay.unit * 12
            Layout.preferredHeight: rows.implicitHeight
            // Room for the scroll bar beside the rows when it shows.
            Layout.preferredWidth: rows.implicitWidth + (scrolls ? overlay.unit * 2 : 0)
            contentWidth: rows.implicitWidth
            contentHeight: rows.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: list.scrolls ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff }

            ColumnLayout {
                id: rows
                width: list.contentWidth
                spacing: overlay.unit

                Repeater {
                    model: [
                        { keys: "← ↑ → ↓", what: qsTr("Move between keys and controls") },
                        { keys: qsTr("Enter"), what: qsTr("Edit the selected item in the inspector") },
                        { keys: "P", what: qsTr("Select the pad, to change its own settings") },
                        { keys: qsTr("Space"), what: qsTr("Make the open set live") },
                        { keys: "/", what: qsTr("Search the actions") },
                        { keys: qsTr("Ctrl+O"), what: qsTr("Choose an image for the selected screen") },
                        { keys: qsTr("Delete"), what: qsTr("Clear the selected key or control") },
                        { keys: qsTr("Ctrl+X"), what: qsTr("Cut the selected key or control") },
                        { keys: qsTr("Ctrl+C"), what: qsTr("Copy the selected key or control") },
                        { keys: qsTr("Ctrl+V"), what: qsTr("Paste onto the selected key or control") },
                        { keys: qsTr("Ctrl+click"), what: qsTr("Open the folder a key opens") },
                        { keys: qsTr("Ctrl+S"), what: qsTr("Save the set") },
                        { keys: qsTr("Ctrl+R"), what: qsTr("Revert to the saved set (asks first)") },
                        { keys: qsTr("Ctrl+P"), what: qsTr("Open the set menu, to switch sets") },
                        { keys: qsTr("Ctrl+N"), what: qsTr("Make a new set") },
                        { keys: "F2", what: qsTr("Rename the open set") },
                        { keys: qsTr("Ctrl+Shift+Delete"), what: qsTr("Delete the open set (asks first)") },
                        { keys: qsTr("Ctrl+Z"), what: qsTr("Undo (also after Revert)") },
                        { keys: qsTr("Ctrl+Shift+Z"), what: qsTr("Redo") },
                        { keys: qsTr("Esc"), what: qsTr("Leave a field (keeps what you typed), close a menu, or clear the selection") },
                        { keys: "F1", what: qsTr("About this pad") },
                        { keys: qsTr("Shift+F1"), what: qsTr("About Berth") },
                        { keys: "?", what: qsTr("Show or hide this list") },
                        { keys: "Q", what: qsTr("Quit (asks first with unsaved edits)") }
                    ]
                    delegate: RowLayout {
                        required property var modelData
                        spacing: overlay.unit * 2

                        Item {
                            Layout.preferredWidth: overlay.unit * 18
                            implicitHeight: keyLabel.implicitHeight + overlay.unit
                            Rectangle {
                                anchors.right: parent.right
                                width: keyLabel.implicitWidth + overlay.unit * 2
                                height: parent.height
                                radius: Math.min(theme.radius, 4)
                                color: Greys.shade24
                                border.width: 1
                                border.color: Greys.shade34
                                Label {
                                    id: keyLabel
                                    anchors.centerIn: parent
                                    text: modelData.keys
                                    font.family: "monospace"
                                }
                            }
                        }
                        Label {
                            text: modelData.what
                        }
                    }
                }
            }
        }

        Label {
            Layout.maximumWidth: overlay.unit * 60
            wrapMode: Text.Wrap
            color: Greys.textHint
            text: qsTr("Drop a picture file on a screen to use it there.")
        }

        Label {
            Layout.maximumWidth: overlay.unit * 60
            wrapMode: Text.Wrap
            color: Greys.textHint
            text: qsTr("Drag a key onto another to swap them. Right-click an item for Cut, Copy, Paste and Clear.")
        }

        // Which pad this is, and about Berth itself, from the "?" too.
        RowLayout {
            spacing: overlay.unit
            InspectorButton {
                objectName: "shortcutsAbout"
                unit: overlay.unit
                text: qsTr("About this pad")
                onClicked: overlay.aboutRequested()
            }
            InspectorButton {
                objectName: "shortcutsAboutBerth"
                unit: overlay.unit
                text: qsTr("About Berth")
                onClicked: overlay.aboutBerthRequested()
            }
        }
    }
}
