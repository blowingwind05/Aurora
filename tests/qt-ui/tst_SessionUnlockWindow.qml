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

        function test_sessionEditor() {
            editor.openEditor()
            const dialog = findChild(editor.contentItem, "autoUnlockDialog")
            verify(dialog !== null)
            tryCompare(dialog, "opened", true)
            compare(dialog.hasSavedPassword, true)
            compare(dialog.autoUnlockEnabled, true)
            const field = findChild(dialog.contentItem, "unlockPasswordInput")
            compare(field.text, "")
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
