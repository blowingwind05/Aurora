// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Window 2.15
import "../common"
import "../pages/devices"

Window {
    id: editor
    property var desktopControls
    property string deviceName
    property bool enableAfterSave: false
    title: dialog.hasSavedPassword ? qsTr("更新解锁密码") : qsTr("设置解锁密码")
    flags: Qt.Dialog | Qt.FramelessWindowHint
    color: AuroraTheme.clear
    width: 430
    height: dialog.implicitHeight

    function openEditor() {
        const state = desktopControls.companionState
        if (Qt.platform.os !== "osx")
            show()
        dialog.openFor("", deviceName, enableAfterSave || state.autoUnlockEnabled, state.hasUnlockPassword)
        if (Qt.platform.os !== "osx") {
            raise()
            requestActivate()
        }
    }
    onClosing: dialog.close()
    AutoUnlockDialog {
        id: dialog
        modal: false
        showDeviceName: false
        showToggle: false
        lookupError: editor.desktopControls ? editor.desktopControls.companionState.unlockPasswordError || "" : ""
        width: editor.width
        onClosed: {
            editor.hide()
            const owner = editor.transientParent
            if (owner && typeof owner.restoreSafetyEntry === "function")
                Qt.callLater(owner.restoreSafetyEntry, editor.enableAfterSave ? "autoUnlock" : "manageUnlockPassword")
        }
        onSaveRequested: function(id, enabled, password) {
            if (editor.visible) editor.desktopControls.saveUnlockPasswordRequested(enabled, password)
        }
        onClearPasswordRequested: if (editor.visible) editor.desktopControls.clearUnlockPasswordRequested()
    }
}
