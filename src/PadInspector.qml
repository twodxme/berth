import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import QtQuick.Templates as T
import "greys.js" as Greys

// The pad's own settings: brightness, how dim at night, key style, off while
// away, blank when the pad program stops, the knob's direction, and the app
// rules (edited in a dialog). They belong to the pad, not to the set, so
// every change goes out at once (padSettings, appRules) and never waits for
// Save.
Item {
    id: inspector

    property int unit: 8

    // Switch sets by app was clicked: the window opens the rules.
    signal rulesRequested()
    // About this pad was clicked: the window opens it.
    signal aboutRequested()

    // Too old a service, or not read yet: nothing to change. A stopped
    // service still takes changes (they are only written down), so the
    // controls stay on and the note says when they show.
    readonly property bool editable: padSettings.loaded
    readonly property string note: padSettings.error
        ? padSettings.error
        : live.checked && !live.serviceRunning
          ? qsTr("The pad service is stopped. Changes show when it starts.")
          : needsHyprland ? qsTr("Away, night and app rules need Hyprland.") : ""
    // The service cannot follow the desktop, and something here relies on it.
    readonly property bool needsHyprland: !live.desktopAvailable
        && (padSettings.awayOff || padSettings.nightDim || ruleCount.count > 0)
    // Night light is on and night dimming follows it right now.
    readonly property bool nightActive: padSettings.nightDim && live.night

    // All of it, top to bottom: the inspector grows to show it whole.
    implicitHeight: controls.implicitHeight + unit * 4

    function focusFirst() {
        if (editable)
            brightness.forceActiveFocus()
    }

    // The row names' column: as wide as the longest name, within reason.
    readonly property real labelWidth: Math.ceil(Math.min(unit * 18, Math.max(unit * 10,
        Math.max(metrics.advanceWidth(qsTr("Brightness")), metrics.advanceWidth(qsTr("Key style")),
                 metrics.advanceWidth(qsTr("Night brightness")), metrics.advanceWidth(qsTr("Switch sets by app"))) + 2)))
    // Where the controls start, for rows without a name.
    readonly property real controlsX: labelWidth + unit * 2
    FontMetrics {
        id: metrics
        font.pixelSize: 13
    }

    // The rules, counted for the Switch sets by app row.
    Repeater {
        id: ruleCount
        model: appRules
        delegate: Item {}
    }

    // A row's name, in the names' column.
    component RowName: Text {
        Layout.preferredWidth: inspector.labelWidth
        color: Greys.textHint
        font.pixelSize: 13
        elide: Text.ElideRight
    }

    // A 0-100 slider: the accent fills it up to the handle. Off, it goes grey.
    component PadSlider: T.Slider {
        id: slider
        Layout.fillWidth: true
        implicitHeight: inspector.unit * 3
        from: 0
        to: 100
        stepSize: 1
        snapMode: T.Slider.SnapAlways
        focusPolicy: Qt.StrongFocus

        background: Item {
            x: slider.leftPadding
            y: slider.topPadding + (slider.availableHeight - height) / 2
            width: slider.availableWidth
            height: 4
            Rectangle {
                anchors.fill: parent
                radius: Math.min(height / 2, theme.radius)
                color: Qt.rgba(1, 1, 1, 0.12)
            }
            Rectangle {
                visible: padSettings.loaded
                width: slider.handle.x - slider.leftPadding + slider.handle.width / 2
                height: parent.height
                radius: Math.min(height / 2, theme.radius)
                color: slider.enabled ? theme.accent : Qt.rgba(1, 1, 1, 0.28)
                Behavior on color { ColorAnimation { duration: 160; easing.type: Easing.OutCubic } }
            }
        }
        // Not read yet (or too old a service): no value to show.
        handle: Rectangle {
            visible: padSettings.loaded
            x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
            y: slider.topPadding + (slider.availableHeight - height) / 2
            width: inspector.unit * 2
            height: width
            radius: width / 2
            color: !slider.enabled ? Greys.textHint : slider.pressed ? Greys.textPressed : Greys.text
            border.width: slider.visualFocus ? 2 : 1
            border.color: slider.visualFocus ? theme.accent : Qt.rgba(0, 0, 0, 0.35)
            scale: slider.pressed ? 1.1 : 1
            Behavior on scale { NumberAnimation { duration: 90; easing.type: Easing.OutCubic } }
            Behavior on color { ColorAnimation { duration: 90; easing.type: Easing.OutCubic } }
        }
    }

    // A slider's value, close beside it, wide enough for 100%.
    component SliderValue: Text {
        property int value: 0
        Layout.leftMargin: -inspector.unit
        Layout.preferredWidth: Math.ceil(metrics.advanceWidth(qsTr("%1%").arg(100))) + 2
        text: padSettings.loaded ? qsTr("%1%").arg(value) : "–"
        color: enabled ? Greys.text : Greys.textDisabled
        font.pixelSize: 13
        font.features: { "tnum": 1 }
    }

    // A setting that is on or off: a box with a tick, and its words.
    component PadCheck: T.CheckBox {
        id: check
        // The words' objectName, for finding them.
        property string labelName: ""
        implicitHeight: inspector.unit * 3
        // The words already make room for the box (their left padding).
        implicitWidth: words.implicitWidth
        spacing: inspector.unit
        focusPolicy: Qt.TabFocus
        Accessible.name: text

        indicator: Rectangle {
            x: 0
            y: (check.height - height) / 2
            width: inspector.unit * 2
            height: width
            radius: Math.min(4, theme.radius)
            color: check.checked ? theme.accent
                 : Qt.rgba(1, 1, 1, check.pressed ? 0.16 : check.hovered ? 0.10 : 0.06)
            border.width: 1
            border.color: check.visualFocus ? theme.accent
                        : check.checked ? theme.accent : Qt.rgba(1, 1, 1, 0.22)
            Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }

            // The tick.
            Shape {
                anchors.fill: parent
                visible: check.checked
                preferredRendererType: Shape.CurveRenderer
                ShapePath {
                    strokeColor: theme.accentForeground
                    strokeWidth: 2
                    fillColor: "transparent"
                    capStyle: ShapePath.RoundCap
                    joinStyle: ShapePath.RoundJoin
                    PathPolyline { path: [Qt.point(4, 8.5), Qt.point(7, 11.5), Qt.point(12, 5)] }
                }
            }
        }
        contentItem: Text {
            id: words
            objectName: check.labelName
            leftPadding: check.indicator.width + check.spacing
            text: check.text
            color: Greys.textSoft
            font.pixelSize: 13
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
    }

    // The N1 drawn small, in its own proportions: the slab, the two round
    // buttons and the knob, the strip and the keys.
    component MiniPad: Item {
        implicitWidth: 30
        implicitHeight: 62
        Rectangle {
            anchors.fill: parent
            radius: Math.min(4, theme.radius)
            gradient: Gradient {
                GradientStop { position: 0.0; color: Greys.shade3e }
                GradientStop { position: 1.0; color: Greys.shade26 }
            }
            border.width: 1
            border.color: Greys.shade4b
        }
        Repeater {
            model: 2
            Rectangle {
                required property int index
                x: 4 + index * 8 + 1
                y: 4
                width: 4
                height: 4
                radius: width / 2
                color: Greys.shade18
            }
        }
        Rectangle {
            x: 4
            y: 11
            width: 22
            height: 4
            radius: Math.min(1, theme.radius)
            color: Greys.shade05
        }
        Grid {
            x: 4
            y: 18
            columns: 3
            spacing: 2
            Repeater {
                model: 15
                Rectangle {
                    width: 6
                    height: 6
                    radius: Math.min(1, theme.radius)
                    color: Greys.shade0c
                    border.width: 1
                    border.color: Qt.rgba(1, 1, 1, 0.10)
                }
            }
        }
        Rectangle {
            x: 21
            y: -1
            width: 10
            height: 10
            radius: width / 2
            gradient: Gradient {
                GradientStop { position: 0.0; color: Greys.shade8a }
                GradientStop { position: 1.0; color: Greys.shade3a }
            }
            border.width: 2
            border.color: Greys.shade18
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: inspector.unit * 2
        spacing: inspector.unit * 2

        ColumnLayout {
            Layout.alignment: Qt.AlignTop
            Layout.preferredWidth: inspector.unit * 9
            Layout.fillWidth: false
            spacing: inspector.unit
            MiniPad {
                Layout.alignment: Qt.AlignHCenter
                Layout.topMargin: 2
            }
            Text {
                objectName: "padSettingsTitle"
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("Pad")
                Accessible.name: qsTr("Pad settings")
                color: Greys.text
                font.pixelSize: 13
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
            }
        }

        // Four groups, a little apart: how bright, the key style, when the
        // pad goes off, and the app rules. Inside a group the rows sit close.
        ColumnLayout {
            id: controls
            Layout.alignment: Qt.AlignTop
            Layout.fillWidth: true
            Layout.maximumWidth: inspector.unit * 64
            spacing: inspector.unit

            ColumnLayout {
                Layout.fillWidth: true
                spacing: inspector.unit
                enabled: inspector.editable
                opacity: enabled ? 1 : 0.45
                Behavior on opacity { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }

                // Brightness, then how dim at night: the night slider sits
                // under its box and only moves while the box is ticked.
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: inspector.unit / 2

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: inspector.unit * 2
                        RowName { text: qsTr("Brightness") }
                        PadSlider {
                            id: brightness
                            objectName: "padBrightness"
                            value: padSettings.brightness
                            Accessible.name: qsTr("Brightness")
                            onMoved: padSettings.setBrightness(Math.round(value))
                        }
                        SliderValue {
                            objectName: "padBrightnessValue"
                            value: padSettings.brightness
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.leftMargin: inspector.controlsX
                        spacing: inspector.unit * 2
                        PadCheck {
                            objectName: "padNightDim"
                            labelName: "padNightDimText"
                            text: qsTr("Dim at night")
                            checked: padSettings.nightDim
                            onToggled: padSettings.setNightDim(checked)
                        }
                        Text {
                            objectName: "padNightNote"
                            Layout.fillWidth: true
                            text: inspector.nightActive
                                  ? qsTr("Night light is on, so the pad uses night brightness now.")
                                  : qsTr("Night means when night light is on.")
                            color: Greys.textHint
                            font.pixelSize: 11
                            wrapMode: Text.Wrap
                            maximumLineCount: 2
                            elide: Text.ElideRight
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: inspector.unit * 2
                        RowName {
                            text: qsTr("Night brightness")
                            color: padSettings.nightDim ? Greys.textHint : Greys.textDisabled
                            Behavior on color { ColorAnimation { duration: 160; easing.type: Easing.OutCubic } }
                        }
                        PadSlider {
                            id: nightBrightness
                            objectName: "padNightBrightness"
                            enabled: padSettings.nightDim
                            value: padSettings.nightBrightness
                            Accessible.name: qsTr("Night brightness")
                            onMoved: padSettings.setNightBrightness(Math.round(value))
                        }
                        SliderValue {
                            objectName: "padNightBrightnessValue"
                            enabled: padSettings.nightDim
                            value: padSettings.nightBrightness
                        }
                    }
                }

                // Key style: three choices side by side; the chosen one sits on
                // a raised pill that slides between them.
                RowLayout {
                    Layout.fillWidth: true
                    spacing: inspector.unit * 2
                    RowName { text: qsTr("Key style") }
                    Item {
                        id: styles
                        readonly property var names: padSettings.styles
                        readonly property var labels: [qsTr("Slate"), qsTr("Neon"), qsTr("Vivid")]
                        readonly property int current: names.indexOf(padSettings.style)
                        implicitHeight: inspector.unit * 3
                        implicitWidth: buttons.implicitWidth + 4
                        Accessible.role: Accessible.Grouping
                        Accessible.name: qsTr("Key style")

                        Rectangle {
                            anchors.fill: parent
                            radius: Math.min(4, theme.radius) + 2
                            color: Qt.rgba(1, 1, 1, 0.06)
                        }
                        Rectangle {
                            readonly property Item under: styles.current >= 0 ? buttons.children[styles.current] || null : null
                            visible: under !== null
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
                                model: styles.names
                                AbstractButton {
                                    id: segment
                                    required property string modelData
                                    required property int index
                                    readonly property bool selected: styles.current === index
                                    objectName: "padStyle-" + modelData
                                    text: styles.labels[index]
                                    height: buttons.height
                                    leftPadding: inspector.unit * 1.5
                                    rightPadding: inspector.unit * 1.5
                                    focusPolicy: Qt.TabFocus
                                    Accessible.role: Accessible.RadioButton
                                    Accessible.name: text
                                    Accessible.checked: selected
                                    onClicked: padSettings.setStyle(modelData)
                                    // Radio buttons: the arrows move the choice and apply it.
                                    function step(by) {
                                        const next = Math.max(0, Math.min(styles.names.length - 1, index + by))
                                        padSettings.setStyle(styles.names[next])
                                        buttons.children[next].forceActiveFocus(Qt.TabFocusReason)
                                    }
                                    Keys.onLeftPressed: step(-1)
                                    Keys.onRightPressed: step(1)
                                    contentItem: Text {
                                        objectName: "padStyleLabel-" + segment.modelData
                                        text: segment.text
                                        color: segment.selected ? theme.accent : segment.hovered ? Greys.textBody : Greys.textHint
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
                    Item { Layout.fillWidth: true }
                }

                // When the pad goes off by itself.
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: inspector.controlsX
                    spacing: inspector.unit / 2
                    PadCheck {
                        objectName: "padAwayOff"
                        Layout.fillWidth: true
                        labelName: "padAwayOffText"
                        text: qsTr("Turn off when the screen locks or turns off")
                        checked: padSettings.awayOff
                        onToggled: padSettings.setAwayOff(checked)
                    }
                    PadCheck {
                        objectName: "padClearOnExit"
                        Layout.fillWidth: true
                        labelName: "padClearOnExitText"
                        text: qsTr("Blank the pad when the pad program stops")
                        checked: padSettings.clearOnExit
                        onToggled: padSettings.setClearOnExit(checked)
                    }
                    // Which way the knob turns, on a service that can swap it.
                    PadCheck {
                        objectName: "padKnobReverse"
                        Layout.fillWidth: true
                        labelName: "padKnobReverseText"
                        visible: deck.features.indexOf("knob_reverse") >= 0
                        text: qsTr("Reverse knob turn")
                        checked: padSettings.knobReverse
                        onToggled: padSettings.setKnobReverse(checked)
                    }
                }

                // The app rules: how many, and the way in to them.
                RowLayout {
                    Layout.fillWidth: true
                    spacing: inspector.unit * 2
                    RowName { text: qsTr("Switch sets by app") }
                    AbstractButton {
                        id: rules
                        objectName: "padAppRules"
                        text: qsTr("%n rules", "", ruleCount.count)
                        focusPolicy: Qt.TabFocus
                        implicitHeight: inspector.unit * 3
                        implicitWidth: rulesRow.implicitWidth + leftPadding + rightPadding
                        leftPadding: inspector.unit * 1.5
                        rightPadding: inspector.unit
                        Accessible.name: qsTr("Switch sets by app") + ", " + text
                        onClicked: inspector.rulesRequested()

                        contentItem: Item {
                            implicitWidth: rulesRow.implicitWidth
                            Row {
                                id: rulesRow
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: inspector.unit / 2
                                Text {
                                    objectName: "padAppRulesText"
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: rules.text
                                    color: Greys.text
                                    font.pixelSize: 13
                                    font.weight: Font.Medium
                                    font.features: { "tnum": 1 }
                                }
                                // A chevron: this opens more.
                                Shape {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: inspector.unit * 1.5
                                    height: inspector.unit * 1.5
                                    preferredRendererType: Shape.CurveRenderer
                                    ShapePath {
                                        strokeColor: rules.hovered ? Greys.text : Greys.textHint
                                        strokeWidth: 1.5
                                        fillColor: "transparent"
                                        capStyle: ShapePath.RoundCap
                                        joinStyle: ShapePath.RoundJoin
                                        PathPolyline { path: [Qt.point(4.5, 3), Qt.point(8, 6), Qt.point(4.5, 9)] }
                                    }
                                }
                            }
                        }
                        background: Rectangle {
                            radius: Math.min(4, theme.radius)
                            color: Qt.rgba(1, 1, 1, rules.pressed ? 0.16 : rules.hovered ? 0.12 : 0.08)
                            border.width: rules.visualFocus ? 1 : 0
                            border.color: theme.accent
                            Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
                        }
                    }
                    Item { Layout.fillWidth: true }
                    // Which pad this is: serial number, firmware, uptime.
                    InspectorButton {
                        objectName: "padAbout"
                        unit: inspector.unit
                        text: qsTr("About this pad")
                        onClicked: inspector.aboutRequested()
                    }
                }
            }

            // Why the controls are off, or why a change did not land.
            Text {
                objectName: "padSettingsNote"
                Layout.fillWidth: true
                Layout.leftMargin: inspector.controlsX
                visible: text !== ""
                text: inspector.note
                color: Greys.textHint
                font.pixelSize: 13
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
            }
        }
    }
}
