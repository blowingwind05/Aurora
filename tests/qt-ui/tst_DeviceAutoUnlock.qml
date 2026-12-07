// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2

Item {
    width: 560
    height: 540

    ListModel {
        id: catalog
        ListElement {
            deviceId: "device"
            displayName: "Fixture"
            online: false
            canConnect: false
            lanAddress: ""
            tailscaleAddress: ""
            wallpaperUrl: ""
            autoUnlockEnabled: false
            hasSavedPassword: false
        }
    }
    Loader {
        id: devices
        anchors.fill: parent
        Component.onCompleted: setSource(Qt.resolvedUrl("../../desktop/app/qml/pages/devices/DevicesPage.qml"),
            {deviceModel: catalog, accessState: "ready", deviceEpoch: 1})
    }
    readonly property var page: devices.item
    SignalSpy { id: saved; target: page; signalName: "saveAutoUnlockRequested" }
    SignalSpy { id: cleared; target: page; signalName: "clearUnlockPasswordRequested" }

    TestCase {
        name: "DeviceAutoUnlock"
        when: windowShown

        function init() {
            catalog.set(0, {autoUnlockEnabled: false, hasSavedPassword: false})
            saved.clear()
            cleared.clear()
        }

        function openDialog() {
            const button = findChild(page, "tools-device")
            const menu = findChild(button, "deviceMenu-device")
            verify(menu !== null, "Device tools menu")
            mouseClick(button)
            tryCompare(menu, "opened", true)
            mouseClick(findChild(menu, "autoUnlock-device"))
            const dialog = findChild(page, "autoUnlockDialog")
            verify(dialog !== null, "Auto-unlock dialog")
            tryCompare(dialog, "opened", true)
            compare(dialog.displayName, "Fixture")
            return dialog
        }

        function test_saveAndReplace() {
            const dialog = openDialog()
            const control = dialog.contentItem
            const field = findChild(control, "unlockPasswordInput")
            const toggle = findChild(control, "deviceAutoUnlockToggle")
            compare(findChild(control, "clearUnlockPassword").visible, false)
            compare(field.echoMode, TextInput.Password)
            compare(field.text, "")
            mouseClick(toggle)
            verify(toggle.checked)
            field.text = "fixture-new"
            verify(field.displayText !== field.text)
            const eye = findChild(control, "toggleUnlockPasswordVisibility")
            verify(eye !== null)
            mouseClick(eye)
            compare(field.echoMode, TextInput.Normal)
            mouseClick(eye)
            compare(field.echoMode, TextInput.Password)
            mouseClick(findChild(control, "saveAutoUnlock"))
            compare(saved.count, 1)
            compare(Array.from(saved.signalArguments[0]), ["device", true, "fixture-new"])
            compare(field.text, "")
            tryCompare(dialog, "visible", false)

            catalog.set(0, {autoUnlockEnabled: true, hasSavedPassword: true})
            openDialog()
            verify(toggle.checked)
            compare(field.text, "")
            compare(field.placeholderText, "留空则不修改密码")
            compare(findChild(control, "clearUnlockPassword").visible, true)
            mouseClick(findChild(control, "saveAutoUnlock"))
            compare(Array.from(saved.signalArguments[1]), ["device", true, ""])
            tryCompare(dialog, "visible", false)
            openDialog()
            field.text = "fixture-update"
            mouseClick(findChild(control, "saveAutoUnlock"))
            compare(Array.from(saved.signalArguments[2]), ["device", true, "fixture-update"])
            compare(field.text, "")
        }

        function test_clearSavedPassword() {
            catalog.setProperty(0, "hasSavedPassword", true)
            const dialog = openDialog()
            const field = findChild(dialog.contentItem, "unlockPasswordInput")
            field.text = "discard"
            mouseClick(findChild(dialog.contentItem, "clearUnlockPassword"))
            compare(cleared.count, 1)
            compare(cleared.signalArguments[0][0], "device")
            compare(saved.count, 0)
            compare(field.text, "")
            tryCompare(dialog, "visible", false)
        }

        function test_dismissDiscardsInput() {
            const dialog = openDialog()
            const field = findChild(dialog.contentItem, "unlockPasswordInput")
            field.forceActiveFocus()
            field.text = "discard"
            keyClick(Qt.Key_Escape)
            tryCompare(dialog, "visible", false)
            compare(field.text, "")
            openDialog()
            field.text = "discard"
            mouseClick(findChild(dialog.contentItem, "cancelAutoUnlock"))
            compare(field.text, "")
            tryCompare(dialog, "visible", false)
            openDialog()
            field.text = "discard"
            page.deviceEpoch++
            tryCompare(dialog, "visible", false)
            compare(field.text, "")
            compare(saved.count, 0)
            compare(cleared.count, 0)
        }
    }
}
