import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "greys.js" as Greys

// About Berth: the icon, the name and version, who made it, where to find
// it, what it is built on, and which pad program it found. Reads only what
// the window already knows, so it opens while the pad program is missing.
DialogCard {
    id: dialog

    objectName: "aboutBerthDialog"
    // The title is the app's name, set big below; the card has no header.
    title: ""
    width: Math.min(parent ? parent.width - unit * 8 : unit * 56, unit * 56)
    height: parent ? Math.min(implicitHeight, parent.height - unit * 4) : implicitHeight
    padding: unit * 3
    topPadding: unit * 3

    // The pad program as Berth found it: "streamdock 0.6.0", or why not.
    readonly property string padProgram: {
        const version = sets.serviceVersion
        if (sets.serviceMissing)
            return qsTr("streamdock: not installed")
        if (sets.serviceTooOld)
            return version !== "" ? qsTr("streamdock %1: too old").arg(version) : qsTr("streamdock: too old")
        return version !== "" ? qsTr("streamdock %1").arg(version) : qsTr("streamdock: version unknown")
    }

    onOpened: {
        sets.refreshServiceVersion()
        closeButton.forceActiveFocus(Qt.TabFocusReason)
    }

    // The links are keyboard-reachable: Tab to one, Enter or Space opens it.
    // `lastLink` is what the tests listen to instead of a browser.
    property string lastLink: ""
    // True in tests: the signal fires but no browser starts.
    property bool dryRun: false
    function openLink(url) {
        lastLink = url
        if (!dryRun)
            Qt.openUrlExternally(url)
    }

    component Link: Text {
        id: link
        property string address: ""
        property string shown: ""
        Layout.alignment: Qt.AlignHCenter
        horizontalAlignment: Text.AlignHCenter
        textFormat: Text.StyledText
        linkColor: theme.accent
        color: Greys.text
        font.pixelSize: 13
        text: "<a href=\"https://" + address + "\">" + (shown || address) + "</a>"
        activeFocusOnTab: true
        Accessible.role: Accessible.Link
        Accessible.name: shown || address
        Accessible.focusable: true
        Accessible.onPressAction: open()
        function open() { dialog.openLink("https://" + address) }
        onLinkActivated: open()
        Keys.onReturnPressed: open()
        Keys.onEnterPressed: open()
        Keys.onSpacePressed: open()
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        Rectangle {
            anchors.fill: parent
            anchors.margins: -3
            z: -1
            visible: link.activeFocus
            color: "transparent"
            radius: Math.min(4, theme.radius)
            border.width: 1
            border.color: theme.accent
        }
    }

    contentItem: Flickable {
        implicitWidth: column.implicitWidth
        implicitHeight: column.implicitHeight
        contentHeight: column.implicitHeight
        contentWidth: width
        interactive: contentHeight > height
        boundsBehavior: Flickable.StopAtBounds
        clip: true

        ColumnLayout {
            id: column
            width: parent.width
            spacing: dialog.unit

            // The launcher's own icon.
            Image {
                objectName: "aboutBerthIcon"
                Layout.alignment: Qt.AlignHCenter
                source: "qrc:/berth.svg"
                sourceSize: Qt.size(dialog.unit * 24, dialog.unit * 24)
                Layout.preferredWidth: dialog.unit * 12
                Layout.preferredHeight: dialog.unit * 12
                smooth: true
                Accessible.ignored: true
            }
            Text {
                objectName: "aboutBerthName"
                Layout.fillWidth: true
                Layout.topMargin: dialog.unit
                horizontalAlignment: Text.AlignHCenter
                text: "Berth"
                color: Greys.text
                font.pixelSize: 24
                font.weight: Font.DemiBold
            }
            Text {
                objectName: "aboutBerthVersion"
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("Version %1").arg(padInfo.berthVersion)
                color: Greys.textHint
                font.pixelSize: 13
                font.features: { "tnum": 1 }
            }
            Text {
                objectName: "aboutBerthTagline"
                Layout.fillWidth: true
                Layout.topMargin: dialog.unit
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("Edit what your Stream Dock N1 shows.")
                color: Greys.text
                font.pixelSize: 14
                wrapMode: Text.Wrap
            }

            Text {
                objectName: "aboutBerthAuthor"
                Layout.fillWidth: true
                Layout.topMargin: dialog.unit * 2
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("Made by Tim Steuer")
                color: Greys.text
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }
            Link {
                objectName: "aboutBerthGithub"
                address: "github.com/twodxme/berth"
            }
            Link {
                objectName: "aboutBerthWebsite"
                address: "twodxme.com/berth"
            }
            Text {
                objectName: "aboutBerthLicense"
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("MIT License")
                color: Greys.textHint
                font.pixelSize: 13
            }

            Text {
                Layout.fillWidth: true
                Layout.topMargin: dialog.unit * 2
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("Credits")
                color: Greys.text
                font.pixelSize: 15
                font.weight: Font.DemiBold
            }
            Repeater {
                model: [
                    { name: "Pad", text: qsTr("Pad program: streamdock, based on stevemurr/streamdock by Steve Murr") },
                    { name: "Qt", text: qsTr("Built with Qt 6") },
                    { name: "Omarchy", text: qsTr("Made for Omarchy") }
                ]
                delegate: Text {
                    required property var modelData
                    objectName: "aboutBerthCredit" + modelData.name
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: modelData.text
                    color: Greys.textHint
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                }
            }
            Text {
                objectName: "aboutBerthPadProgram"
                Layout.fillWidth: true
                Layout.topMargin: dialog.unit
                horizontalAlignment: Text.AlignHCenter
                text: dialog.padProgram
                color: sets.serviceMissing || sets.serviceTooOld ? "#ff9f0a" : Greys.text
                font.pixelSize: 13
                font.features: { "tnum": 1 }
                wrapMode: Text.Wrap
            }
        }
    }

    footer: RowLayout {
        spacing: dialog.unit
        Item { Layout.fillWidth: true }
        Button {
            id: closeButton
            objectName: "aboutBerthClose"
            Material.roundedScale: Math.min(4, theme.radius)
            text: qsTr("Close")
            flat: true
            onClicked: dialog.close()
            // Material's own mark for a flat button is too faint on this card.
            Rectangle {
                anchors.fill: parent
                color: "transparent"
                radius: Math.min(4, theme.radius)
                border.width: 1
                border.color: theme.accent
                visible: closeButton.visualFocus
            }
        }
        Item { implicitWidth: dialog.unit }
    }
}
