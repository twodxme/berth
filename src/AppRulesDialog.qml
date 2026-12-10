import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtQuick.Shapes
import QtQuick.Templates as T
import "appname.js" as AppName
import "greys.js" as Greys

// The app rules: while one of these apps is in front, the pad shows its set.
// Each rule's set can be changed in place or the rule removed; a new rule
// takes an open app (or a typed window class) and a set. Every change goes
// out at once through appRules; nothing waits for Save.
DialogCard {
    id: dialog

    objectName: "appRulesDialog"
    title: qsTr("Switch sets by app")
    width: Math.min(parent ? parent.width - unit * 8 : unit * 76, unit * 76)
    padding: unit * 3
    topPadding: unit * 2

    readonly property int rowHeight: unit * 5

    onOpened: {
        appRules.refreshApps()
        appPicker.clear()
        const open = setPicker.indexOfValue(deck.folder)
        setPicker.currentIndex = open >= 0 ? open : 0
        appPicker.takeFocus()
    }

    function addRule() {
        const app = appPicker.editText.trim()
        if (app === "" || setPicker.currentIndex < 0)
            return
        appRules.add(app, setPicker.currentValue)
        appPicker.clear()
        appPicker.takeFocus()
    }

    // A compact drop-down list on the window's look. `warn` marks it orange.
    component Picker: T.ComboBox {
        id: box

        property string placeholder: ""
        property bool warn: false

        // The keyboard to the box, into its text when it takes typing.
        function takeFocus() {
            if (editable)
                contentItem.forceActiveFocus(Qt.TabFocusReason)
            else
                forceActiveFocus(Qt.TabFocusReason)
        }

        implicitWidth: dialog.unit * 20
        implicitHeight: dialog.unit * 4
        leftPadding: dialog.unit * 1.5
        rightPadding: dialog.unit * 4
        font.pixelSize: 13
        focusPolicy: Qt.StrongFocus
        selectTextByMouse: true
        Accessible.name: placeholder

        delegate: T.ItemDelegate {
            id: entry
            required property var model
            required property int index
            readonly property string value: box.textRole ? model[box.textRole] : model.modelData
            // Open apps are window classes: shown by their name, the class beside it.
            readonly property string shown: box.textRole ? value : AppName.label(value)
            text: shown
            width: ListView.view ? ListView.view.width : implicitWidth
            implicitHeight: dialog.unit * 4
            leftPadding: dialog.unit * 1.5
            rightPadding: dialog.unit * 1.5
            highlighted: box.highlightedIndex === index
            hoverEnabled: true
            contentItem: RowLayout {
                spacing: dialog.unit
                Text {
                    Layout.fillWidth: true
                    text: entry.shown
                    color: Greys.text
                    font.pixelSize: 13
                    elide: Text.ElideRight
                }
                Text {
                    visible: !box.textRole && entry.value !== entry.shown.toLowerCase()
                    text: entry.value
                    color: Greys.textHint
                    font.pixelSize: 11
                    font.family: "monospace"
                }
            }
            background: Rectangle {
                radius: Math.min(4, theme.radius)
                color: entry.highlighted || entry.hovered ? Qt.rgba(1, 1, 1, 0.08) : "transparent"
                Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
            }
        }

        indicator: Shape {
            x: box.width - width - dialog.unit * 1.5
            y: (box.height - height) / 2
            width: dialog.unit * 1.5
            height: dialog.unit * 1.5
            preferredRendererType: Shape.CurveRenderer
            ShapePath {
                strokeColor: box.hovered || box.down ? Greys.text : Greys.textHint
                strokeWidth: 1.5
                fillColor: "transparent"
                capStyle: ShapePath.RoundCap
                joinStyle: ShapePath.RoundJoin
                PathPolyline { path: [Qt.point(3, 4.5), Qt.point(6, 7.5), Qt.point(9, 4.5)] }
            }
        }

        contentItem: T.TextField {
            leftPadding: 0
            rightPadding: 0
            text: box.editable ? box.editText : box.displayText
            enabled: box.editable
            autoScroll: box.editable
            readOnly: box.down
            verticalAlignment: TextInput.AlignVCenter
            color: box.warn ? "#ff9f0a" : Greys.text
            selectionColor: Qt.alpha(theme.accent, 0.45)
            selectedTextColor: Greys.textWhite
            font: box.font
            selectByMouse: true
            background: null

            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width
                text: box.placeholder
                color: Greys.textHint
                font: box.font
                elide: Text.ElideRight
                visible: box.editable && !parent.length && !parent.preeditText
            }
        }

        background: Rectangle {
            radius: Math.min(4, theme.radius)
            color: Qt.rgba(1, 1, 1, box.down ? 0.12 : box.hovered || box.activeFocus ? 0.09 : 0.06)
            border.width: 1
            border.color: box.activeFocus ? theme.accent
                        : box.warn ? Qt.rgba(1, 0.62, 0.04, 0.55) : Qt.rgba(1, 1, 1, 0.06)
            Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
            Behavior on border.color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }

        popup: T.Popup {
            y: box.height + dialog.unit / 2
            width: Math.max(box.width, dialog.unit * 20)
            implicitHeight: Math.min(contentItem.implicitHeight + topPadding + bottomPadding, dialog.unit * 28)
            padding: dialog.unit / 2

            contentItem: ListView {
                clip: true
                implicitHeight: contentHeight
                model: box.popup.visible ? box.delegateModel : null
                currentIndex: box.highlightedIndex
                boundsBehavior: Flickable.StopAtBounds
                ScrollIndicator.vertical: ScrollIndicator {}
            }
            background: Rectangle {
                color: Greys.shade23
                radius: Math.min(4, theme.radius) + 2
                border.width: 1
                border.color: Greys.shade34
            }
            enter: Transition {
                NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 120; easing.type: Easing.OutCubic }
            }
            exit: Transition {
                NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 90; easing.type: Easing.OutCubic }
            }
        }
    }

    // The arrow between an app and its set.
    component Arrow: Text {
        text: "→"
        color: Greys.textDisabled
        font.pixelSize: 13
        Accessible.ignored: true
    }

    ColumnLayout {
        width: dialog.availableWidth
        spacing: dialog.unit * 2

        Text {
            Layout.fillWidth: true
            text: qsTr("While one of these apps is in front, the pad shows its set. Your own set comes back when you leave the app.")
            color: Greys.textHint
            font.pixelSize: 13
            wrapMode: Text.Wrap
        }

        // The rules, or a quiet word that there are none.
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(1, Math.min(list.count, 5)) * dialog.rowHeight
            radius: Math.min(4, theme.radius) + 2
            color: Qt.rgba(1, 1, 1, 0.03)
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.06)

            Text {
                objectName: "appRulesEmpty"
                anchors.centerIn: parent
                visible: list.count === 0
                text: qsTr("No rules yet.")
                color: Greys.textHint
                font.pixelSize: 13
            }

            ListView {
                id: list
                objectName: "appRulesList"
                anchors.fill: parent
                clip: true
                model: appRules
                boundsBehavior: Flickable.StopAtBounds
                ScrollIndicator.vertical: ScrollIndicator {}

                delegate: Item {
                    id: row
                    required property string app
                    required property string set
                    required property bool setMissing
                    required property int index

                    objectName: "appRuleRow-" + app
                    width: ListView.view.width
                    height: dialog.rowHeight

                    // A hairline between rules.
                    Rectangle {
                        visible: row.index > 0
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: dialog.unit * 1.5
                        anchors.rightMargin: dialog.unit * 1.5
                        height: 1
                        color: Qt.rgba(1, 1, 1, 0.06)
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: dialog.unit * 1.5
                        anchors.rightMargin: dialog.unit
                        spacing: dialog.unit

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: dialog.unit
                            Text {
                                objectName: "appRuleName-" + row.app
                                Layout.maximumWidth: dialog.unit * 20
                                text: AppName.label(row.app)
                                color: Greys.text
                                font.pixelSize: 13
                                font.weight: Font.Medium
                                elide: Text.ElideRight
                            }
                            Text {
                                Layout.fillWidth: true
                                visible: row.app !== AppName.label(row.app).toLowerCase()
                                text: row.app
                                color: Greys.textHint
                                font.pixelSize: 11
                                font.family: "monospace"
                                elide: Text.ElideRight
                            }
                            Item {
                                Layout.fillWidth: true
                                visible: row.app === AppName.label(row.app).toLowerCase()
                            }
                        }

                        Text {
                            objectName: "appRuleMissing-" + row.app
                            visible: row.setMissing
                            text: qsTr("Set is missing")
                            color: "#ff9f0a"
                            font.pixelSize: 11
                            font.weight: Font.Medium
                        }

                        Arrow {}

                        Picker {
                            id: rowSet
                            objectName: "appRuleRowSet-" + row.app
                            Layout.preferredWidth: dialog.unit * 20
                            model: sets
                            textRole: "name"
                            valueRole: "folder"
                            placeholder: qsTr("Set")
                            warn: row.setMissing
                            currentIndex: (count, indexOfValue(row.set))
                            // A set that is gone shows by its folder name.
                            displayText: currentIndex < 0 ? row.set : currentText
                            // The change goes out once the list has closed: the
                            // rules then come back new and this row is made
                            // again, which must not happen under an open list.
                            property string chosen: ""
                            onActivated: (i) => chosen = valueAt(i) !== row.set ? valueAt(i) : ""
                            Connections {
                                target: rowSet.popup
                                function onClosed() {
                                    if (rowSet.chosen !== "")
                                        appRules.add(row.app, rowSet.chosen)
                                    rowSet.chosen = ""
                                    // Picking broke the binding; a refused change
                                    // leaves the row as it was, so show its set again.
                                    rowSet.currentIndex = Qt.binding(
                                        () => (rowSet.count, rowSet.indexOfValue(row.set)))
                                }
                            }
                        }

                        AbstractButton {
                            id: remove
                            objectName: "appRuleRemove-" + row.app
                            implicitWidth: dialog.unit * 3
                            implicitHeight: dialog.unit * 3
                            focusPolicy: Qt.TabFocus
                            Accessible.name: qsTr("Remove the rule for %1").arg(AppName.label(row.app))
                            ToolTip.visible: hovered
                            ToolTip.delay: 600
                            ToolTip.text: qsTr("Remove rule")
                            onClicked: appRules.remove(row.app)
                            contentItem: Shape {
                                preferredRendererType: Shape.CurveRenderer
                                ShapePath {
                                    strokeColor: remove.hovered ? Greys.text : Greys.textHint
                                    strokeWidth: 1.5
                                    fillColor: "transparent"
                                    capStyle: ShapePath.RoundCap
                                    PathMove { x: 8; y: 8 }
                                    PathLine { x: 16; y: 16 }
                                    PathMove { x: 16; y: 8 }
                                    PathLine { x: 8; y: 16 }
                                }
                            }
                            background: Rectangle {
                                radius: width / 2
                                color: Qt.rgba(1, 1, 1, remove.pressed ? 0.16 : remove.hovered ? 0.10 : 0)
                                border.width: remove.visualFocus ? 1 : 0
                                border.color: theme.accent
                                Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
                            }
                        }
                    }
                }
            }
        }

        // A new rule: an app (picked from the open ones, or a typed window
        // class) and the set it brings up.
        RowLayout {
            Layout.fillWidth: true
            spacing: dialog.unit

            Picker {
                id: appPicker
                objectName: "appRuleApp"
                Layout.fillWidth: true
                editable: true
                model: appRules.openApps
                placeholder: qsTr("App or window class")
                // What was typed or picked. A new list of open apps makes the
                // box pick its first one by itself; that is put back.
                property string kept: ""
                function clear() {
                    kept = ""
                    currentIndex = -1
                    editText = ""
                }
                onCountChanged: Qt.callLater(() => {
                    if (editText !== kept) {
                        currentIndex = -1
                        editText = kept
                    }
                })
                Connections {
                    target: appPicker.contentItem
                    function onTextEdited() { appPicker.kept = appPicker.contentItem.text }
                }
                onActivated: {
                    kept = editText
                    setPicker.takeFocus()
                }
                onAccepted: dialog.addRule()
                // The list of open apps is asked for again as it opens.
                Connections {
                    target: appPicker.popup
                    function onAboutToShow() { appRules.refreshApps() }
                }
            }
            Arrow {}
            Picker {
                id: setPicker
                objectName: "appRuleSet"
                Layout.preferredWidth: dialog.unit * 20
                model: sets
                textRole: "name"
                valueRole: "folder"
                placeholder: qsTr("Set")
            }
            InspectorButton {
                objectName: "appRuleAdd"
                unit: dialog.unit
                implicitHeight: dialog.unit * 4
                primary: true
                text: qsTr("Add rule")
                enabled: appPicker.editText.trim() !== "" && setPicker.currentIndex >= 0
                onClicked: dialog.addRule()
            }
        }

        // A change the service refused, or a service too old for rules.
        Text {
            objectName: "appRulesError"
            Layout.fillWidth: true
            visible: text !== ""
            text: appRules.error
            color: Greys.textHint
            font.pixelSize: 11
            wrapMode: Text.Wrap
            maximumLineCount: 3
            elide: Text.ElideRight
        }
    }

    footer: RowLayout {
        spacing: dialog.unit
        Item { Layout.fillWidth: true }
        Button {
            objectName: "appRulesDone"
            Material.roundedScale: Math.min(4, theme.radius)
            text: qsTr("Done")
            flat: true
            onClicked: dialog.close()
        }
        Item { implicitWidth: dialog.unit }
    }
}
