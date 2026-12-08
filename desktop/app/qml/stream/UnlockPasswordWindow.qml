// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Window 2.15
import "../common"
import "../pages/devices"

Window {
    id: editor
    property var desktopControls
    property string deviceName
    title: qsTr("自动解锁")
    flags: Qt.Dialog | Qt.FramelessWindowHint
    color: "transparent"
    width: 430
    height: dialog.implicitHeight

    function openEditor() {
        const state = desktopControls.companionState
        show()
        dialog.openFor("", deviceName, state.autoUnlockEnabled, state.hasUnlockPassword)
        raise()
        requestActivate()
    }
    onClosing: dialog.close()
    AutoUnlockDialog {
        id: dialog
        modal: false
        showDeviceName: false
        showToggle: false
        lookupError: editor.desktopControls ? editor.desktopControls.companionState.unlockPasswordError || "" : ""
        width: editor.width
        onClosed: editor.hide()
        onSaveRequested: function(id, enabled, password) {
            if (editor.visible) editor.desktopControls.saveUnlockPasswordRequested(enabled, password)
        }
        onClearPasswordRequested: if (editor.visible) editor.desktopControls.clearUnlockPasswordRequested()
    }
}
