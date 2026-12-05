import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import QtQuick.Templates as T

// Edits one screen, left to right: a large preview of its face; what it
// shows (its own face, or a live screen the service draws) and its face, as
// an icon, title and colour or as a picture; and, for a key, what a press
// does. A strip cell (a control's label picture) has no action of its own:
// `showAction` is off and Done goes back to the control.
Item {
    id: inspector

    property int unit: 8
    // A screen: a key (0-14) or a strip cell (15-17).
    property int index: -1
    property bool showAction: true
    // The name over the Clear button.
    property string name: qsTr("Key %1").arg(index + 1)
    // The open set is not live: the preview shows its own render.
    property bool previewsOnly: false

    signal chooseImage(int index)
    signal pictureDropped(int index, string path)
    // Change… on the action: the library takes the keyboard.
    signal changeRequested()
    // Done, in a strip cell's editor.
    signal done()
    // Something the user should hear about, for the window's error banner.
    signal failed(string message)

    readonly property bool editable: deck.folder !== ""
    property var info: deck.item(index)
    // "face" (icon and label) or "image" (a picture).
    property string faceMode: "face"

    // Text typed and not applied yet; it applies when the field is left, or
    // through commit().
    readonly property bool uncommitted: editable && (titleField.activeFocus && titleField.text.trim() !== info.label
                                                     || chip.uncommitted)

    // The title the field last loaded. Another item, or `force` (revert),
    // always puts the saved one back.
    property string loadedLabel: ""
    function reload(selectionChanged, force) {
        info = deck.item(index)
        if (selectionChanged || info.kind !== "empty")
            faceMode = info.kind === "image" ? "image" : "face"
        // A title being typed stays unless the label itself changed meanwhile
        // (a dropped action names the key): then the drop wins.
        if (selectionChanged || force || !titleField.activeFocus || info.label !== loadedLabel)
            titleField.text = info.label
        loadedLabel = info.label
        chip.reload(selectionChanged || force)
    }
    function commit() {
        if (!editable)
            return
        if (titleField.activeFocus)
            applyFace(info.icon, info.color)
        chip.commit()
    }
    // The face with `icon` and `color` and the typed title, and `iconImage`
    // (an app's icon; left out: the one the key has). Leaving the title
    // unchanged must not turn a picture into a face.
    function applyFace(icon, color, iconImage) {
        // A command typed and not applied yet goes in first.
        chip.commit()
        const label = titleField.text.trim()
        const image = iconImage === undefined ? info.iconImage : iconImage
        if (!editable || (icon === info.icon && label === info.label && color === info.color
                          && image === info.iconImage))
            return
        deck.setFace(index, icon, label, color, image)
    }
    // The installed app's icon on this key, copied into the set; the
    // built-in icon stays underneath, for when the picture is missing.
    function applyAppIcon(desktopId) {
        const path = appCatalog.exportIcon(desktopId, deck.folderPath)
        if (!path) {
            failed(qsTr("Could not copy that app's icon into the set"))
            return
        }
        applyFace(info.icon, info.color, path)
    }
    // The live screen it shows ("volume", "media", "clock", "system"), or ""
    // for its own face. While live, only its colour and its action apply.
    // A kind the service does not know, or a picture (which wins), shows
    // the face editor, as the pad then shows its own face or the picture.
    readonly property string liveKind: info.live || ""
    readonly property bool isLive: ["volume", "media", "clock", "system"].includes(liveKind) && !info.image
    // What Shows offers.
    readonly property var showsChoices: [
        {kind: "", text: qsTr("Its own picture")},
        {kind: "volume", text: qsTr("Volume")},
        {kind: "media", text: qsTr("Song playing")},
        {kind: "clock", text: qsTr("Clock")},
        {kind: "system", text: qsTr("CPU and memory")}
    ]
    // The live screen the pad draws: none for an unknown kind or under a picture.
    readonly property string shownLive: isLive ? liveKind : ""
    readonly property int showsIndex: Math.max(0, showsChoices.findIndex(c => c.kind === shownLive))
    // A live screen's name inside a sentence.
    function liveName(kind) {
        return kind === "volume" ? qsTr("the volume") : kind === "media" ? qsTr("the song playing")
             : kind === "clock" ? qsTr("the clock") : kind === "system" ? qsTr("CPU and memory") : kind
    }
    function applyLive(kind) {
        // A title typed and not applied yet goes in first.
        commit()
        if (editable && kind !== shownLive)
            deck.setLive(index, kind)
    }
    // The built-in icon the key shows: none while an app's icon is shown.
    readonly property string builtinIcon: info.iconImage ? "" : info.icon
    // The app whose icon the key shows ("icons/<desktop id>.png"), or "".
    readonly property string appIconId: info.iconImage ? info.iconImage.replace(/^icons\//, "").replace(/\.png$/, "") : ""
    function focusFirst() {
        if (isLive)
            shows.forceActiveFocus(Qt.TabFocusReason)
        else if (faceMode === "face")
            titleField.forceActiveFocus()
        else
            chooseButton.forceActiveFocus()
    }
    function focusCommand() {
        if (showAction)
            chip.focusCommand()
    }

    onIndexChanged: reload(true)
    Component.onCompleted: reload(true)
    Connections {
        target: deck
        function onItemChanged(changed) {
            if (changed === inspector.index)
                inspector.reload(false)
        }
    }

    // Two choices side by side; the chosen one sits on a raised pill that
    // slides between them.
    component Segmented: Item {
        id: segmented
        property var labels: []
        property int current: 0
        signal chosen(int choice)
        implicitHeight: inspector.unit * 3
        implicitWidth: buttons.implicitWidth + 4

        Rectangle {
            anchors.fill: parent
            radius: Math.min(4, theme.radius) + 2
            color: Qt.rgba(1, 1, 1, 0.06)
        }
        Rectangle {
            readonly property Item under: buttons.children[segmented.current] || null
            x: 2 + (under ? under.x : 0)
            y: 2
            width: under ? under.width : 0
            height: parent.height - 4
            radius: Math.min(4, theme.radius)
            color: "#3a3a40"
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.06)
            Behavior on x { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
        }
        Row {
            id: buttons
            x: 2
            y: 2
            height: parent.height - 4
            Repeater {
                model: segmented.labels
                AbstractButton {
                    id: segment
                    required property string modelData
                    required property int index
                    text: modelData
                    height: buttons.height
                    leftPadding: inspector.unit * 1.5
                    rightPadding: inspector.unit * 1.5
                    focusPolicy: Qt.TabFocus
                    checkable: false
                    Accessible.role: Accessible.RadioButton
                    Accessible.name: modelData
                    Accessible.checked: segmented.current === index
                    onClicked: segmented.chosen(index)
                    contentItem: Text {
                        text: segment.text
                        color: segmented.current === segment.index ? "#f2f2f5" : segment.hovered ? "#d0d0d6" : "#8e8e93"
                        font.pixelSize: 13
                        font.weight: Font.Medium
                        verticalAlignment: Text.AlignVCenter
                        Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
                    }
                    background: Rectangle {
                        radius: Math.min(4, theme.radius)
                        color: "transparent"
                        border.width: segment.visualFocus ? 1 : 0
                        border.color: theme.accent
                    }
                }
            }
        }
    }

    // A compact drop-down list: what the screen shows. Its list opens above
    // it, as the inspector sits at the window's foot.
    component ShowsPicker: T.ComboBox {
        id: box

        // The list says what it is (when no caption beside it does).
        property bool titled: false
        // As wide as the choice it shows; its list as wide as the longest.
        readonly property real widest: {
            let w = 0
            for (const choice of inspector.showsChoices)
                w = Math.max(w, choiceMetrics.advanceWidth(choice.text))
            return Math.ceil(w)
        }
        FontMetrics {
            id: choiceMetrics
            font.pixelSize: 13
        }

        implicitWidth: Math.ceil(choiceMetrics.advanceWidth(displayText)) + leftPadding + rightPadding
        implicitHeight: inspector.unit * 3
        leftPadding: inspector.unit * 1.5
        rightPadding: inspector.unit * 3.5
        font.pixelSize: 13
        focusPolicy: Qt.TabFocus
        textRole: "text"
        valueRole: "kind"
        Accessible.name: qsTr("Shows")

        delegate: T.ItemDelegate {
            id: entry
            required property var modelData
            required property int index
            objectName: "keyShows-" + (modelData.kind || "own")
            width: ListView.view ? ListView.view.width : implicitWidth
            implicitHeight: inspector.unit * 3.5
            leftPadding: inspector.unit * 1.5
            rightPadding: inspector.unit * 1.5
            highlighted: box.highlightedIndex === index
            hoverEnabled: true
            Accessible.role: Accessible.RadioButton
            Accessible.name: modelData.text
            Accessible.checked: box.currentIndex === index
            contentItem: RowLayout {
                spacing: inspector.unit
                Text {
                    Layout.fillWidth: true
                    text: entry.modelData.text
                    color: "#f2f2f5"
                    font.pixelSize: 13
                    elide: Text.ElideRight
                }
                // The one it shows now.
                Shape {
                    Layout.preferredWidth: 12
                    Layout.preferredHeight: 12
                    visible: box.currentIndex === entry.index
                    preferredRendererType: Shape.CurveRenderer
                    ShapePath {
                        strokeColor: theme.accent
                        strokeWidth: 1.75
                        fillColor: "transparent"
                        capStyle: ShapePath.RoundCap
                        joinStyle: ShapePath.RoundJoin
                        PathPolyline { path: [Qt.point(2, 6.5), Qt.point(5, 9.5), Qt.point(10, 3)] }
                    }
                }
            }
            background: Rectangle {
                radius: Math.min(4, theme.radius)
                color: entry.highlighted || entry.hovered ? Qt.rgba(1, 1, 1, 0.08) : "transparent"
                Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
            }
        }

        indicator: Shape {
            x: box.width - width - inspector.unit
            y: (box.height - height) / 2
            width: inspector.unit * 1.5
            height: inspector.unit * 1.5
            preferredRendererType: Shape.CurveRenderer
            ShapePath {
                strokeColor: box.hovered || box.down ? "#f2f2f5" : "#8e8e93"
                strokeWidth: 1.5
                fillColor: "transparent"
                capStyle: ShapePath.RoundCap
                joinStyle: ShapePath.RoundJoin
                PathPolyline { path: [Qt.point(3, 4.5), Qt.point(6, 7.5), Qt.point(9, 4.5)] }
            }
        }

        contentItem: Text {
            text: box.displayText
            color: box.enabled ? "#f2f2f5" : "#6b6b73"
            font: box.font
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }

        background: Rectangle {
            radius: Math.min(4, theme.radius)
            color: Qt.rgba(1, 1, 1, box.down ? 0.16 : box.hovered ? 0.12 : 0.08)
            border.width: box.visualFocus ? 1 : 0
            border.color: theme.accent
            Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }

        popup: T.Popup {
            objectName: "keyShowsList"
            y: -height - inspector.unit / 2
            // Room for the longest choice and the tick beside it.
            width: Math.max(box.width, box.widest + inspector.unit * 6 + 12)
            implicitHeight: contentItem.implicitHeight + topPadding + bottomPadding
            padding: inspector.unit / 2

            contentItem: Column {
                Text {
                    visible: box.titled
                    width: parent.width
                    height: inspector.unit * 3
                    leftPadding: inspector.unit * 1.5
                    verticalAlignment: Text.AlignVCenter
                    text: qsTr("Shows")
                    color: "#8e8e93"
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    font.capitalization: Font.AllUppercase
                    font.letterSpacing: 0.6
                }
                ListView {
                    width: parent.width
                    implicitHeight: contentHeight
                    height: contentHeight
                    model: box.popup.visible ? box.delegateModel : null
                    currentIndex: box.highlightedIndex
                    boundsBehavior: Flickable.StopAtBounds
                }
            }
            background: Item {
                // A soft shadow lifts it off the inspector under it.
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: -1
                    anchors.topMargin: 1
                    radius: Math.min(4, theme.radius) + 3
                    color: Qt.rgba(0, 0, 0, 0.35)
                }
                Rectangle {
                    anchors.fill: parent
                    color: "#232328"
                    radius: Math.min(4, theme.radius) + 2
                    border.width: 1
                    border.color: "#34343b"
                }
            }
            enter: Transition {
                NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 120; easing.type: Easing.OutCubic }
            }
            exit: Transition {
                NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 90; easing.type: Easing.OutCubic }
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: inspector.unit * 2
        spacing: inspector.unit * 2
        enabled: inspector.editable

        // The face as the pad will show it, and Clear.
        ColumnLayout {
            Layout.alignment: Qt.AlignTop
            Layout.preferredWidth: inspector.unit * 9
            Layout.fillWidth: false
            Layout.fillHeight: true
            spacing: inspector.unit

            Rectangle {
                id: preview
                objectName: "inspectorPreview"
                Layout.preferredWidth: inspector.unit * 9
                Layout.preferredHeight: inspector.unit * 9
                radius: Math.min(theme.radius, 8) + 4
                color: "#0b0b0d"
                border.width: 1
                border.color: Qt.rgba(1, 1, 1, 0.10)

                Image {
                    anchors.fill: parent
                    anchors.margins: 4
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                    mipmap: true
                    sourceSize: Qt.size(128, 128)
                    source: inspector.info.edited || inspector.previewsOnly ? inspector.info.previewUrl
                          : (live.revision, live.serviceRunning ? live.slotUrl(inspector.index) : "")
                }
                // Edited, not saved yet.
                Rectangle {
                    visible: inspector.info.edited
                    width: 12
                    height: 12
                    radius: 6
                    x: parent.width - 8
                    y: -4
                    color: "#ff9f0a"
                    border.width: 2
                    border.color: "#1b1b1e"
                }
            }
            Text {
                Layout.fillWidth: true
                text: inspector.name
                color: "#f2f2f5"
                font.pixelSize: 13
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            InspectorButton {
                objectName: "clearItem"
                unit: inspector.unit
                flat: true
                leftPadding: 0
                rightPadding: inspector.unit
                text: inspector.showAction ? qsTr("Clear key") : qsTr("Clear")
                enabled: inspector.info.kind !== "empty" || inspector.showAction && inspector.info.action !== "none"
                onClicked: deck.clearItem(inspector.index)
            }
        }

        // What it shows, and its face: icon and label, or picture.
        ColumnLayout {
            id: faceColumn
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumWidth: inspector.unit * 36
            spacing: inspector.unit

            // What it shows, then how its own face is made. Where that is
            // too wide (long words, a small window) the caption gives way and
            // titles the list instead.
            RowLayout {
                id: showsRow
                Layout.fillWidth: true
                spacing: inspector.unit
                // Measured against the room the column is given, not this
                // row's own width, which grows with what it holds.
                readonly property bool captionFits: faceColumn.width >= showsCaption.implicitWidth + spacing + shows.implicitWidth
                                                    + (faceSwitch.visible ? spacing * 2 + faceSwitch.implicitWidth : 0)

                Text {
                    id: showsCaption
                    objectName: "keyShowsCaption"
                    visible: showsRow.captionFits
                    text: qsTr("Shows")
                    color: "#8e8e93"
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    font.capitalization: Font.AllUppercase
                    font.letterSpacing: 0.6
                }
                ShowsPicker {
                    id: shows
                    objectName: "keyShows"
                    model: inspector.showsChoices
                    titled: !showsRow.captionFits
                    // An older pad service draws no live screens.
                    enabled: deck.liveScreens
                    currentIndex: inspector.showsIndex
                    onActivated: (choice) => {
                        inspector.applyLive(inspector.showsChoices[choice].kind)
                        currentIndex = Qt.binding(() => inspector.showsIndex)
                    }
                }
                // A live screen has no face of its own to make.
                Segmented {
                    id: faceSwitch
                    objectName: "faceSwitch"
                    Layout.leftMargin: showsRow.captionFits ? inspector.unit : 0
                    visible: !inspector.isLive
                    enabled: !inspector.isLive
                    labels: [qsTr("Icon & label"), qsTr("Picture")]
                    current: inspector.faceMode === "image" ? 1 : 0
                    onChosen: (choice) => inspector.faceMode = choice === 1 ? "image" : "face"
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                RowLayout {
                    anchors.fill: parent
                    visible: inspector.faceMode === "face"
                    spacing: inspector.unit * 2

                    // While live the service draws the face: the icons give way
                    // to a word on what it shows.
                    Item {
                        visible: inspector.isLive
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.minimumWidth: inspector.unit * 12

                        Rectangle {
                            anchors.fill: parent
                            radius: Math.min(4, theme.radius) + 2
                            color: Qt.rgba(1, 1, 1, 0.03)
                            border.width: 1
                            border.color: Qt.rgba(1, 1, 1, 0.06)
                        }
                        Text {
                            objectName: "keyLiveNote"
                            anchors.centerIn: parent
                            width: parent.width - inspector.unit * 2
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            text: qsTr("This screen shows %1 live.").arg(inspector.liveName(inspector.liveKind))
                            color: "#c7c7cc"
                            font.pixelSize: 13
                        }
                    }
                    IconGrid {
                        id: iconGrid
                        visible: !inspector.isLive
                        enabled: !inspector.isLive
                        unit: inspector.unit
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.minimumWidth: inspector.unit * 12
                        current: inspector.builtinIcon
                        tint: inspector.info.color
                        // A built-in icon replaces an app's icon.
                        onPicked: (name, toggle) => inspector.applyFace(
                                      toggle && name === inspector.builtinIcon ? "" : name, inspector.info.color, "")
                    }
                    ColumnLayout {
                        Layout.alignment: Qt.AlignTop
                        Layout.preferredWidth: swatches.implicitWidth
                        Layout.fillWidth: false
                        spacing: inspector.unit
                        InspectorField {
                            id: titleField
                            objectName: "titleField"
                            unit: inspector.unit
                            Layout.fillWidth: true
                            enabled: !inspector.isLive
                            opacity: enabled ? 1 : 0.4
                            placeholderText: qsTr("Title")
                            onEditingFinished: inspector.applyFace(inspector.info.icon, inspector.info.color)
                        }
                        ColorSwatches {
                            id: swatches
                            unit: inspector.unit
                            current: inspector.info.color
                            onPicked: (name) => inspector.applyFace(inspector.info.icon, name)
                        }
                        // An installed app's own icon instead of a built-in one;
                        // the one the key shows sits in the button.
                        InspectorButton {
                            id: appIconsButton
                            objectName: "appIconsButton"
                            unit: inspector.unit
                            leftPadding: inspector.info.iconImageUrl ? inspector.unit * 4 : inspector.unit * 1.5
                            text: qsTr("App icons")
                            enabled: !inspector.isLive && deck.liveScreens
                            opacity: enabled ? 1 : 0.4
                            onClicked: appIcons.opened ? appIcons.close() : appIcons.open()

                            Image {
                                x: inspector.unit
                                anchors.verticalCenter: parent.verticalCenter
                                width: inspector.unit * 2
                                height: width
                                visible: !!inspector.info.iconImageUrl
                                source: inspector.info.iconImageUrl
                                sourceSize: Qt.size(32, 32)
                                // A new export under the same name is read again.
                                cache: false
                                smooth: true
                                mipmap: true
                            }

                            AppIconPopup {
                                id: appIcons
                                unit: inspector.unit
                                // Above the button: the inspector sits at the window's foot.
                                y: -height - inspector.unit / 2
                                current: inspector.appIconId
                                onPicked: (desktopId) => inspector.applyAppIcon(desktopId)
                            }
                        }
                    }
                }

                // A picture: the drop zone, with Choose… in it.
                Rectangle {
                    id: dropZone
                    objectName: "pictureDropZone"
                    anchors.fill: parent
                    visible: inspector.faceMode === "image"
                    radius: Math.min(4, theme.radius) + 2
                    color: pictureDrop.containsDrag ? Qt.alpha(theme.accent, 0.12) : Qt.rgba(1, 1, 1, 0.03)
                    border.width: 1
                    border.color: pictureDrop.containsDrag ? theme.accent : Qt.rgba(1, 1, 1, 0.14)
                    Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }

                    Column {
                        anchors.centerIn: parent
                        width: parent.width - inspector.unit * 4
                        spacing: inspector.unit

                        Row {
                            anchors.horizontalCenter: parent.horizontalCenter
                            spacing: inspector.unit
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Drop a picture here, or")
                                color: "#c7c7cc"
                                font.pixelSize: 13
                            }
                            InspectorButton {
                                id: chooseButton
                                objectName: "choosePicture"
                                unit: inspector.unit
                                primary: true
                                text: qsTr("Choose…")
                                onClicked: inspector.chooseImage(inspector.index)
                            }
                        }
                        Text {
                            width: parent.width
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                            text: qsTr("Ctrl+O chooses one too. You pick the square to keep.")
                            color: "#8e8e93"
                            font.pixelSize: 11
                        }
                    }

                    DropArea {
                        id: pictureDrop
                        anchors.fill: parent
                        keys: ["text/uri-list"]
                        function path(drag) {
                            return drag.hasUrls && drag.urls.length > 0 ? images.localPicturePath(drag.urls[0]) : ""
                        }
                        onEntered: (drag) => drag.accepted = inspector.editable && path(drag) !== ""
                        onDropped: (drop) => {
                            const file = path(drop)
                            if (!file)
                                return
                            drop.accept(Qt.CopyAction)
                            inspector.pictureDropped(inspector.index, file)
                        }
                    }
                }
            }
        }

        // What a press does.
        ColumnLayout {
            visible: inspector.showAction
            Layout.alignment: Qt.AlignTop
            // Narrower in a small window, so the icons keep some room.
            Layout.preferredWidth: Math.max(inspector.unit * 22, Math.min(inspector.unit * 30, inspector.width * 0.26))
            Layout.fillWidth: false
            spacing: inspector.unit

            Text {
                Layout.preferredHeight: inspector.unit * 3
                verticalAlignment: Text.AlignVCenter
                text: qsTr("When pressed")
                color: "#8e8e93"
                font.pixelSize: 11
                font.weight: Font.DemiBold
                font.capitalization: Font.AllUppercase
                font.letterSpacing: 0.6
            }
            ActionChip {
                id: chip
                unit: inspector.unit
                Layout.fillWidth: true
                index: inspector.showAction ? inspector.index : -1
                onChangeRequested: inspector.changeRequested()
            }
        }

        // A strip cell: back to its control.
        InspectorButton {
            visible: !inspector.showAction
            Layout.alignment: Qt.AlignTop
            unit: inspector.unit
            text: qsTr("Done")
            onClicked: inspector.done()
        }
    }

    // An older pad service drops live screens and app icons: a footnote in
    // the margin under the editors, from the face column to the right edge.
    Text {
        objectName: "liveScreensNote"
        visible: !deck.liveScreens
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.leftMargin: inspector.unit * 13
        anchors.rightMargin: inspector.unit * 2
        anchors.bottomMargin: 1
        elide: Text.ElideRight
        text: qsTr("Update the pad service to use live screens and app icons.")
        color: "#8e8e93"
        font.pixelSize: 11
    }
}
