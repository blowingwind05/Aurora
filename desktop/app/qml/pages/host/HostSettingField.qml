// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import "../../common"

Column {
    id: row
    property string settingKey
    property string label
    property string kind: "text"
    property string placeholder: ""
    property var editor
    readonly property string value: editor.value(settingKey)
    AuroraTransientNotice {
        id: fieldError
        message: row.editor.errorFor(row.settingKey)
    }
    readonly property bool writable: editor.ready && !editor.continuation
    readonly property bool checked: ["on", "yes", "true", "enable", "enabled", "1"].indexOf(value.trim().toLowerCase()) >= 0

    function edit(value, text) { editor.edit(settingKey, value, text) }

    RowLayout {
        width: parent.width
        height: Math.max(45, fieldLabel.implicitHeight + 10)
        spacing: 10

        Text {
            id: fieldLabel
            Layout.fillWidth: true
            text: row.label
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: AuroraTheme.ink
            font.family: AuroraTheme.font
            font.pixelSize: 13
        }

        Loader {
            Layout.preferredWidth: row.kind === "toggle" ? 34 : Math.min(235, Math.floor(row.width * 0.48))
            Layout.preferredHeight: 34
            sourceComponent: row.kind === "toggle" ? toggleControl : inputControl
        }
    }

    Text {
        width: parent.width
        visible: text.length > 0
        text: fieldError.text
        textFormat: Text.PlainText
        Accessible.name: text
        wrapMode: Text.Wrap
        color: AuroraTheme.danger
        font.family: AuroraTheme.font
        font.pixelSize: 12
    }

    Component {
        id: inputControl
        HostSettingsInput {
            objectName: "hostSettingsField:" + row.settingKey
            enabled: row.writable
            Accessible.name: row.label
            placeholderText: row.placeholder
            text: row.value
            onTextEdited: row.edit(text, true)
        }
    }

    Component {
        id: toggleControl
        Button {
            id: control
            objectName: "hostSettingsField:" + row.settingKey
            enabled: row.writable
            Accessible.name: row.label
            Accessible.role: Accessible.CheckBox
            Accessible.checkable: true
            Accessible.checked: row.checked
            padding: 0
            background: null
            contentItem: Item {
                Rectangle {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: 32
                    height: 18
                    radius: 9
                    color: row.checked ? AuroraTheme.blue : AuroraTheme.subtleSurface
                    border.color: row.checked ? AuroraTheme.blue : AuroraTheme.switchOffLine
                    opacity: control.enabled ? 1 : AuroraTheme.disabledControlOpacity
                    Rectangle {
                        x: row.checked ? 17 : 3
                        anchors.verticalCenter: parent.verticalCenter
                        width: 12
                        height: 12
                        radius: 6
                        color: row.checked ? AuroraTheme.onAccent : AuroraTheme.switchOffThumb
                    }
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: -3
                        radius: 11
                        color: AuroraTheme.clear
                        border.width: 2
                        border.color: AuroraTheme.blue
                        visible: control.visualFocus
                    }
                }
            }
            onClicked: row.edit(row.checked ? "disabled" : "enabled", false)
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
        }
    }
}
