import QtQuick
import "greys.js" as Greys

// The bottom inspector: one quiet line with nothing selected, the key editor
// for a key, the control editor for a control and its strip cell, or the
// pad's own settings for the pad. They cross-fade.
Item {
    id: inspector

    property int unit: 8
    // The open set is not live: previews show its own renders.
    property bool previewsOnly: false

    signal chooseImage(int index)
    signal pictureDropped(int index, string path)
    signal chooseAnimation(int index)
    signal animationDropped(int index, string path)
    // Change… on an action: the library search takes the keyboard.
    signal changeRequested()
    // Change… on a hold: the library search takes the keyboard and fills it.
    signal holdChangeRequested()
    // Something the user should hear about, for the window's error banner.
    signal failed(string message)
    // Clear key in the key's editor.
    signal clearRequested(int index)
    // Pad settings' Switch sets by app: the window opens the rules.
    signal rulesRequested()
    // Pad settings' About this pad: the window opens it.
    signal aboutRequested()

    // The height the window gives the inspector: the pad's settings are
    // taller than the rest and get the room they need, on the grid; the
    // knob's editor has "Knob does" over its three rows.
    readonly property int wantedHeight: isPad ? Math.max(unit * 21, Math.ceil(padEditor.implicitHeight / unit) * unit)
                                      : isControl && controlEditor.knob ? unit * (controlEditor.holdOffered ? 28 : 24)
                                      : isScreen && keyEditor.holdOffered ? unit * 24
                                      : unit * 21

    readonly property int index: deck.selected
    readonly property bool isScreen: index >= 0 && index < deck.gridCount + deck.stripCount
    readonly property bool isControl: index >= deck.controlBase && index < deck.controlBase + deck.controlCount
    readonly property bool isPad: index === deck.padIndex
    // Where the library's Enter puts an action: the selected key, or the
    // control row that has (or last had) the keyboard. None for the pad.
    // ... and whether that is its hold (the chip last used) rather than its press.
    readonly property bool targetHold: isControl ? controlEditor.targetHold : isScreen && keyEditor.targetHold
    readonly property int targetIndex: isControl ? controlEditor.targetIndex : isPad ? -1 : index
    // The screen a chosen picture goes on: the key, or the control's strip cell.
    readonly property int pictureIndex: isControl ? controlEditor.strip : isPad ? -1 : index

    // Text typed in a field and not applied yet.
    readonly property bool uncommitted: isScreen ? keyEditor.uncommitted : isControl && controlEditor.uncommitted

    // Applies what is typed in the focused field, as leaving it would. Save,
    // Ctrl+S, the unsaved-edits question and closing call this first.
    function commit() {
        if (isScreen)
            keyEditor.commit()
        else if (isControl)
            controlEditor.commit()
    }
    // `force` puts back fields being typed in too (revert).
    function reload(selectionChanged, force) {
        keyEditor.reload(selectionChanged, force)
        controlEditor.reload(selectionChanged, force)
    }
    // Enter on the pad: the keyboard comes here.
    // The library's "Run a command" was put on a hold: its command is typed here.
    function focusHoldCommand() {
        if (isScreen)
            keyEditor.focusHoldCommand()
        else if (isControl)
            controlEditor.focusHoldCommand()
    }
    function focusFirst() {
        if (isScreen)
            keyEditor.focusFirst()
        else if (isControl)
            controlEditor.focusFirst()
        else if (isPad)
            padEditor.focusFirst()
    }
    // A "Run a command" action was applied: its command is to be typed.
    function focusCommand() {
        if (isScreen)
            keyEditor.focusCommand()
        else if (isControl)
            controlEditor.focusCommand()
    }

    // The last key and control shown, kept while their editor fades out.
    // Worked out from the index itself: isScreen may not have caught up yet.
    property int lastKey: -1
    property int lastControl: -1
    onIndexChanged: remember()
    Component.onCompleted: remember()
    function remember() {
        const at = deck.selected
        if (at >= 0 && at < deck.gridCount + deck.stripCount)
            lastKey = at
        else if (at >= deck.controlBase && at < deck.controlBase + deck.controlCount)
            lastControl = at
    }

    Text {
        objectName: "inspectorEmpty"
        anchors.centerIn: parent
        width: parent.width - inspector.unit * 6
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        color: Greys.textHint
        font.pixelSize: 13
        text: qsTr("Click a key or control to edit it. Drag an action from the right onto any key.")
        opacity: inspector.isScreen || inspector.isControl || inspector.isPad ? 0 : 1
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
    }

    KeyInspector {
        id: keyEditor
        objectName: "keyInspector"
        anchors.fill: parent
        unit: inspector.unit
        index: inspector.lastKey
        previewsOnly: inspector.previewsOnly
        opacity: inspector.isScreen ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
        onChooseImage: (index) => inspector.chooseImage(index)
        onPictureDropped: (index, path) => inspector.pictureDropped(index, path)
        onChooseAnimation: (index) => inspector.chooseAnimation(index)
        onAnimationDropped: (index, path) => inspector.animationDropped(index, path)
        onChangeRequested: inspector.changeRequested()
        onHoldChangeRequested: inspector.holdChangeRequested()
        onFailed: (message) => inspector.failed(message)
        onClearRequested: (index) => inspector.clearRequested(index)
    }

    ControlInspector {
        id: controlEditor
        objectName: "controlInspector"
        anchors.fill: parent
        unit: inspector.unit
        control: inspector.lastControl
        previewsOnly: inspector.previewsOnly
        opacity: inspector.isControl ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
        onChooseImage: (index) => inspector.chooseImage(index)
        onPictureDropped: (index, path) => inspector.pictureDropped(index, path)
        onChooseAnimation: (index) => inspector.chooseAnimation(index)
        onAnimationDropped: (index, path) => inspector.animationDropped(index, path)
        onChangeRequested: inspector.changeRequested()
        onHoldChangeRequested: inspector.holdChangeRequested()
        onFailed: (message) => inspector.failed(message)
    }

    // Held at its own height from the top, so it is not squeezed while the
    // inspector shrinks under it as it fades out.
    PadInspector {
        id: padEditor
        objectName: "padInspector"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: Math.max(implicitHeight, parent.height)
        unit: inspector.unit
        onRulesRequested: inspector.rulesRequested()
        onAboutRequested: inspector.aboutRequested()
        opacity: inspector.isPad ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
    }
}
