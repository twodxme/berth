import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import QtQuick.Templates as T

// The pad's own settings: brightness, key style and whether the pad goes
// blank when the pad program stops. They belong to the pad, not to the set,
// so every change goes out at once (padSettings) and never waits for Save.
Item {
    id: inspector

    property int unit: 8

    // Too old a service, or not read yet: nothing to change. A stopped
    // service still takes changes (they are only written down), so the
    // controls stay on and the note says when they show.
    readonly property bool editable: padSettings.loaded
    readonly property string note: padSettings.error
        ? padSettings.error
        : live.checked && !live.serviceRunning
          ? qsTr("The pad service is stopped. Changes show when it starts.") : ""

    function focusFirst() {
        if (editable)
            brightness.forceActiveFocus()
    }

    // The row names' column: as wide as the longest name, within reason.
    readonly property real labelWidth: Math.ceil(Math.min(unit * 18, Math.max(unit * 10,
        Math.max(metrics.advanceWidth(qsTr("Brightness")), metrics.advanceWidth(qsTr("Key style"))) + 2)))
    FontMetrics {
        id: metrics
        font.pixelSize: 13
    }

    // The N1 drawn small, in its own proportions: the slab, the two round
    // buttons and the knob, the strip and the keys.
    component MiniPad: Item {
        implicitWidth: 30
        implicitHeight: 62
        Rectangle {
            anchors.fill: parent
            radius: 4
            gradient: Gradient {
                GradientStop { position: 0.0; color: "#3e3f45" }
                GradientStop { position: 1.0; color: "#26272b" }
            }
            border.width: 1
            border.color: "#4b4c52"
        }
        Repeater {
            model: 2
            Rectangle {
                required property int index
                x: 4 + index * 8 + 1
                y: 4
                width: 4
                height: 4
                radius: 2
                color: "#18191c"
            }
        }
        Rectangle {
            x: 4
            y: 11
            width: 22
            height: 4
            radius: 1
            color: "#050506"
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
                    radius: 1
                    color: "#0c0d10"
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
            radius: 5
            gradient: Gradient {
                GradientStop { position: 0.0; color: "#8a8c93" }
                GradientStop { position: 1.0; color: "#3a3b40" }
            }
            border.width: 2
            border.color: "#18191c"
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
                color: "#f2f2f5"
                font.pixelSize: 13
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
            }
        }

        ColumnLayout {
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

                // Brightness, with its value beside it.
                RowLayout {
                    Layout.fillWidth: true
                    spacing: inspector.unit * 2
                    Text {
                        Layout.preferredWidth: inspector.labelWidth
                        text: qsTr("Brightness")
                        color: "#8e8e93"
                        font.pixelSize: 13
                        elide: Text.ElideRight
                    }
                    T.Slider {
                        id: brightness
                        objectName: "padBrightness"
                        Layout.fillWidth: true
                        implicitHeight: inspector.unit * 3
                        from: 0
                        to: 100
                        stepSize: 1
                        snapMode: T.Slider.SnapAlways
                        value: padSettings.brightness
                        focusPolicy: Qt.StrongFocus
                        Accessible.name: qsTr("Brightness")
                        onMoved: padSettings.setBrightness(Math.round(value))

                        background: Item {
                            x: brightness.leftPadding
                            y: brightness.topPadding + (brightness.availableHeight - height) / 2
                            width: brightness.availableWidth
                            height: 4
                            Rectangle {
                                anchors.fill: parent
                                radius: 2
                                color: Qt.rgba(1, 1, 1, 0.12)
                            }
                            Rectangle {
                                visible: padSettings.loaded
                                width: brightness.handle.x - brightness.leftPadding + brightness.handle.width / 2
                                height: parent.height
                                radius: 2
                                color: theme.accent
                            }
                        }
                        // Not read yet (or too old a service): no value to show.
                        handle: Rectangle {
                            visible: padSettings.loaded
                            x: brightness.leftPadding + brightness.visualPosition * (brightness.availableWidth - width)
                            y: brightness.topPadding + (brightness.availableHeight - height) / 2
                            width: inspector.unit * 2
                            height: width
                            radius: width / 2
                            color: brightness.pressed ? "#d8d8de" : "#f2f2f5"
                            border.width: brightness.visualFocus ? 2 : 1
                            border.color: brightness.visualFocus ? theme.accent : Qt.rgba(0, 0, 0, 0.35)
                            scale: brightness.pressed ? 1.1 : 1
                            Behavior on scale { NumberAnimation { duration: 90; easing.type: Easing.OutCubic } }
                            Behavior on color { ColorAnimation { duration: 90; easing.type: Easing.OutCubic } }
                        }
                    }
                    Text {
                        objectName: "padBrightnessValue"
                        // Close to the slider, wide enough for 100%.
                        Layout.leftMargin: -inspector.unit
                        Layout.preferredWidth: Math.ceil(metrics.advanceWidth(qsTr("%1%").arg(100))) + 2
                        text: padSettings.loaded ? qsTr("%1%").arg(padSettings.brightness) : "–"
                        color: "#f2f2f5"
                        font.pixelSize: 13
                        font.features: { "tnum": 1 }
                    }
                }

                // Key style: three choices side by side; the chosen one sits on
                // a raised pill that slides between them.
                RowLayout {
                    Layout.fillWidth: true
                    spacing: inspector.unit * 2
                    Text {
                        Layout.preferredWidth: inspector.labelWidth
                        text: qsTr("Key style")
                        color: "#8e8e93"
                        font.pixelSize: 13
                        elide: Text.ElideRight
                    }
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
                                        color: segment.selected ? theme.accent : segment.hovered ? "#d0d0d6" : "#8e8e93"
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

                // Blank when stopped, under the controls.
                T.CheckBox {
                    id: clearOnExit
                    objectName: "padClearOnExit"
                    Layout.leftMargin: inspector.labelWidth + inspector.unit * 2
                    Layout.fillWidth: true
                    implicitHeight: inspector.unit * 3
                    implicitWidth: indicator.width + spacing + contentItem.implicitWidth
                    spacing: inspector.unit
                    focusPolicy: Qt.TabFocus
                    text: qsTr("Blank the pad when the pad program stops")
                    checked: padSettings.clearOnExit
                    Accessible.name: text
                    onToggled: padSettings.setClearOnExit(checked)

                    indicator: Rectangle {
                        x: 0
                        y: (clearOnExit.height - height) / 2
                        width: inspector.unit * 2
                        height: width
                        radius: Math.min(4, theme.radius)
                        color: clearOnExit.checked ? theme.accent
                             : Qt.rgba(1, 1, 1, clearOnExit.pressed ? 0.16 : clearOnExit.hovered ? 0.10 : 0.06)
                        border.width: 1
                        border.color: clearOnExit.visualFocus ? theme.accent
                                    : clearOnExit.checked ? theme.accent : Qt.rgba(1, 1, 1, 0.22)
                        Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }

                        // The tick.
                        Shape {
                            anchors.fill: parent
                            visible: clearOnExit.checked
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
                        objectName: "padClearOnExitText"
                        leftPadding: clearOnExit.indicator.width + clearOnExit.spacing
                        text: clearOnExit.text
                        color: "#ececf0"
                        font.pixelSize: 13
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                    }
                }
            }

            // Why the controls are off, or why a change did not land.
            Text {
                objectName: "padSettingsNote"
                Layout.fillWidth: true
                Layout.leftMargin: inspector.labelWidth + inspector.unit * 2
                visible: text !== ""
                text: inspector.note
                color: "#8e8e93"
                font.pixelSize: 13
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
            }
        }
    }
}
