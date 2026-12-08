// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Layouts 1.15
import "../common" as Aurora

Column {
    id: group
    property string label
    property var setting: null
    property bool dropdown: false
    property bool heading: false
    property bool busy: false
    readonly property var options: setting && setting.options ? setting.options : []
    signal requested(var value)
    spacing: 5

    Item {
        width: parent.width
        height: group.dropdown ? combo.implicitHeight : title.implicitHeight
        visible: group.label.length > 0 || group.dropdown

        StreamText {
            id: title
            height: parent.height
            width: group.dropdown ? parent.width - combo.width - 8 : parent.width
            elide: Text.ElideRight
            font.weight: group.heading ? 650 : Font.Normal
            text: group.label
        }

        Aurora.AuroraSettingChoice {
            id: combo
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            objectName: group.objectName + "Select"
            visible: group.dropdown
            width: Math.min(group.objectName === "mouseMode" ? 154 : 132, parent.width * 0.61)
            model: group.options.map(option => option.label)
            selectedIndex: group.options.findIndex(option => option.value === group.setting.value)
            enabled: !!group.setting && group.setting.writable === true && !group.busy
            Accessible.name: group.label
            Accessible.description: group.busy ? qsTr("等待确认") : ""
            onSelectionRequested: function(index) {
                const choice = group.options[index]
                if (enabled && choice && choice.enabled !== false) group.requested(choice.value)
            }
        }
    }

    GridLayout {
        visible: !group.dropdown
        width: parent.width
        columns: Math.max(1, Math.min(4, choices.count, Math.floor(width / 58)))
        rowSpacing: 4
        columnSpacing: 4

        Repeater {
            id: choices
            model: group.dropdown ? [] : group.options
            StreamButton {
                id: option
                objectName: group.objectName + ":" + modelData.value
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: optionText.advanceWidth + 26
                implicitHeight: 28
                padding: 0
                font.pixelSize: 12
                cornerRadius: 5
                text: modelData.label
                hint: text
                Accessible.name: group.label.length > 0 ? group.label + "，" + text : text
                Accessible.selected: selected
                selected: !!group.setting && group.setting.value === modelData.value
                Accessible.description: group.busy ? qsTr("等待确认") : ""
                enabled: !group.busy && !!group.setting && group.setting.writable === true && modelData.enabled !== false
                idleFill: Aurora.AuroraTheme.workspace

                TextMetrics {
                    id: optionText
                    text: modelData.label
                    font: option.font
                }
                foreground: !enabled ? Aurora.AuroraTheme.disabled
                          : selected ? Aurora.AuroraTheme.selectedChoiceInk : Aurora.AuroraTheme.ink
                onClicked: if (!selected) group.requested(modelData.value)
            }
        }
    }

    StreamText {
        visible: !group.dropdown && choices.count === 0
        text: qsTr("暂无可用选项")
        color: Aurora.AuroraTheme.muted
        font.pixelSize: 11
    }
}
