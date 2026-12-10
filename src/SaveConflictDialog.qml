import QtQuick
import QtQuick.Controls

// Saving found the set's file changed or deleted since Berth read it
// (another window, an agent, the command line). Changed: Reload (drop my
// edits), Overwrite, or Cancel. Deleted: Save anyway, or Cancel.
ConfirmDialog {
    id: dialog

    // "changed" or "deleted".
    property string kind: "changed"
    property string setName: ""

    signal reloadChosen()
    signal overwriteChosen()

    objectName: "saveConflict"
    destructive: kind === "changed"
    showDiscard: kind === "changed"
    discardText: qsTr("Reload")
    acceptText: kind === "changed" ? qsTr("Overwrite") : qsTr("Save anyway")

    // Worded when asked, for the set as it is at that moment.
    function ask(what) {
        kind = what
        title = kind === "changed" ? qsTr("This set was changed somewhere else")
                                   : qsTr("This set was deleted somewhere else")
        text = kind === "changed"
            ? qsTr("“%1” on disk is no longer what you opened. Reload opens it as it is now and drops your edits; Overwrite saves your edits over it.").arg(setName)
            : qsTr("“%1” is no longer on disk. Save anyway writes it back with your edits.").arg(setName)
        open()
    }

    onSaveChosen: overwriteChosen()
    onDiscardChosen: reloadChosen()
}
