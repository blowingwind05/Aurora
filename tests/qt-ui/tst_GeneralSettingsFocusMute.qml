// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../desktop/app/qml/pages" as Pages

Item {
    width: 880
    height: 620

    Pages.GeneralSettingsPage { id: page; anchors.fill: parent }
    SignalSpy { id: requests; target: page; signalName: "muteOnFocusLossRequested" }

    TestCase {
        name: "GeneralSettingsFocusMute"
        when: windowShown

        function init() {
            page.preferences = {closeToTray: true, startupEnabled: true, startupAvailable: true,
                                trayAvailable: true, sleepMode: "System", muteOnFocusLoss: false}
            page.updating = false
            requests.clear()
        }

        function test_switchWaitsForSavedPreference() {
            const control = findChild(page, "muteOnFocusLossSwitch")
            verify(control && control.enabled)
            compare(control.checked, false)

            mouseClick(control)
            compare(requests.count, 1)
            compare(requests.signalArguments[0][0], true)
            compare(control.checked, false)

            page.preferences = Object.assign({}, page.preferences, {muteOnFocusLoss: true})
            compare(control.checked, true)
            mouseClick(control)
            compare(requests.count, 2)
            compare(requests.signalArguments[1][0], false)
            compare(control.checked, true)
        }

        function test_switchIsDisabledWhileSaving() {
            const control = findChild(page, "muteOnFocusLossSwitch")
            page.updating = true
            compare(control.enabled, false)
            mouseClick(control)
            compare(requests.count, 0)
        }
    }
}
