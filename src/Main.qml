import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Effects
import QtQuick.Layouts
import QtQuick.Shapes
import "greys.js" as Greys

ApplicationWindow {
    id: win
    width: 1080
    height: 860
    minimumWidth: 900
    minimumHeight: 640
    visible: true
    title: deck.name ? qsTr("Berth: %1").arg(deck.name) : "Berth"
    color: Greys.window

    Material.theme: Material.Dark
    Material.accent: theme.accent
    Material.roundedScale: theme.radius
    // The type scale's body size, for every control that sets none.
    font.pixelSize: 13

    // The one grid unit every size is a multiple of.
    readonly property int unit: 8

    // The newest thing that went wrong in the window's own work (saving,
    // sets, pictures). It stays until dismissed or replaced.
    property string problem: ""
    // Say what went wrong, unless it is about the pad program as a whole
    // (not installed, too old): the canvas says that instead.
    // Once sets have been listed, though, a call that cannot start (the
    // program being replaced by an update) is just that call's failure.
    function report(message) {
        if (!statusHelper.isServiceProblem(message) || sets.loaded && !serviceBlocked)
            problem = message
    }
    // No pad program, or one too old: nothing can be edited.
    readonly property bool serviceBlocked: sets.serviceMissing || sets.serviceTooOld

    // Bumped whenever the set list arrives, so bindings that ask the list
    // through a method re-read it.
    property int listRevision: 0
    // The set on the pad right now, which an app rule may have chosen.
    readonly property string padFolder: (listRevision, live.setFolder || sets.liveFolder())
    // The live set: the one picked by hand (Space and Make live change it). While
    // an app is in front the pad shows that app's set instead, and the pick
    // comes back when the app leaves the front.
    readonly property string liveFolder: live.pickedFolder || padFolder

    // An action waiting on the unsaved-edits question, and whether it now
    // waits for a save to reach the disk.
    property var pendingAction: null
    property bool continueAfterSave: false
    property bool allowClose: false

    // The screen a requested picture is for.
    property int pickTarget: -1

    // The set menu, which lives in the toolbar.
    readonly property alias setMenu: toolbar.setMenu

    // A menu that is open counts too: its keys are its own.
    readonly property bool dialogOpen: confirm.visible || folderConfirm.visible || crop.visible || overlay.visible
                                       || rules.visible || about.visible || aboutBerth.visible || conflict.visible || revertConfirm.visible
                                       || setMenu.dialogOpen || setMenu.popupOpen || inPopup(activeFocusItem)

    function inPopup(item) {
        for (let it = item; it; it = it.parent)
            if (it === Overlay.overlay)
                return true
        return false
    }
    // Pad keys work unless a dialog is up or the keyboard is in a panel.
    // Off too while there is no pad program to edit for (serviceBlocked).
    readonly property bool padKeys: !dialogOpen && !serviceBlocked
                                    && !within(activeFocusItem, [inspector, toolbar, actionLibrary])
    // Shortcuts that edit, save or go live: off in dialogs and while blocked.
    readonly property bool editKeys: !dialogOpen && !serviceBlocked

    function within(item, containers) {
        for (let it = item; it; it = it.parent)
            if (containers.indexOf(it) >= 0)
                return true
        return false
    }

    function isScreen(index) { return index >= 0 && index < deck.gridCount + deck.stripCount }
    // The pad itself is selected: its settings, nothing to clear or picture.
    readonly property bool padSelected: deck.selected === deck.padIndex

    // Edits waiting anywhere: in the set, or typed in a field and not applied.
    readonly property bool unsaved: deck.dirty || inspector.uncommitted

    // Runs `action` now, or first asks what to do with the unsaved edits.
    function guard(title, action) {
        inspector.commit()
        if (!deck.dirty) {
            action()
            return
        }
        pendingAction = action
        continueAfterSave = false
        confirm.title = title
        confirm.open()
    }

    function runPending() {
        const action = pendingAction
        pendingAction = null
        continueAfterSave = false
        if (action)
            action()
    }

    function chooseImage(index) {
        if (!isScreen(index) || !deck.folder)
            return
        deck.selected = index
        pickTarget = index
        picker.openImage()
    }

    function chooseAnimation(index) {
        if (!isScreen(index) || !deck.folder)
            return
        deck.selected = index
        pickTarget = index
        picker.openAnimation()
    }

    // The animation is copied into the set in the background (the user's
    // file stays as it is); once there the key plays it (see the
    // Connections on animations).
    function takeAnimation(index, path) {
        // One copy at a time, chosen or dropped.
        if (!isScreen(index) || !deck.folder || animations.busy)
            return
        deck.selected = index
        animations.start(path, deck.setPath, index, deck.editPlace())
    }

    function cropPicture(index, path) {
        if (!isScreen(index) || !deck.folder)
            return
        deck.selected = index
        const size = images.imageSize(path)
        if (!(size.width > 0 && size.height > 0)) {
            // Let the importer say why it cannot read the file; it writes nothing.
            images["import"](path, Qt.rect(0, 0, 0, 0), deck.setPath)
            problem = images.lastError || qsTr("Cannot read that file as a picture.")
            return
        }
        crop.openFor(path, index)
    }

    function openSet(folder) {
        if (!folder || folder === deck.folder)
            return
        guard(qsTr("Save your edits before switching sets?"), () => deck.load(folder))
    }

    function makeLive() {
        if (!deck.folder)
            return
        const folder = deck.folder
        guard(qsTr("Save your edits before making this set live?"), () => sets.activate(folder))
    }

    function requestQuit() {
        guard(qsTr("Save your edits before quitting?"), () => {
            allowClose = true
            win.close()
        })
    }

    function save() {
        inspector.commit()
        deck.save()
    }

    // One undo step: text typed and not applied goes in first, so Ctrl+Z
    // brings it back with the rest. The edit fields are put back too.
    function revert() {
        inspector.commit()
        deck.revert()
        inspector.reload(false, true)
    }

    // The pad program turned up (installed while the window was open): list
    // the icons again, which failed without it.
    onServiceBlockedChanged: if (!serviceBlocked) icons.load()

    // The library's icon previews (listed, and rendered once into the
    // cache) and the installed apps.
    Component.onCompleted: {
        icons.load()
        appCatalog.load()
    }

    onClosing: (close) => {
        if (!allowClose)
            inspector.commit()
        if (allowClose || !deck.dirty)
            return
        close.accepted = false
        requestQuit()
    }

    Connections {
        target: deck
        function onSaved() {
            if (!win.continueAfterSave)
                return
            // Edits made while that save ran: save them too before going on.
            if (deck.dirty) {
                deck.save()
                return
            }
            win.runPending()
        }
        function onFailed(op, message) {
            if (op === "write") {
                // A failed save keeps the edits and drops whatever waited on it.
                win.pendingAction = null
                win.continueAfterSave = false
            }
            if (statusHelper.isServiceProblem(message) && (!sets.loaded || win.serviceBlocked))
                return
            win.problem = op === "write" ? qsTr("Could not save: %1").arg(message)
                        : op === "show" ? qsTr("Could not open the set: %1").arg(message)
                        : op === "renderKey" ? qsTr("Could not draw the preview: %1").arg(message)
                        : message
        }
        // The live set is about to be followed: typed text becomes an edit,
        // so the open set stays.
        function onCommitRequested() { inspector.commit() }
    }

    Connections {
        target: icons
        function onFailed(message) {
            if (!statusHelper.isServiceProblem(message))
                win.problem = qsTr("Could not list the icons: %1").arg(message)
        }
    }

    Connections {
        target: sets
        function onModelReset() { win.listRevision++ }
        function onError(message) {
            // A failed create ends a pending Save as or New set, and
            // whatever waited on that save.
            if (setMenu.saveAsName) {
                win.pendingAction = null
                win.continueAfterSave = false
            }
            setMenu.saveAsName = ""
            setMenu.newSetName = ""
            win.report(message)
        }
        function onCreated(folder) {
            if (setMenu.newSetName) {
                setMenu.newSetName = ""
                deck.load(folder)
                return
            }
            if (!setMenu.saveAsName)
                return
            const name = setMenu.saveAsName
            setMenu.saveAsName = ""
            if (!deck.saveTo(folder, name))
                win.problem = qsTr("“%1” was created from the saved set, but your edits are not in it yet: another save was still running. Open it and save again.").arg(name)
        }
        function onRenamed(folder) { deck.load(folder) }
        function onDuplicated(folder) { deck.load(folder) }
        function onRemoved(folder) {
            if (folder === deck.folder && win.liveFolder && win.liveFolder !== folder)
                deck.load(win.liveFolder)
        }
    }

    Connections {
        target: picker
        function onPicked(path) { win.cropPicture(win.pickTarget, path) }
        function onAnimationPicked(path) { win.takeAnimation(win.pickTarget, path) }
        function onFailed(message) { win.report(message) }
    }

    Connections {
        target: animations
        // Only onto the page of the set it was chosen on: once another page
        // or set is open the key number means another key, so it is
        // dropped (the pad program prunes the unused file). The source is
        // remembered, so a save can copy a big one again if it was pruned.
        function onImported(index, relative, place, sourcePath) {
            deck.setAnimationAt(place, index, relative, sourcePath)
        }
        function onImportFailed(message) { win.problem = message || qsTr("Cannot use that file as an animation.") }
    }

    Shortcut {
        sequence: "Left"
        context: Qt.ApplicationShortcut
        enabled: win.padKeys
        onActivated: padView.moveSelection(-1, 0)
    }
    Shortcut {
        sequence: "Right"
        context: Qt.ApplicationShortcut
        enabled: win.padKeys
        onActivated: padView.moveSelection(1, 0)
    }
    Shortcut {
        sequence: "Up"
        context: Qt.ApplicationShortcut
        enabled: win.padKeys
        onActivated: padView.moveSelection(0, -1)
    }
    Shortcut {
        sequence: "Down"
        context: Qt.ApplicationShortcut
        enabled: win.padKeys
        onActivated: padView.moveSelection(0, 1)
    }
    Shortcut {
        sequences: ["Return", "Enter"]
        context: Qt.ApplicationShortcut
        enabled: win.padKeys && deck.selected >= 0
        onActivated: inspector.focusFirst()
    }
    Shortcut {
        // The main action: make the open set live, asking first about unsaved
        // edits. Off while typing (padKeys is false in the panels and dialogs).
        sequence: "Space"
        context: Qt.ApplicationShortcut
        enabled: win.padKeys && deck.folder !== "" && deck.folder !== win.liveFolder && !win.padSelected
        onActivated: win.makeLive()
    }
    Shortcut {
        sequence: "Ctrl+O"
        context: Qt.ApplicationShortcut
        enabled: win.editKeys && !win.padSelected
        onActivated: win.chooseImage(inspector.pictureIndex)
    }
    Shortcut {
        // The pad itself has nothing to clear.
        sequence: "Delete"
        context: Qt.ApplicationShortcut
        enabled: win.padKeys && deck.selected >= 0 && !win.padSelected
        onActivated: win.clearItem(deck.selected)
    }
    // Cut, copy and paste the selected key, round button or knob. Off while
    // a text field has the keyboard, so it cuts, copies and pastes text.
    readonly property bool itemKeys: win.padKeys && deck.selected >= 0 && !win.padSelected && deck.folder !== ""
    Shortcut {
        sequence: "Ctrl+X"
        context: Qt.ApplicationShortcut
        enabled: win.itemKeys
        onActivated: padView.cutItem(deck.selected)
    }
    Shortcut {
        sequence: "Ctrl+C"
        context: Qt.ApplicationShortcut
        enabled: win.itemKeys
        onActivated: padView.copyItem(deck.selected)
    }
    Shortcut {
        sequence: "Ctrl+V"
        context: Qt.ApplicationShortcut
        enabled: win.itemKeys && keyClipboard.hasEntry
        onActivated: padView.pasteItem(deck.selected)
    }
    Shortcut {
        // The pad's own settings. Typed into a text field, "p" stays text.
        sequence: "P"
        context: Qt.ApplicationShortcut
        enabled: win.padKeys
        onActivated: deck.selected = deck.padIndex
    }
    Shortcut {
        sequence: "Ctrl+S"
        context: Qt.ApplicationShortcut
        enabled: win.editKeys && win.unsaved
        onActivated: win.save()
    }
    Shortcut {
        sequences: [StandardKey.Undo]
        context: Qt.ApplicationShortcut
        enabled: win.editKeys && deck.canUndo
        onActivated: deck.undo()
    }
    Shortcut {
        // Ctrl+Shift+Z on Linux, plus the platform's other redo keys.
        sequences: [StandardKey.Redo]
        context: Qt.ApplicationShortcut
        enabled: win.editKeys && deck.canRedo
        onActivated: deck.redo()
    }
    // Set management. Off in dialogs and while the pad program is missing
    // or too old (editKeys), like every key that edits.
    Shortcut {
        sequence: "Ctrl+P"
        context: Qt.ApplicationShortcut
        enabled: win.editKeys
        onActivated: setMenu.openMenu()
    }
    Shortcut {
        sequence: "Ctrl+N"
        context: Qt.ApplicationShortcut
        enabled: win.editKeys
        onActivated: setMenu.askNewSet()
    }
    Shortcut {
        sequence: "F2"
        context: Qt.ApplicationShortcut
        enabled: win.editKeys && deck.folder !== ""
        onActivated: setMenu.askRename()
    }
    Shortcut {
        sequence: "Ctrl+Shift+Delete"
        context: Qt.ApplicationShortcut
        enabled: win.editKeys && deck.folder !== ""
        onActivated: setMenu.askDelete()
    }
    Shortcut {
        // Asks first: the edits go (Ctrl+Z brings them back).
        sequence: "Ctrl+R"
        context: Qt.ApplicationShortcut
        enabled: win.editKeys && win.unsaved
        onActivated: {
            inspector.commit()
            // Worded when asked, for the set as it is at that moment.
            revertConfirm.title = qsTr("Revert to the saved set?")
            revertConfirm.text = qsTr("Your edits to “%1” go. Ctrl+Z brings them back.").arg(deck.name || deck.folder)
            revertConfirm.open()
        }
    }
    Shortcut {
        // Only reads the pad: it works while the pad program is missing too.
        sequence: "F1"
        context: Qt.ApplicationShortcut
        enabled: !win.dialogOpen
        onActivated: about.open()
    }
    Shortcut {
        // Reads nothing from the pad: it opens while the pad program is missing too.
        sequence: "Shift+F1"
        context: Qt.ApplicationShortcut
        enabled: !win.dialogOpen
        onActivated: aboutBerth.open()
    }
    Shortcut {
        // Some keyboards report "?" with Shift held, some without.
        sequences: ["?", "Shift+?"]
        context: Qt.ApplicationShortcut
        enabled: !confirm.visible && !folderConfirm.visible && !crop.visible && !rules.visible && !about.visible && !aboutBerth.visible
                 && !setMenu.dialogOpen && !conflict.visible && !revertConfirm.visible
        onActivated: overlay.visible ? overlay.close() : overlay.open()
    }
    Shortcut {
        // Searches the actions. Typed into a text field, "/" stays text.
        sequence: "/"
        context: Qt.ApplicationShortcut
        enabled: win.editKeys
        onActivated: actionLibrary.focusSearch()
    }
    Shortcut {
        // An open menu or dialog closes itself on Esc (this is off then).
        // Otherwise Esc brings the keyboard back from a panel to the pad,
        // and on the pad it clears the selection.
        sequence: "Escape"
        context: Qt.ApplicationShortcut
        enabled: !win.dialogOpen
        onActivated: {
            if (win.padKeys)
                deck.selected = -1
            else
                padView.forceActiveFocus()
        }
    }
    Shortcut {
        sequence: "Q"
        context: Qt.ApplicationShortcut
        enabled: !win.dialogOpen
        onActivated: win.requestQuit()
    }

    // A surface of frosted glass: what lies behind it in `source`, blurred
    // and tinted. `source` must share this pane's parent coordinates and
    // must not contain the pane.
    component FrostedPane: Item {
        id: pane
        property Item source
        readonly property int spill: 32
        clip: true

        ShaderEffectSource {
            id: behind
            visible: false
            sourceItem: pane.source
            // A margin all round, so the blur has something to pull in at the edges.
            sourceRect: Qt.rect(pane.x - pane.spill, pane.y - pane.spill,
                                pane.width + pane.spill * 2, pane.height + pane.spill * 2)
            x: -pane.spill
            y: -pane.spill
            width: pane.width + pane.spill * 2
            height: pane.height + pane.spill * 2
        }
        MultiEffect {
            anchors.fill: behind
            source: behind
            blurEnabled: true
            blur: 1
            blurMax: 48
            saturation: 0.2
        }
        Rectangle {
            anchors.fill: parent
            color: Qt.rgba(0.105, 0.105, 0.118, 0.78)
        }
    }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        id: frame
        anchors.fill: parent
        LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true

        readonly property int libraryWidth: 240
        // Where the canvas's content starts: under the toolbar and under the
        // banners, which take room of their own rather than cover the pad.
        readonly property real contentTop: toolbar.height + (banners.height > 0 ? banners.height + win.unit : 0)
        // Taller while the pad's settings show; the pad drawing makes room.
        property int inspectorHeight: inspector.wantedHeight
        Behavior on inspectorHeight { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }

        // Everything the frosted toolbar and inspector blur: the canvas and
        // the library column's backing.
        Item {
            id: scene
            anchors.fill: parent

            Item {
                id: canvas
                objectName: "canvas"
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.right: libraryBacking.left

                // A soft radial light behind the pad, so its shadow has
                // something to fall on.
                Shape {
                    anchors.fill: parent
                    ShapePath {
                        strokeWidth: -1
                        fillGradient: RadialGradient {
                            centerX: canvas.width / 2
                            centerY: padView.y + padView.height / 2
                            centerRadius: Math.max(canvas.width, canvas.height) * 0.7
                            focalX: centerX
                            focalY: centerY
                            GradientStop { position: 0.0; color: Greys.shade34 }
                            GradientStop { position: 0.35; color: Greys.shade21 }
                            GradientStop { position: 0.75; color: Greys.shade12 }
                            GradientStop { position: 1.0; color: Greys.shade0b }
                        }
                        PathRectangle { width: canvas.width; height: canvas.height }
                    }
                }

                // No set exists yet (the pad program makes a starter on its
                // first run, but a list can still be empty): say so, and offer
                // the one thing to do.
                Item {
                    id: emptyState
                    objectName: "emptyState"
                    readonly property bool wanted: sets.loaded && sets.count === 0 && deck.folder === ""
                                                   && !win.serviceBlocked
                    visible: wanted
                    anchors.fill: parent
                    anchors.topMargin: frame.contentTop
                    anchors.bottomMargin: frame.inspectorHeight

                    Column {
                        anchors.centerIn: parent
                        spacing: win.unit * 2
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("No sets yet")
                            font.pixelSize: 20
                            color: Greys.textSoft
                        }
                        Button {
                            objectName: "emptyNewSet"
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("New set")
                            highlighted: true
                            font.pixelSize: 13
                            Material.roundedScale: Math.min(4, theme.radius)
                            onClicked: win.setMenu.askNewSet()
                        }
                    }
                }

                // No pad program, or one too old: what is missing and where
                // to get it, in place of the pad.
                ServiceMissingState {
                    anchors.fill: parent
                    anchors.topMargin: frame.contentTop
                    anchors.bottomMargin: frame.inspectorHeight
                    visible: win.serviceBlocked
                    unit: win.unit
                    kind: sets.serviceMissing ? "missing" : "tooOld"
                }

                PadView {
                    id: padView
                    objectName: "padView"
                    anchors.fill: parent
                    anchors.topMargin: frame.contentTop
                    anchors.bottomMargin: frame.inspectorHeight
                    visible: !emptyState.wanted && !win.serviceBlocked
                    unit: win.unit
                    liveFolder: win.liveFolder
                    livePage: live.page
                    focus: true
                    onActivated: (index) => win.chooseImage(index)
                    onPictureDropped: (index, path) => win.cropPicture(index, path)
                    onProblem: (message) => win.report(message)
                }
            }

            Rectangle {
                id: libraryBacking
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: frame.libraryWidth
                color: Greys.shade14
            }
        }

        // The library of ready-made actions.
        Item {
            id: libraryArea
            objectName: "libraryArea"
            anchors.right: parent.right
            anchors.top: toolbar.bottom
            anchors.bottom: parent.bottom
            width: frame.libraryWidth
            // Nothing to put actions on without the pad program.
            enabled: !win.serviceBlocked
            opacity: enabled ? 1 : 0.4

            Rectangle {
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: 1
                color: Qt.rgba(1, 1, 1, 0.07)
            }

            ActionLibraryPanel {
                id: actionLibrary
                anchors.fill: parent
                anchors.leftMargin: 1
                unit: win.unit
                target: inspector.targetIndex
                onFailed: (message) => win.report(message)
                holdMode: inspector.targetHold
                onCommandRequested: holdMode ? inspector.focusHoldCommand() : inspector.focusCommand()
            }
        }

        // The inspector, on frosted glass along the bottom of the canvas.
        FrostedPane {
            x: inspectorArea.x
            y: inspectorArea.y
            width: inspectorArea.width
            height: inspectorArea.height
            source: scene
        }
        Item {
            id: inspectorArea
            objectName: "inspectorArea"
            anchors.left: parent.left
            anchors.right: libraryArea.left
            anchors.bottom: parent.bottom
            height: frame.inspectorHeight
            enabled: !win.serviceBlocked
            opacity: enabled ? 1 : 0.4

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: Qt.rgba(1, 1, 1, 0.08)
            }

            Inspector {
                id: inspector
                anchors.fill: parent
                anchors.topMargin: 1
                unit: win.unit
                previewsOnly: padView.previewsOnly
                onChooseImage: (index) => win.chooseImage(index)
                onPictureDropped: (index, path) => win.cropPicture(index, path)
                onChooseAnimation: (index) => win.chooseAnimation(index)
                onAnimationDropped: (index, path) => win.takeAnimation(index, path)
                onChangeRequested: actionLibrary.focusSearch()
                onHoldChangeRequested: actionLibrary.focusSearch()
                onRulesRequested: rules.open()
                onAboutRequested: about.open()
                onFailed: (message) => win.report(message)
                onClearRequested: (index) => win.clearItem(index)
            }
        }

        // Things that went wrong slide down under the toolbar, and the pad
        // moves down to make room: the service's error and warning, then the
        // window's own, folded into one when there are more.
        BannerStack {
            id: banners
            anchors.top: toolbar.bottom
            anchors.left: parent.left
            anchors.right: libraryArea.left
            anchors.topMargin: win.unit
            anchors.leftMargin: win.unit * 2
            anchors.rightMargin: win.unit * 2
            unit: win.unit
            serviceError: live.error
            serviceWarning: live.warning
            problem: win.problem
            onProblemDismissed: win.problem = ""
        }

        FrostedPane {
            x: toolbar.x
            y: toolbar.y
            width: toolbar.width
            height: toolbar.height
            source: scene
        }
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: toolbar.bottom
            height: 1
            color: Qt.rgba(1, 1, 1, 0.08)
        }

        DeckToolbar {
            id: toolbar
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: implicitHeight
            unit: win.unit
            liveFolder: win.liveFolder
            padFolder: win.padFolder
            unsaved: win.unsaved
            onSaveRequested: win.save()
            onRevertRequested: win.revert()
            onMakeLiveRequested: win.makeLive()
            onShortcutsRequested: overlay.open()
            onAboutBerthRequested: aboutBerth.open()
        }

        Connections {
            target: win.setMenu
            function onOpenRequested(folder) { win.openSet(folder) }
            function onMakeLiveRequested() { win.makeLive() }
            function onNewRequested(name) {
                win.guard(qsTr("Save your edits before making a new set?"), () => {
                    win.setMenu.newSetName = name
                    sets.saveAs(name, "")
                })
            }
            function onSaveAsRequested(name) {
                win.setMenu.saveAsName = name
                sets.saveAs(name, deck.folder)
            }
            function onRenameRequested(name) {
                const folder = deck.folder
                win.guard(qsTr("Save your edits before renaming?"), () => sets.rename(folder, name))
            }
            function onDuplicateRequested(name) {
                const folder = deck.folder
                win.guard(qsTr("Save your edits before duplicating?"), () => sets.duplicate(folder, name))
            }
            function onDeleteConfirmed() { sets.remove(deck.folder) }
            // The menu closed. When picking a set opened the unsaved-edits
            // question, the keyboard stays with it.
            function onDone() {
                if (confirm.visible)
                    confirm.focusAnswer()
                else if (!crop.visible && !overlay.visible && !win.setMenu.dialogOpen)
                    padView.forceActiveFocus()
            }
        }
    }

    ConfirmDialog {
        id: confirm
        unit: win.unit
        text: qsTr("“%1” has edits that are not saved yet.").arg(deck.name || deck.folder)
        onSaveChosen: {
            win.continueAfterSave = true
            deck.save()
        }
        onDiscardChosen: {
            deck.revert()
            win.runPending()
        }
        onCancelChosen: {
            win.pendingAction = null
            win.continueAfterSave = false
        }
    }

    // A save found the set changed or deleted elsewhere (deck.saveConflict).
    // Whatever waited on the save goes on only once it is written.
    SaveConflictDialog {
        id: conflict
        unit: win.unit
        setName: deck.name || deck.folder
        onOverwriteChosen: deck.resolveConflict("overwrite")
        // The service makes the set again under its name (Save as, from
        // nothing), and the edits are saved into it; whatever waited on
        // the save goes on once that lands.
        onSaveAsNewChosen: {
            const name = deck.name || deck.folder
            win.setMenu.saveAsName = name
            sets.saveAs(name, "")
        }
        onReloadChosen: {
            win.pendingAction = null
            win.continueAfterSave = false
            deck.resolveConflict("reload")
        }
        onCancelChosen: {
            win.pendingAction = null
            win.continueAfterSave = false
        }
    }
    Connections {
        target: deck
        function onSaveConflict(kind) { conflict.ask(kind) }
    }

    ConfirmDialog {
        id: revertConfirm
        objectName: "revertConfirm"
        unit: win.unit
        acceptText: qsTr("Revert")
        showDiscard: false
        onSaveChosen: win.revert()
    }

    // Clearing a key that opens a folder asks first, as every edit that
    // would leave a folder unreachable does (deck.folderLossAsked).
    function clearItem(index) {
        deck.clearItem(index)
    }
    Connections {
        target: deck
        function onFolderLossAsked(keyIndex, folder) {
            // Worded when asked, for the folder as it is at that moment.
            folderConfirm.title = qsTr("Delete the folder too?")
            folderConfirm.text = qsTr("The key opens the folder “%1”, which holds keys of its own.").arg(folder)
            folderConfirm.open()
        }
    }
    ConfirmDialog {
        id: folderConfirm
        objectName: "folderConfirm"
        unit: win.unit
        acceptText: qsTr("Delete folder")
        showDiscard: false
        destructive: true
        // The keyboard goes back to the pad, whatever the answer.
        onSaveChosen: {
            deck.resolveFolderLoss(true)
            padView.forceActiveFocus()
        }
        onCancelChosen: {
            deck.resolveFolderLoss(false)
            padView.forceActiveFocus()
        }
    }

    CropDialog {
        id: crop
        unit: win.unit
        onChosen: (path, index, rect) => {
            const relative = images["import"](path, rect, deck.setPath)
            if (relative)
                deck.setImage(index, relative)
            else
                win.problem = images.lastError
        }
    }

    ShortcutsOverlay {
        id: overlay
        unit: win.unit
        onAboutRequested: {
            overlay.close()
            about.open()
        }
        onAboutBerthRequested: {
            overlay.close()
            aboutBerth.open()
        }
    }

    AboutPadDialog {
        id: about
        unit: win.unit
        onClosed: padView.forceActiveFocus()
    }

    AboutBerthDialog {
        id: aboutBerth
        unit: win.unit
        onClosed: padView.forceActiveFocus()
    }

    AppRulesDialog {
        id: rules
        unit: win.unit
        // Back to the pad's settings, where the rules were opened from.
        onClosed: padView.forceActiveFocus()
    }
}
