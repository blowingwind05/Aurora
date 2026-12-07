// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Controls 2.15
import "../../common"

Popup {
    id: dialog
    objectName: "autoUnlockDialog"
    property string deviceId
    property string displayName
    property bool autoUnlockEnabled
    property bool hasSavedPassword
    signal saveRequested(string deviceId, bool autoUnlockEnabled, string passwordText)
    signal clearPasswordRequested(string deviceId)

    anchors.centerIn: Overlay.overlay
    width: Math.min(430, parent ? parent.width - 24 : 430)
    padding: 20
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape

    function openFor(id, name, enabled, saved) {
        password.clear()
        deviceId = id
        displayName = name
        autoUnlockEnabled = enabled
        hasSavedPassword = saved
        open()
    }

    function submit() {
        const entered = password.text
        password.clear()
        saveRequested(deviceId, autoUnlockEnabled, entered)
        close()
    }

    onOpened: toggle.forceActiveFocus()
    onAboutToHide: password.clear()
    Overlay.modal: Rectangle { color: AuroraTheme.scrim }
    background: Rectangle {
        radius: 12
        color: AuroraTheme.surface
        border.color: AuroraTheme.panelLine
    }

    contentItem: Column {
        spacing: 12

        Text {
            width: parent.width
            text: qsTr("自动解锁 · %1").arg(dialog.displayName)
            textFormat: Text.PlainText
            wrapMode: Text.WrapAnywhere
            color: AuroraTheme.ink
            font.family: AuroraTheme.font
            font.pixelSize: 18
            font.weight: AuroraTheme.headingWeight
            Accessible.role: Accessible.Heading
        }
        Text {
            width: parent.width
            text: qsTr("仅在被控端确认处于锁屏状态时自动输入一次密码；密码使用系统加密能力保存在本机，不会上传或明文保存。")
            wrapMode: Text.Wrap
            color: AuroraTheme.muted
            font.family: AuroraTheme.font
            font.pixelSize: 13
        }
        Text {
            objectName: "unlockPasswordStatus"
            width: parent.width
            text: dialog.hasSavedPassword ? qsTr("已在本机加密保存密码") : qsTr("尚未保存解锁密码")
            color: AuroraTheme.muted
            font.family: AuroraTheme.font
            font.pixelSize: 13
        }
        Switch {
            id: toggle
            objectName: "deviceAutoUnlockToggle"
            text: qsTr("锁屏时自动解锁")
            checked: dialog.autoUnlockEnabled
            onToggled: dialog.autoUnlockEnabled = checked
            font.family: AuroraTheme.font
            font.pixelSize: 13
            palette.windowText: AuroraTheme.ink
            palette.highlight: AuroraTheme.blue
            Accessible.name: text
        }
        TextField {
            id: password
            objectName: "unlockPasswordInput"
            width: parent.width
            echoMode: TextInput.Password
            passwordMaskDelay: 0
            inputMethodHints: Qt.ImhHiddenText | Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
            placeholderText: dialog.hasSavedPassword ? qsTr("输入新密码以更新（留空则不修改）") : qsTr("输入该设备的系统锁屏密码")
            Accessible.name: qsTr("解锁密码")
            Accessible.description: placeholderText
            color: AuroraTheme.ink
            placeholderTextColor: AuroraTheme.muted
            selectByMouse: true
            font.family: AuroraTheme.font
            font.pixelSize: 13
            padding: 9
            background: Rectangle {
                radius: 6
                color: AuroraTheme.surface
                border.color: password.activeFocus ? AuroraTheme.blue : AuroraTheme.fieldLine
            }
            onAccepted: if (save.enabled) dialog.submit()
        }
        AuroraButton {
            objectName: "clearUnlockPassword"
            text: qsTr("清除已保存密码")
            width: implicitWidth + 16
            visible: dialog.hasSavedPassword
            enabled: visible
            foreground: AuroraTheme.danger
            hoverFill: AuroraTheme.dangerHover
            onClicked: {
                password.clear()
                dialog.clearPasswordRequested(dialog.deviceId)
                dialog.close()
            }
        }
        Row {
            anchors.right: parent.right
            spacing: 8
            AuroraButton {
                objectName: "cancelAutoUnlock"
                text: qsTr("取消")
                width: Math.max(64, implicitWidth)
                onClicked: dialog.close()
            }
            AuroraButton {
                id: save
                objectName: "saveAutoUnlock"
                text: qsTr("保存")
                width: Math.max(76, implicitWidth)
                primary: true
                enabled: !dialog.autoUnlockEnabled || dialog.hasSavedPassword || password.length > 0
                onClicked: dialog.submit()
            }
        }
    }
}
