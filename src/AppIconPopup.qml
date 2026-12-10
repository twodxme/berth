import QtQuick
import QtQuick.Controls
import QtQuick.Templates as T
import "greys.js" as Greys

// The installed apps' own icons, for any key: a search over the apps and a
// grid of their icons, the one the key shows wearing the accent ring. A
// click, or Return (in the search: the first match), picks one and closes.
T.Popup {
    id: popup

    property int unit: 8
    // The desktop id whose icon the key shows, or "".
    property string current: ""

    signal picked(string desktopId)

    readonly property int cell: unit * 5
    readonly property int columns: 7
    // Asked again when a load lands.
    readonly property var allApps: (appCatalog.loading, appCatalog.appsWithIcons())
    readonly property var apps: {
        const q = search.text.trim().toLowerCase()
        return q ? allApps.filter(a => a.name.toLowerCase().indexOf(q) >= 0) : allApps
    }

    function pick(app) {
        if (!app)
            return
        picked(app.desktopId)
        close()
    }

    objectName: "appIconPopup"
    width: cell * columns + leftPadding + rightPadding
    implicitHeight: contentItem.implicitHeight + topPadding + bottomPadding
    padding: unit
    margins: unit
    modal: false
    focus: true
    closePolicy: T.Popup.CloseOnEscape | T.Popup.CloseOnPressOutsideParent

    onOpened: {
        search.text = ""
        search.forceActiveFocus()
        view.currentIndex = -1
        const at = apps.findIndex(a => a.desktopId === current)
        if (at >= 0)
            view.positionViewAtIndex(at, GridView.Contain)
    }

    enter: Transition {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 120; easing.type: Easing.OutCubic }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 90; easing.type: Easing.OutCubic }
    }

    background: Item {
        // A soft shadow lifts it off the inspector under it.
        Rectangle {
            anchors.fill: card
            anchors.topMargin: 4
            anchors.bottomMargin: -8
            anchors.leftMargin: -2
            anchors.rightMargin: -2
            radius: card.radius + 4
            color: Greys.black
            opacity: 0.35
        }
        Rectangle {
            id: card
            anchors.fill: parent
            color: Greys.shade23
            radius: Math.min(4, theme.radius) + 2
            border.width: 1
            border.color: Greys.shade34
        }
    }

    contentItem: Column {
        spacing: popup.unit

        Text {
            width: parent.width
            text: qsTr("App icons")
            color: Greys.textHint
            font.pixelSize: 11
            font.weight: Font.DemiBold
            font.capitalization: Font.AllUppercase
            font.letterSpacing: 0.6
        }

        InspectorField {
            id: search
            objectName: "appIconSearch"
            unit: popup.unit
            width: parent.width
            placeholderText: qsTr("Search apps")
            Keys.onDownPressed: {
                view.currentIndex = Math.max(0, view.currentIndex)
                view.forceActiveFocus()
            }
            onAccepted: popup.pick(popup.apps[0])
        }

        GridView {
            id: view
            objectName: "appIconGrid"
            width: parent.width
            height: popup.cell * 4
            clip: true
            cellWidth: popup.cell
            cellHeight: popup.cell
            boundsBehavior: Flickable.StopAtBounds
            model: popup.apps
            currentIndex: -1
            highlightMoveDuration: 0
            keyNavigationWraps: false
            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
                visible: size < 1
            }

            Keys.onReturnPressed: popup.pick(popup.apps[currentIndex])
            Keys.onEnterPressed: popup.pick(popup.apps[currentIndex])
            Keys.onSpacePressed: popup.pick(popup.apps[currentIndex])
            Keys.onUpPressed: {
                if (currentIndex < popup.columns)
                    search.forceActiveFocus()
                else
                    moveCurrentIndexUp()
            }

            delegate: AbstractButton {
                id: cellButton
                required property var modelData
                required property int index
                readonly property bool chosen: popup.current === modelData.desktopId
                readonly property bool keyboard: view.activeFocus && GridView.isCurrentItem

                objectName: "appIcon-" + modelData.desktopId
                width: popup.cell
                height: popup.cell
                focusPolicy: Qt.NoFocus
                Accessible.name: modelData.name
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: modelData.name
                onClicked: popup.pick(modelData)

                background: Rectangle {
                    anchors.fill: parent
                    anchors.margins: 2
                    radius: Math.min(4, theme.radius) + 2
                    color: Qt.rgba(1, 1, 1, cellButton.hovered ? 0.08 : 0)
                    border.width: cellButton.chosen || cellButton.keyboard ? 2 : 0
                    border.color: cellButton.chosen ? theme.accent : Qt.alpha(theme.accent, 0.5)
                    Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
                }
                contentItem: Item {
                    Image {
                        anchors.centerIn: parent
                        width: popup.unit * 3.5
                        height: width
                        source: cellButton.modelData.iconUrl
                        sourceSize: Qt.size(64, 64)
                        smooth: true
                        mipmap: true
                        scale: cellButton.pressed ? 0.92 : 1
                        Behavior on scale { NumberAnimation { duration: 90; easing.type: Easing.OutCubic } }
                    }
                }
            }

            Text {
                anchors.centerIn: parent
                width: parent.width - popup.unit * 4
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                visible: view.count === 0
                text: appCatalog.loading ? qsTr("Finding apps…")
                    : popup.allApps.length === 0 ? qsTr("No app icons found")
                    : qsTr("No apps match “%1”").arg(search.text.trim())
                color: Greys.textHint
                font.pixelSize: 13
            }
        }
    }
}
