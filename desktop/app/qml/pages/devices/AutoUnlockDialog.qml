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
    property string lookupError
    property bool hasSavedPassword
    property bool showDeviceName: true
    property bool showToggle: true
    property bool showPassword: false
    signal saveRequested(string deviceId, bool autoUnlockEnabled, string passwordText)
    signal clearPasswordRequested(string deviceId)

    anchors.centerIn: Overlay.overlay
    width: Math.min(430, parent ? parent.width - (modal ? 24 : 0) : 430)
    padding: 20
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape

    function openFor(id, name, enabled, saved) {
        password.clear()
        showPassword = false
        deviceId = id
        displayName = name
        autoUnlockEnabled = enabled
        hasSavedPassword = saved
        open()
    }

    function submit() {
        const entered = password.text
        password.clear()
        showPassword = false
        saveRequested(deviceId, autoUnlockEnabled, entered)
        close()
    }

    AuroraTransientNotice {
        id: lookupNotice
        message: dialog.visible ? dialog.lookupError : ""
    }
    onOpened: (showToggle ? toggle : password).forceActiveFocus()
    onAboutToHide: {
        password.clear()
        showPassword = false
    }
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
            text: dialog.showDeviceName && dialog.displayName.length > 0
                ? qsTr("自动解锁 · %1").arg(dialog.displayName)
                : (dialog.hasSavedPassword ? qsTr("更新解锁密码") : qsTr("设置解锁密码"))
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
            visible: !dialog.showToggle && dialog.displayName.length > 0
            text: qsTr("被控设备 · %1").arg(dialog.displayName)
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: AuroraTheme.muted
            font.family: AuroraTheme.font
            font.pixelSize: 12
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
            width: parent.width
            visible: text.length > 0
            text: lookupNotice.text
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: AuroraTheme.danger
            font.family: AuroraTheme.font
            font.pixelSize: 13
        }
        Switch {
            id: toggle
            objectName: "deviceAutoUnlockToggle"
            visible: dialog.showToggle
            text: qsTr("锁屏时自动解锁")
            checked: dialog.autoUnlockEnabled
            onToggled: dialog.autoUnlockEnabled = checked
            spacing: 10
            padding: 0
            implicitHeight: 28
            focusPolicy: Qt.StrongFocus
            font.family: AuroraTheme.font
            font.pixelSize: 13
            Accessible.name: text

            indicator: Rectangle {
                width: 32
                height: 18
                radius: height / 2
                y: (toggle.height - height) / 2
                opacity: toggle.enabled ? 1 : AuroraTheme.disabledControlOpacity
                color: toggle.checked ? AuroraTheme.blue : AuroraTheme.subtleSurface
                border.color: toggle.checked ? AuroraTheme.blue : AuroraTheme.switchOffLine

                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    x: toggle.checked ? 16 : 4
                    width: 12
                    height: 12
                    radius: 6
                    color: toggle.checked ? AuroraTheme.onAccent : AuroraTheme.switchOffThumb
                }
            }

            contentItem: Text {
                leftPadding: toggle.indicator.width + toggle.spacing
                verticalAlignment: Text.AlignVCenter
                text: toggle.text
                font: toggle.font
                color: AuroraTheme.ink
            }

            background: Rectangle {
                anchors.fill: toggle.indicator
                anchors.margins: -4
                radius: height / 2
                color: AuroraTheme.clear
                border.width: 2
                border.color: AuroraTheme.blue
                visible: toggle.visualFocus
            }
        }
        Text {
            visible: !dialog.showToggle
            text: qsTr("解锁密码")
            color: AuroraTheme.ink
            font.family: AuroraTheme.font
            font.pixelSize: 13
        }
        TextField {
            id: password
            objectName: "unlockPasswordInput"
            width: parent.width
            echoMode: dialog.showPassword ? TextInput.Normal : TextInput.Password
            passwordMaskDelay: 0
            inputMethodHints: Qt.ImhHiddenText | Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
            placeholderText: dialog.hasSavedPassword && dialog.showToggle ? qsTr("留空则不修改密码") : ""
            Accessible.name: qsTr("解锁密码")
            Accessible.description: dialog.hasSavedPassword ? qsTr("输入新的锁屏密码") : qsTr("输入锁屏密码")
            color: AuroraTheme.ink
            placeholderTextColor: AuroraTheme.muted
            selectByMouse: true
            font.family: AuroraTheme.font
            font.pixelSize: 13
            padding: 9
            rightPadding: 34
            background: Rectangle {
                radius: 6
                color: AuroraTheme.surface
                border.color: password.activeFocus ? AuroraTheme.blue : AuroraTheme.fieldLine
            }
            onAccepted: if (save.enabled) dialog.submit()

            AuroraButton {
                objectName: "toggleUnlockPasswordVisibility"
                anchors.right: parent.right
                anchors.rightMargin: 4
                anchors.verticalCenter: parent.verticalCenter
                width: 28
                height: 28
                quiet: true
                hoverFill: AuroraTheme.clear
                icon.source: AuroraTheme.icon(dialog.showPassword ? "eye-off" : "eye")
                icon.width: 16
                icon.height: 16
                hint: dialog.showPassword ? qsTr("隐藏密码") : qsTr("显示密码")
                Accessible.name: hint
                onClicked: {
                    dialog.showPassword = !dialog.showPassword
                    password.forceActiveFocus()
                }
            }
        }
        Item {
            width: parent.width
            height: 34
            AuroraButton {
                objectName: "clearUnlockPassword"
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("清除已保存密码")
                visible: dialog.hasSavedPassword
                enabled: visible
                danger: true
                onClicked: {
                    password.clear()
                    dialog.clearPasswordRequested(dialog.deviceId)
                    dialog.close()
                }
            }
            Row {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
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
                    enabled: dialog.showToggle
                        ? (!dialog.autoUnlockEnabled || dialog.hasSavedPassword || password.length > 0)
                        : password.length > 0
                    onClicked: dialog.submit()
                }
            }
        }
    }
}
