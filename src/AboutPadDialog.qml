import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "greys.js" as Greys

// About this pad: which pad is attached, since when, and how it is set up,
// as the pad service tells it (padInfo). Asked when the dialog opens and
// every 10 s while it stays open; the uptimes move on every second from what
// was told. Nothing runs while it is closed. Copy puts every row on the
// clipboard as text; the serial number has a copy button of its own.
DialogCard {
    id: dialog

    objectName: "aboutPadDialog"
    title: qsTr("About this pad")
    width: Math.min(parent ? parent.width - unit * 8 : unit * 96, unit * 96)
    height: parent ? Math.min(implicitHeight, parent.height - unit * 4) : implicitHeight
    padding: unit * 3
    topPadding: unit * 2

    // The service can tell (an older one has no `info`).
    readonly property bool offered: (deck.features, deck.hasFeature("info"))
    // Epoch seconds, moved on every second while open.
    property real now: Date.now() / 1000
    readonly property var sections: offered ? (padInfo.revision, padInfo.sections(now)) : []

    onOpened: {
        now = Date.now() / 1000
        if (offered)
            padInfo.refresh()
    }
    onOfferedChanged: {
        if (visible && offered)
            padInfo.refresh()
    }

    Timer {
        interval: 1000
        repeat: true
        running: dialog.visible
        onTriggered: dialog.now = Date.now() / 1000
    }
    Timer {
        interval: 10000
        repeat: true
        running: dialog.visible && dialog.offered
        onTriggered: padInfo.refresh()
    }

    FontMetrics {
        id: labelMetrics
        font.pixelSize: 13
    }
    // The widest row label of the given sections, so the values of a
    // column line up.
    function labelWidth(numbers) {
        let widest = 0
        for (const n of numbers)
            for (const row of (sections[n] ? sections[n].rows : []))
                widest = Math.max(widest, labelMetrics.advanceWidth(row.label))
        return Math.ceil(widest)
    }

    // One section: its title, its rows (label, value, maybe a second line),
    // and a note when there is one.
    component Section: ColumnLayout {
        id: section
        required property var data_
        required property int number
        required property real labelWidth
        spacing: dialog.unit
        Layout.fillWidth: true
        Layout.alignment: Qt.AlignTop

        Text {
            objectName: "aboutSection-" + section.number
            Layout.fillWidth: true
            text: section.data_.title
            color: Greys.text
            font.pixelSize: 15
            font.weight: Font.DemiBold
            wrapMode: Text.Wrap
        }
        Text {
            objectName: "aboutNote-" + section.number
            Layout.fillWidth: true
            visible: text !== ""
            text: section.data_.note
            color: Greys.textHint
            font.pixelSize: 13
            wrapMode: Text.Wrap
        }
        // By count, so the rows stay (and a "Copied" with them) while their
        // words change every second.
        Repeater {
            model: section.data_.rows.length
            delegate: RowLayout {
                id: row
                required property int index
                readonly property var modelData: section.data_.rows[index]
                                                 || ({ name: "", label: "", value: "", detail: "", missing: false })
                Layout.fillWidth: true
                spacing: dialog.unit * 2

                Text {
                    objectName: "aboutLabel-" + row.modelData.name
                    Layout.preferredWidth: Math.min(section.labelWidth, section.width * 0.45)
                    Layout.alignment: Qt.AlignTop
                    text: row.modelData.label
                    color: Greys.textHint
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                }
                ColumnLayout {
                    // Beside the serial number its copy button, close by.
                    Layout.fillWidth: !copySerial.visible
                    Layout.maximumWidth: copySerial.visible ? implicitWidth : -1
                    Layout.alignment: Qt.AlignTop
                    spacing: 0
                    Text {
                        objectName: "aboutValue-" + row.modelData.name
                        Layout.fillWidth: true
                        text: row.modelData.value
                        color: row.modelData.missing ? Greys.textDisabled : Greys.text
                        font.pixelSize: 13
                        font.features: { "tnum": 1 }
                        // A serial number breaks only when it cannot fit.
                        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                    }
                    Text {
                        objectName: "aboutDetail-" + row.modelData.name
                        Layout.fillWidth: true
                        visible: text !== ""
                        text: row.modelData.detail
                        color: Greys.textHint
                        font.pixelSize: 11
                        font.features: { "tnum": 1 }
                        wrapMode: Text.Wrap
                    }
                }
                // The serial number alone, for a support form.
                InspectorButton {
                    id: copySerial
                    readonly property bool serial: row.modelData.name === "serial"
                    objectName: serial ? "aboutCopySerial" : ""
                    property bool copied: false
                    visible: serial && !row.modelData.missing
                    // Centred on the value's line without making the row taller.
                    Layout.alignment: Qt.AlignTop
                    Layout.topMargin: -dialog.unit / 2
                    Layout.bottomMargin: -dialog.unit / 2
                    unit: dialog.unit
                    flat: true
                    text: copied ? qsTr("Copied") : qsTr("Copy")
                    Accessible.name: qsTr("Copy") + ", " + qsTr("Serial number")
                    onClicked: copied = padInfo.copySerial()
                    Timer {
                        running: copySerial.copied
                        interval: 1500
                        onTriggered: copySerial.copied = false
                    }
                }
                Item {
                    visible: copySerial.visible
                    Layout.fillWidth: true
                }
            }
        }
    }

    contentItem: Flickable {
        implicitWidth: columns.implicitWidth
        implicitHeight: columns.implicitHeight
        contentHeight: columns.implicitHeight
        contentWidth: width
        interactive: contentHeight > height
        boundsBehavior: Flickable.StopAtBounds
        clip: true

        ColumnLayout {
            id: columns
            width: parent.width
            spacing: dialog.unit * 2

            // An older pad service cannot tell.
            Text {
                objectName: "aboutOldNote"
                Layout.fillWidth: true
                visible: !dialog.offered
                text: qsTr("This pad service cannot tell which pad is attached. Update the pad service to see it here.")
                color: Greys.textHint
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }
            Text {
                objectName: "aboutError"
                Layout.fillWidth: true
                visible: dialog.offered && padInfo.error !== ""
                text: padInfo.error
                color: "#ff9f0a"
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }

            // Device and Pad on the left, Connection on the right.
            RowLayout {
                Layout.fillWidth: true
                visible: dialog.sections.length === 3
                spacing: dialog.unit * 3
                ColumnLayout {
                    readonly property real labelWidth: dialog.labelWidth([0, 2])
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    Layout.alignment: Qt.AlignTop
                    spacing: dialog.unit * 3
                    Section {
                        data_: dialog.sections[0] || ({ title: "", note: "", rows: [] })
                        number: 0
                        labelWidth: parent.labelWidth
                    }
                    Section {
                        data_: dialog.sections[2] || ({ title: "", note: "", rows: [] })
                        number: 2
                        labelWidth: parent.labelWidth
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    Layout.alignment: Qt.AlignTop
                    spacing: dialog.unit * 3
                    Section {
                        data_: dialog.sections[1] || ({ title: "", note: "", rows: [] })
                        number: 1
                        labelWidth: dialog.labelWidth([1])
                    }
                }
            }
        }
    }

    footer: RowLayout {
        spacing: dialog.unit
        Item { Layout.fillWidth: true }
        Button {
            id: copyAll
            objectName: "aboutCopy"
            property bool copied: false
            Material.roundedScale: Math.min(4, theme.radius)
            enabled: dialog.sections.length > 0
            text: copied ? qsTr("Copied") : qsTr("Copy")
            flat: true
            onClicked: {
                padInfo.copy(Date.now() / 1000)
                copied = true
            }
            Timer {
                running: copyAll.copied
                interval: 1500
                onTriggered: copyAll.copied = false
            }
        }
        Button {
            objectName: "aboutDone"
            Material.roundedScale: Math.min(4, theme.radius)
            text: qsTr("Done")
            flat: true
            onClicked: dialog.close()
        }
        Item { implicitWidth: dialog.unit }
    }
}
