import QtQuick
import QtQuick.Layouts

// A jump to an agent by its pane's title (agent:<machine>:<title glob>), as
// two fields: the machine's label and the title, where * matches any text.
// Typed text applies when a field is left, or through commit(); text being
// typed stays when the action changes some other way.
Item {
    id: fields

    property int unit: 8
    // What the action says now.
    property string machine: ""
    property string title: ""
    // Prefix for the fields' objectNames ("agent" or "holdAgent").
    property string namePrefix: "agent"

    // The fields were left changed: the action becomes machine:title.
    signal applied(string machine, string title)

    // Text typed in a field and not applied yet.
    readonly property bool uncommitted: (machineField.activeFocus || titleField.activeFocus)
                                        && (typedMachine() !== machine || titleField.text.trim() !== title)

    // The service splits at the first colon: a label cannot hold one.
    function typedMachine() { return machineField.text.trim().replace(/:/g, "") }
    function reload(force) {
        if (force || !machineField.activeFocus)
            machineField.text = machine
        if (force || !titleField.activeFocus)
            titleField.text = title
    }
    function apply() {
        const m = typedMachine(), t = titleField.text.trim()
        if (m !== machine || t !== title)
            applied(m, t)
    }
    function commit() {
        if (machineField.activeFocus || titleField.activeFocus)
            apply()
    }
    function focusFirst() {
        machineField.forceActiveFocus()
        machineField.selectAll()
    }

    onMachineChanged: reload(false)
    onTitleChanged: reload(false)
    Component.onCompleted: reload(true)

    implicitHeight: unit * 3

    RowLayout {
        anchors.fill: parent
        spacing: fields.unit / 2

        InspectorField {
            id: machineField
            objectName: fields.namePrefix + "Machine"
            unit: fields.unit
            Layout.fillWidth: true
            Layout.preferredWidth: 2
            placeholderText: qsTr("Machine")
            onEditingFinished: fields.apply()
        }
        InspectorField {
            id: titleField
            objectName: fields.namePrefix + "Title"
            unit: fields.unit
            Layout.fillWidth: true
            Layout.preferredWidth: 3
            placeholderText: qsTr("Title, * for any text")
            onEditingFinished: fields.apply()
        }
    }
}
