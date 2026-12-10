import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "greys.js" as Greys

// Asks one question with up to three answers: the main one (Save), an
// optional throw-away one (Discard) and Cancel. Escape cancels.
DialogCard {
    id: dialog

    property string text: ""
    property string acceptText: qsTr("Save")
    property string discardText: qsTr("Discard")
    property bool showDiscard: true
    // Without the main answer only Cancel is left (a question that has
    // become a notice, like deleting the live set).
    property bool showAccept: true
    // Paint the main answer as a warning (for deleting).
    property bool destructive: false

    signal saveChosen()
    signal discardChosen()
    signal cancelChosen()

    // Which answer closed the dialog; anything else (Escape) is Cancel.
    property string answer: ""

    width: Math.max(unit * 36, Math.min(parent ? parent.width - unit * 8 : unit * 56, unit * 60))

    onOpened: {
        answer = ""
        focusAnswer()
    }

    // The keyboard goes to the main answer (Return), or to Cancel without one.
    // A destructive main answer (Overwrite, Delete) never takes Return: the
    // keyboard starts on Cancel, so it takes a click to destroy anything.
    function focusAnswer() {
        (showAccept && !destructive ? mainButton : cancelButton).forceActiveFocus()
    }
    onClosed: {
        if (answer === "save")
            saveChosen()
        else if (answer === "discard")
            discardChosen()
        else
            cancelChosen()
    }

    function choose(which) {
        answer = which
        close()
    }

    Label {
        width: dialog.availableWidth
        text: dialog.text
        wrapMode: Text.Wrap
        color: Greys.textSecondary
    }

    footer: RowLayout {
        spacing: dialog.unit
        Item { Layout.fillWidth: true }
        Button {
            id: cancelButton
            Material.roundedScale: Math.min(4, theme.radius)
            text: qsTr("Cancel")
            flat: true
            Keys.onReturnPressed: dialog.choose("cancel")
            Keys.onEnterPressed: dialog.choose("cancel")
            onClicked: dialog.choose("cancel")
        }
        Button {
            Material.roundedScale: Math.min(4, theme.radius)
            visible: dialog.showDiscard
            text: dialog.discardText
            flat: true
            onClicked: dialog.choose("discard")
        }
        Button {
            id: mainButton
            Material.roundedScale: Math.min(4, theme.radius)
            visible: dialog.showAccept
            text: dialog.acceptText
            highlighted: true
            Material.accent: dialog.destructive ? "#e5484d" : theme.accent
            Keys.onReturnPressed: dialog.choose("save")
            Keys.onEnterPressed: dialog.choose("save")
            onClicked: dialog.choose("save")
        }
        Item { implicitWidth: dialog.unit }
    }
}
