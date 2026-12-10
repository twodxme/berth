import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "greys.js" as Greys

// Edits one screen, left to right: a large preview of its face; what it
// shows (its own face, or a live screen the service draws) and its face, as
// an icon, title and colour, as a picture, or as an animation where the
// service plays them; and, for a key, what a press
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
    signal chooseAnimation(int index)
    signal animationDropped(int index, string path)
    // Change… on the action: the library takes the keyboard.
    signal changeRequested()
    // Change… on the hold: the library fills the hold.
    signal holdChangeRequested()
    // Done, in a strip cell's editor.
    signal done()
    // Something the user should hear about, for the window's error banner.
    signal failed(string message)
    // Clear key: the window asks first when the key opens a folder.
    signal clearRequested(int index)

    readonly property bool editable: deck.folder !== ""
    property var info: deck.item(index)
    // "face" (icon and label), "image" (a picture) or "animation" (a GIF,
    // WebP, APNG or video the pad plays; where the service lists "animation").
    property string faceMode: "face"
    readonly property bool animationOffered: deck.features.indexOf("animation") >= 0
    readonly property var faceModes: animationOffered ? ["face", "image", "animation"] : ["face", "image"]

    // Text typed and not applied yet; it applies when the field is left, or
    // through commit().
    readonly property bool uncommitted: editable && (titleField.activeFocus && titleField.text.trim() !== info.label
                                                     || isTimer && minutesField.activeFocus
                                                        && minutesField.text !== String(timerMinutes)
                                                     || isAgent && slotField.activeFocus
                                                        && slotField.text !== String(info.agentSlot)
                                                     || chip.uncommitted || holdChip.uncommitted)

    // The title the field last loaded. Another item, or `force` (revert),
    // always puts the saved one back.
    property string loadedLabel: ""
    function reload(selectionChanged, force) {
        info = deck.item(index)
        if (selectionChanged || info.kind !== "empty")
            faceMode = info.kind === "image" || info.kind === "animation" ? info.kind : "face"
        // A title being typed stays unless the label itself changed meanwhile
        // (a dropped action names the key): then the drop wins.
        if (selectionChanged || force || !titleField.activeFocus || info.label !== loadedLabel)
            titleField.text = info.label
        loadedLabel = info.label
        if (selectionChanged || force || !minutesField.activeFocus)
            minutesField.text = String(timerMinutes)
        if (selectionChanged || force || !slotField.activeFocus)
            slotField.text = info.agentSlot ? String(info.agentSlot) : ""
        chip.reload(selectionChanged || force)
        holdChip.reload(selectionChanged || force)
    }
    function commit() {
        if (!editable)
            return
        if (titleField.activeFocus)
            applyFace(info.icon, info.color)
        if (minutesField.activeFocus)
            applyMinutes()
        if (slotField.activeFocus)
            applySlot()
        chip.commit()
        holdChip.commit()
    }
    // A timer's length in whole minutes, as the Minutes field shows it
    // (a length set by hand in seconds is rounded; a hint shows it exactly).
    readonly property int timerMinutes: Math.round((info.timerSeconds || 0) / 60)
    // The minutes typed (digits only, 1 to 1440) become the length; anything
    // else puts the length it has back in the field. Typing the rounded
    // minutes of an inexact length writes them.
    function applyMinutes() {
        const text = minutesField.text
        const minutes = /^[0-9]{1,4}$/.test(text) ? parseInt(text, 10) : 0
        if (editable && isTimer && minutes >= 1 && minutes <= 1440 && minutes * 60 !== info.timerSeconds)
            deck.setTimerSeconds(index, minutes * 60)
        minutesField.text = String(timerMinutes)
    }
    // The agent number typed (digits only) becomes the slot the screen
    // follows; the model keeps it within 1 to 15. Anything else puts the slot
    // it has back in the field.
    function applySlot() {
        const text = slotField.text
        if (editable && isAgent && /^[0-9]{1,2}$/.test(text))
            deck.setAgentSlot(index, parseInt(text, 10))
        slotField.text = info.agentSlot ? String(info.agentSlot) : ""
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
        const path = appCatalog.exportIcon(desktopId, deck.setPath)
        if (!path) {
            failed(qsTr("Could not copy that app's icon into the set"))
            return
        }
        applyFace(info.icon, info.color, path)
    }
    // The live screen it shows ("volume", "media", "clock", "system", and
    // "timer", "agent", "agents" or "agent_warnings" where the service lists
    // them), or "" for its own face. While live, only its colour and its action apply (a timer has no
    // action: a tap starts it). A kind the service does not draw there, or a
    // picture (which wins), shows the face editor, as the pad then shows its
    // own face or the picture. A strip screen cannot be pressed: no timer.
    readonly property string liveKind: info.live || ""
    readonly property bool timerOffered: deck.liveScreens && deck.features.indexOf("timer") >= 0
                                         && index >= 0 && index < deck.gridCount
    readonly property bool agentsOffered: deck.liveScreens && deck.features.indexOf("agents") >= 0
    // One agent per screen, a key or a strip screen: the service lists "agent-slots".
    readonly property bool agentOffered: deck.liveScreens && deck.features.indexOf("agent-slots") >= 0
    // The agents' warnings, a key or a strip screen: the service lists "agent-warnings".
    readonly property bool warningsOffered: deck.liveScreens && deck.features.indexOf("agent-warnings") >= 0
    readonly property bool isLive: !info.image && info.kind !== "animation" && (["volume", "media", "clock", "system"].includes(liveKind)
                                                   || liveKind === "timer" && timerOffered
                                                   || liveKind === "agents" && agentsOffered
                                                   || liveKind === "agent" && agentOffered
                                                   || liveKind === "agent_warnings" && warningsOffered)
    readonly property bool isTimer: isLive && liveKind === "timer"
    readonly property bool isAgent: isLive && liveKind === "agent"
    // What Shows offers.
    readonly property var showsChoices: [
        {kind: "", text: qsTr("Its own picture")},
        {kind: "volume", text: qsTr("Volume")},
        {kind: "media", text: qsTr("Song playing")},
        {kind: "clock", text: qsTr("Clock")},
        {kind: "system", text: qsTr("CPU and memory")}
    ].concat(timerOffered ? [{kind: "timer", text: qsTr("Timer")}] : [],
             agentOffered ? [{kind: "agent", text: qsTr("One agent")}] : [],
             agentsOffered ? [{kind: "agents", text: qsTr("Agents")}] : [],
             warningsOffered ? [{kind: "agent_warnings", text: qsTr("Warnings")}] : [])
    // The live screen the pad draws: none for an unknown kind or under a picture.
    readonly property string shownLive: isLive ? liveKind : ""
    readonly property int showsIndex: Math.max(0, showsChoices.findIndex(c => c.kind === shownLive))
    // A live screen's name inside a sentence.
    function liveName(kind) {
        return kind === "volume" ? qsTr("the volume") : kind === "media" ? qsTr("the song playing")
             : kind === "clock" ? qsTr("the clock") : kind === "system" ? qsTr("CPU and memory")
             : kind === "timer" ? qsTr("a timer") : kind === "agents" ? qsTr("your agents")
             : kind === "agent" ? qsTr("one agent")
             : kind === "agent_warnings" ? qsTr("your agents' warnings") : kind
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
        else if (faceMode === "animation" && animationOffered)
            chooseAnimationButton.forceActiveFocus()
        else
            chooseButton.forceActiveFocus()
    }
    function focusCommand() {
        if (showAction)
            chip.focusCommand()
    }
    function focusHoldCommand() {
        if (holdOffered)
            holdChip.focusCommand()
    }
    // When held: on a key a service with the feature lists, but not on a
    // timer (it resets itself) or a strip cell. The chips shrink to a line
    // each to make room.
    // The hold chip, not the press chip, was the one last used.
    property bool targetHold: false
    readonly property bool holdOffered: showAction && !isTimer && deck.features.indexOf("hold") >= 0
                                        && index >= 0 && index < deck.gridCount

    onIndexChanged: {
        targetHold = false
        reload(true)
    }
    Component.onCompleted: reload(true)
    Connections {
        target: deck
        function onItemChanged(changed) {
            if (changed === inspector.index)
                inspector.reload(false)
        }
        // What the key shows can change with what the service plays.
        function onFeaturesChanged() { inspector.reload(false) }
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
            color: Greys.shade3a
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
                        color: segmented.current === segment.index ? Greys.text : segment.hovered ? Greys.textBody : Greys.textHint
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
                color: Greys.shade0b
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
                    radius: width / 2
                    x: parent.width - 8
                    y: -4
                    color: "#ff9f0a"
                    border.width: 2
                    border.color: Greys.shade1b
                }
            }
            Text {
                Layout.fillWidth: true
                text: inspector.name
                color: Greys.text
                font.pixelSize: 13
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            InspectorButton {
                objectName: "clearItem"
                unit: inspector.unit
                text: inspector.showAction ? qsTr("Clear key") : qsTr("Clear")
                enabled: inspector.info.kind !== "empty" || inspector.showAction && inspector.info.action !== "none"
                onClicked: inspector.clearRequested(inspector.index)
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
                // The full face choices fit beside Shows (with no caption).
                readonly property bool labelsFit: faceColumn.width >= shows.implicitWidth + spacing
                                                  + faceSwitchMeasure.implicitWidth
                readonly property bool captionFits: faceColumn.width >= showsCaption.implicitWidth + spacing + shows.implicitWidth
                                                    + (faceSwitch.visible ? spacing * 2 + faceSwitch.implicitWidth : 0)

                Text {
                    id: showsCaption
                    objectName: "keyShowsCaption"
                    visible: showsRow.captionFits
                    text: qsTr("Shows")
                    color: Greys.textHint
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    font.capitalization: Font.AllUppercase
                    font.letterSpacing: 0.6
                }
                ChoicePicker {
                    id: shows
                    objectName: "keyShows"
                    unit: inspector.unit
                    title: qsTr("Shows")
                    choices: inspector.showsChoices
                    titled: !showsRow.captionFits
                    // An older pad service draws no live screens.
                    enabled: deck.liveScreens
                    currentIndex: inspector.showsIndex
                    onActivated: (choice) => {
                        inspector.applyLive(inspector.showsChoices[choice].kind)
                        currentIndex = Qt.binding(() => inspector.showsIndex)
                    }
                }
                // The face choices at full length, measured only: where
                // they do not fit beside Shows, shorter words stand in.
                Segmented {
                    id: faceSwitchMeasure
                    visible: false
                    labels: [qsTr("Icon & label"), qsTr("Picture")].concat(inspector.animationOffered ? [qsTr("Animation")] : [])
                }
                // A live screen has no face of its own to make.
                Segmented {
                    id: faceSwitch
                    objectName: "faceSwitch"
                    Layout.leftMargin: showsRow.captionFits ? inspector.unit : 0
                    visible: !inspector.isLive
                    enabled: !inspector.isLive
                    labels: showsRow.labelsFit ? faceSwitchMeasure.labels
                          : [qsTr("Icon"), qsTr("Picture")].concat(inspector.animationOffered ? [qsTr("Animation")] : [])
                    current: Math.max(0, inspector.faceModes.indexOf(inspector.faceMode))
                    onChosen: (choice) => inspector.faceMode = inspector.faceModes[choice]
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
                        ColumnLayout {
                            anchors.centerIn: parent
                            width: parent.width - inspector.unit * 2
                            spacing: inspector.unit
                            Text {
                                objectName: "keyLiveNote"
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignHCenter
                                wrapMode: Text.Wrap
                                text: qsTr("This screen shows %1 live.").arg(inspector.liveName(inspector.liveKind))
                                color: Greys.textSecondary
                                font.pixelSize: 13
                            }
                            // An agent screen: which agent it follows (slots fill
                            // most urgent first).
                            ColumnLayout {
                                objectName: "keyAgent"
                                visible: inspector.isAgent
                                Layout.fillWidth: true
                                spacing: inspector.unit / 2
                                Text {
                                    objectName: "keyAgentCaption"
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignHCenter
                                    elide: Text.ElideRight
                                    text: qsTr("Agent number")
                                    color: Greys.textHint
                                    font.pixelSize: 11
                                    font.weight: Font.DemiBold
                                    font.capitalization: Font.AllUppercase
                                    font.letterSpacing: 0.6
                                }
                                InspectorField {
                                    id: slotField
                                    objectName: "keyAgentSlot"
                                    unit: inspector.unit
                                    Layout.alignment: Qt.AlignHCenter
                                    implicitWidth: inspector.unit * 7
                                    horizontalAlignment: TextInput.AlignRight
                                    inputMethodHints: Qt.ImhDigitsOnly
                                    validator: RegularExpressionValidator { regularExpression: /[0-9]{1,2}/ }
                                    placeholderText: qsTr("1–15")
                                    Accessible.name: qsTr("Agent number")
                                    // Enter, or leaving the field (empty text included,
                                    // which never finishes editing), applies or puts the
                                    // slot back.
                                    onAccepted: inspector.applySlot()
                                    onActiveFocusChanged: if (!activeFocus) inspector.applySlot()
                                    function enter(event) {
                                        if (!acceptableInput)
                                            inspector.applySlot()
                                        event.accepted = false
                                    }
                                    Keys.onReturnPressed: (event) => enter(event)
                                    Keys.onEnterPressed: (event) => enter(event)
                                }
                            }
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
                             || inspector.faceMode === "animation" && !inspector.animationOffered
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
                                color: Greys.textSecondary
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
                            color: Greys.textHint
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

                // An animation: a moving preview, the drop zone and Choose….
                Rectangle {
                    id: animationZone
                    objectName: "animationDropZone"
                    anchors.fill: parent
                    visible: inspector.faceMode === "animation" && inspector.animationOffered
                    radius: Math.min(4, theme.radius) + 2
                    color: animationDrop.containsDrag ? Qt.alpha(theme.accent, 0.12) : Qt.rgba(1, 1, 1, 0.03)
                    border.width: 1
                    border.color: animationDrop.containsDrag ? theme.accent : Qt.rgba(1, 1, 1, 0.14)
                    Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }

                    RowLayout {
                        anchors.fill: parent
                        anchors.margins: inspector.unit
                        spacing: inspector.unit * 2

                        // The animation as it moves: a picture through
                        // AnimatedImage, a video muted and looping. What
                        // cannot play here shows its first frame, as the
                        // service draws it.
                        Rectangle {
                            id: animationPreview
                            objectName: "animationPreview"
                            visible: inspector.info.animationUrl !== ""
                            Layout.alignment: Qt.AlignVCenter
                            Layout.preferredWidth: Math.min(inspector.unit * 10, animationZone.height - inspector.unit * 2)
                            Layout.preferredHeight: Layout.preferredWidth
                            radius: Math.min(theme.radius, 8) + 2
                            color: Greys.shade0b
                            clip: true
                            readonly property bool video: animations.isVideo(inspector.info.animation)
                            readonly property bool playing: inspector.visible && animationZone.visible
                            // The moving one failed (or was never asked for).
                            readonly property bool still: !playing
                                                          || (video ? videoLoader.status === Loader.Error
                                                                      || videoLoader.item !== null && videoLoader.item.failed
                                                                    : moving.status === AnimatedImage.Error)

                            AnimatedImage {
                                id: moving
                                objectName: "animationMoving"
                                anchors.fill: parent
                                visible: !animationPreview.video && !animationPreview.still
                                source: !animationPreview.video && animationPreview.playing ? inspector.info.animationUrl : ""
                                fillMode: Image.PreserveAspectCrop
                                playing: animationPreview.playing
                                cache: false
                                // A big GIF decodes off the window's thread.
                                asynchronous: true
                                smooth: true
                            }
                            // QtMultimedia may be missing: loaded on demand.
                            Loader {
                                id: videoLoader
                                objectName: "animationVideo"
                                anchors.fill: parent
                                active: animationPreview.video && animationPreview.playing
                                visible: !animationPreview.still
                                source: "AnimationVideo.qml"
                                onLoaded: item.source = Qt.binding(() => inspector.info.animationUrl)
                            }
                            Image {
                                objectName: "animationStill"
                                anchors.fill: parent
                                visible: animationPreview.still
                                fillMode: Image.PreserveAspectFit
                                sourceSize: Qt.size(128, 128)
                                smooth: true
                                // Its own copy: the preview above shows the same
                                // file with other texture settings.
                                cache: false
                                source: animationPreview.still ? inspector.info.previewUrl : ""
                            }
                        }

                        Column {
                            Layout.fillWidth: true
                            Layout.alignment: Qt.AlignVCenter
                            spacing: inspector.unit

                            Flow {
                                width: parent.width
                                spacing: inspector.unit
                                Text {
                                    height: chooseAnimationButton.height
                                    verticalAlignment: Text.AlignVCenter
                                    text: qsTr("Drop an animation here, or")
                                    color: Greys.textSecondary
                                    font.pixelSize: 13
                                }
                                InspectorButton {
                                    id: chooseAnimationButton
                                    objectName: "chooseAnimation"
                                    unit: inspector.unit
                                    primary: true
                                    text: qsTr("Choose animation…")
                                    // One copy at a time.
                                    enabled: !animations.busy
                                    onClicked: inspector.chooseAnimation(inspector.index)
                                }
                            }
                            // A chosen file is being copied into the set.
                            Text {
                                objectName: "animationCopying"
                                visible: animations.busy
                                width: parent.width
                                elide: Text.ElideRight
                                text: qsTr("Copying…")
                                color: Greys.textSecondary
                                font.pixelSize: 11
                            }
                            Text {
                                objectName: "animationHint"
                                width: parent.width
                                wrapMode: Text.Wrap
                                text: qsTr("A GIF, WebP, APNG or video up to 64 MiB. It is copied into the set; your file stays as it is.")
                                color: Greys.textHint
                                font.pixelSize: 11
                            }
                        }
                    }

                    DropArea {
                        id: animationDrop
                        anchors.fill: parent
                        keys: ["text/uri-list"]
                        function path(drag) {
                            return drag.hasUrls && drag.urls.length > 0 ? animations.localAnimationPath(drag.urls[0]) : ""
                        }
                        // Not while a copy runs, as Choose animation….
                        onEntered: (drag) => drag.accepted = inspector.editable && !animations.busy && path(drag) !== ""
                        onDropped: (drop) => {
                            const file = path(drop)
                            if (!file || animations.busy)
                                return
                            drop.accept(Qt.CopyAction)
                            inspector.animationDropped(inspector.index, file)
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
                text: inspector.isTimer ? qsTr("Timer") : qsTr("When pressed")
                color: Greys.textHint
                font.pixelSize: 11
                font.weight: Font.DemiBold
                font.capitalization: Font.AllUppercase
                font.letterSpacing: 0.6
            }
            // A timer key runs no action: a tap starts or pauses it.
            RowLayout {
                visible: inspector.isTimer
                spacing: inspector.unit
                InspectorField {
                    id: minutesField
                    objectName: "timerMinutes"
                    unit: inspector.unit
                    implicitWidth: inspector.unit * 8
                    horizontalAlignment: TextInput.AlignRight
                    inputMethodHints: Qt.ImhDigitsOnly
                    // Digits only: no group separators ("1.000") to misread.
                    validator: RegularExpressionValidator { regularExpression: /[0-9]{1,4}/ }
                    placeholderText: qsTr("Minutes")
                    // Enter, or leaving the field (empty text included, which
                    // never finishes editing), applies or puts the length back.
                    onAccepted: inspector.applyMinutes()
                    onActiveFocusChanged: if (!activeFocus) inspector.applyMinutes()
                    function enter(event) {
                        if (!acceptableInput)
                            inspector.applyMinutes()
                        event.accepted = false
                    }
                    Keys.onReturnPressed: (event) => enter(event)
                    Keys.onEnterPressed: (event) => enter(event)
                }
                Text {
                    text: qsTr("Minutes")
                    color: Greys.textSecondary
                    font.pixelSize: 13
                }
            }
            // A length set by hand that is no whole number of minutes.
            Text {
                objectName: "timerExact"
                visible: inspector.isTimer && inspector.info.timerSeconds % 60 !== 0
                Layout.fillWidth: true
                elide: Text.ElideRight
                text: qsTr("Now %1 s").arg(inspector.info.timerSeconds)
                color: Greys.textSecondary
                font.pixelSize: 11
            }
            Text {
                objectName: "timerNote"
                visible: inspector.isTimer
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: qsTr("Tap starts or pauses it; holding resets it.")
                color: Greys.textHint
                font.pixelSize: 11
            }
            ActionChip {
                id: chip
                visible: !inspector.isTimer
                compact: inspector.holdOffered
                showIcon: !inspector.holdOffered
                unit: inspector.unit
                Layout.fillWidth: true
                index: inspector.showAction ? inspector.index : -1
                onActiveFocusChanged: if (activeFocus) inspector.targetHold = false
                onChangeRequested: inspector.changeRequested()
            }
            // A folder key: edit the keys inside it.
            InspectorButton {
                objectName: "openFolder"
                unit: inspector.unit
                Layout.maximumWidth: parent.width
                visible: inspector.showAction && !inspector.isTimer && inspector.info.action === "folder"
                         && deck.features.indexOf("folders") >= 0 && deck.folderOf(inspector.index) !== ""
                text: qsTr("Open folder")
                onClicked: deck.openFolder(inspector.index)
            }
            // What it does when held down.
            ColumnLayout {
                objectName: "keyHold"
                visible: inspector.holdOffered
                Layout.fillWidth: true
                spacing: inspector.unit
                Text {
                    objectName: "keyHoldCaption"
                    Layout.preferredHeight: inspector.unit * 3
                    verticalAlignment: Text.AlignVCenter
                    text: qsTr("When held")
                    color: Greys.textHint
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    font.capitalization: Font.AllUppercase
                    font.letterSpacing: 0.6
                }
                ActionChip {
                    id: holdChip
                    hold: true
                    compact: true
                    // Short on room: the title gets the icon's.
                    showIcon: false
                    unit: inspector.unit
                    Layout.fillWidth: true
                    index: inspector.holdOffered ? inspector.index : -1
                    onActiveFocusChanged: if (activeFocus) inspector.targetHold = true
                    onChangeRequested: inspector.holdChangeRequested()
                }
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
        color: Greys.textHint
        font.pixelSize: 11
    }
}
