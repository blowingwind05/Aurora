// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../desktop/app/qml/stream"

Item {
    QtObject {
        id: controls
        property var companionState: ({autoUnlockEnabled: true, hasUnlockPassword: true})
        signal saveUnlockPasswordRequested(bool enabled, string password)
        signal clearUnlockPasswordRequested()
    }
    UnlockPasswordWindow {
        id: editor
        desktopControls: controls
        deviceName: "Fixture"
    }
    SignalSpy { id: saved; target: controls; signalName: "saveUnlockPasswordRequested" }
    SignalSpy { id: cleared; target: controls; signalName: "clearUnlockPasswordRequested" }

    TestCase {
        name: "SessionUnlockWindow"
        when: windowShown

        function test_firstTimeEnable() {
            controls.companionState = ({autoUnlockEnabled: false, hasUnlockPassword: false})
            editor.enableAfterSave = true
            editor.openEditor()
            const dialog = findChild(editor.contentItem, "autoUnlockDialog")
            tryCompare(dialog, "opened", true)
            compare(editor.title, "设置解锁密码")
            mouseClick(findChild(dialog.contentItem, "cancelAutoUnlock"))
            tryCompare(editor, "visible", false)
            compare(saved.count, 0)
            editor.openEditor()
            tryCompare(dialog, "opened", true)
            findChild(dialog.contentItem, "unlockPasswordInput").text = "fixture"
            dialog.submit()
            compare(saved.signalArguments[0][0], true)
            compare(saved.signalArguments[0][1], "fixture")
            tryCompare(editor, "visible", false)
            saved.clear()
            editor.enableAfterSave = false
            controls.companionState = ({autoUnlockEnabled: true, hasUnlockPassword: true})
        }

        function test_lookupErrorExpires() {
            controls.companionState = ({autoUnlockEnabled: true, hasUnlockPassword: true,
                                        unlockPasswordError: "读取失败"})
            editor.openEditor()
            const dialog = findChild(editor.contentItem, "autoUnlockDialog")
            tryCompare(dialog, "opened", true)
            const error = findChild(dialog.contentItem, "unlockError")
            tryCompare(error, "visible", true)
            compare(error.text, "读取失败")
            tryCompare(error, "visible", false, 6000)
            mouseClick(findChild(dialog.contentItem, "cancelAutoUnlock"))
            tryCompare(editor, "visible", false)
            controls.companionState = ({autoUnlockEnabled: true, hasUnlockPassword: true})
        }

        function test_sessionEditor() {
            editor.openEditor()
            const dialog = findChild(editor.contentItem, "autoUnlockDialog")
            verify(dialog !== null)
            tryCompare(dialog, "opened", true)
            compare(dialog.hasSavedPassword, true)
            compare(dialog.autoUnlockEnabled, true)
            const field = findChild(dialog.contentItem, "unlockPasswordInput")
            compare(findChild(dialog.contentItem, "unlockHeading").text, "更新解锁密码")
            compare(findChild(dialog.contentItem, "deviceAutoUnlockToggle").visible, false)
            compare(field.placeholderText, "")
            compare(field.background.radius, 8)
            compare(field.text, "")
            const eye = findChild(dialog.contentItem, "toggleUnlockPasswordVisibility")
            compare(field.echoMode, TextInput.Password)
            verify(eye.icon.source.toString().endsWith("/eye.svg"))
            mouseClick(eye)
            compare(field.echoMode, TextInput.Normal)
            verify(eye.icon.source.toString().endsWith("/eye-off.svg"))
            editor.close()
            tryCompare(editor, "visible", false)
            editor.openEditor()
            tryCompare(dialog, "opened", true)
            compare(field.echoMode, TextInput.Password)
            verify(eye.icon.source.toString().endsWith("/eye.svg"))
            field.text = "test replacement"
            dialog.submit()
            compare(saved.count, 1)
            verify(saved.signalArguments[0][0] && saved.signalArguments[0][1] === "test replacement")
            compare(field.text, "")
            tryCompare(editor, "visible", false)
            editor.openEditor()
            tryCompare(dialog, "opened", true)
            mouseClick(findChild(dialog.contentItem, "clearUnlockPassword"))
            compare(cleared.count, 1)
            tryCompare(editor, "visible", false)
        }
    }
}
