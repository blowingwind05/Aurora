import QtQuick 2.15
import QtQuick.Controls 2.15
import QtTest 1.2
import "../../desktop/app/qml/pages/host" as Host

Item {
    width: 950
    height: 740

    Host.HostPage { id: page; anchors.fill: parent; reduceMotion: true }
    SignalSpy { id: hostAction; target: page; signalName: "actionRequested" }
    SignalSpy { id: settingsAction; target: page; signalName: "sunshineRequested" }

    TestCase {
        name: "HostRestart"
        when: windowShown

        function hostState(permissions, status, settingsStatus) {
            const state = {
                status: status, managed: true, allowed: true, toggleAvailable: true,
                refreshAvailable: true, permissionsAvailable: permissions,
                retryAvailable: status === "notReady"
            }
            if (settingsStatus)
                state.sunshine = {status: settingsStatus, session: "fixture", config: {values: {}}}
            return state
        }

        function lookup(name) {
            const item = findChild(page, name)
            verify(item, name)
            return item
        }

        function click(name) {
            const item = lookup(name)
            verify(item.visible && item.enabled, name)
            mouseClick(item)
        }

        function cleanup() {
            const dialog = lookup("sunshineRestartDialog")
            if (dialog.visible) dialog.close()
            hostAction.clear()
            settingsAction.clear()
        }

        function test_runningMac_onlyCommonRestartAndConfirmation() {
            page.hostState = hostState(true, "running", "ready")
            tryCompare(lookup("sunshineRestart"), "visible", true)
            tryCompare(lookup("hostContinuePermissions"), "visible", false)
            click("sunshineRestart")
            tryCompare(lookup("sunshineRestartDialog"), "visible", true)
            compare(hostAction.count, 0)
            click("sunshineRestartDialog:cancel")
            compare(hostAction.count, 0)
            click("sunshineRestart")
            click("sunshineRestartDialog:confirm")
            compare(hostAction.count, 1)
            compare(hostAction.signalArguments[0][0], "hostContinuePermissions")
            compare(settingsAction.count, 0)
        }

        function test_runningMac_fallbackUntilSettingsAreReady() {
            page.hostState = hostState(true, "running", "loading")
            tryCompare(lookup("sunshineRestart"), "visible", false)
            tryCompare(lookup("hostContinuePermissions"), "visible", true)
            click("hostContinuePermissions")
            tryCompare(lookup("sunshineRestartDialog"), "visible", true)
            compare(hostAction.count, 0)
            click("sunshineRestartDialog:confirm")
            compare(hostAction.count, 1)
            compare(hostAction.signalArguments[0][0], "hostContinuePermissions")
        }

        function test_macPermissionsOpenSeparateSettingsWithoutRestart() {
            page.hostState = hostState(true, "running", "ready")
            click("hostOpenScreenRecording")
            click("hostOpenAccessibility")
            compare(hostAction.count, 2)
            compare(hostAction.signalArguments[0][0], "hostOpenScreenRecording")
            compare(hostAction.signalArguments[1][0], "hostOpenAccessibility")
            compare(settingsAction.count, 0)
            verify(!lookup("sunshineRestartDialog").visible)
        }

        function test_stoppedMac_onlyPermissionRetry() {
            page.hostState = hostState(true, "notReady")
            tryCompare(lookup("hostContinuePermissions"), "visible", true)
            tryCompare(lookup("hostRetry"), "visible", false)
            verify(!lookup("sunshineRestart").visible)
            click("hostContinuePermissions")
            compare(hostAction.count, 1)
            compare(hostAction.signalArguments[0][0], "hostContinuePermissions")
            compare(lookup("sunshineRestartDialog").visible, false)
        }

        function test_runningWindows_usesSettingsRestart() {
            page.hostState = hostState(false, "running", "ready")
            tryCompare(lookup("sunshineRestart"), "visible", true)
            verify(!lookup("hostContinuePermissions").visible)
            click("sunshineRestart")
            click("sunshineRestartDialog:confirm")
            compare(hostAction.count, 0)
            compare(settingsAction.count, 1)
            compare(settingsAction.signalArguments[0][0], "sunshineRestart")
            compare(settingsAction.signalArguments[0][1].session, "fixture")
        }
    }
}
