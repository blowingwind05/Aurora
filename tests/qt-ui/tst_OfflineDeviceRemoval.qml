// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../desktop/app/qml/shell" as Shell

Item {
    width: 800
    height: 580

    ListModel {
        id: catalog
        ListElement {
            deviceId: "peer"; displayName: "客厅电脑"; online: false; canConnect: false
            supportsPower: false; canQueryPower: false
            lanAddress: ""; tailscaleAddress: "100.100.0.56"; ipv6Address: ""; wallpaperUrl: ""
        }
    }
    Shell.AuroraMainWindow {
        id: shell
        visible: true
        deviceAccess: "ready"
        deviceModel: catalog
        deviceEpoch: 5
        reduceMotion: true
    }
    SignalSpy { id: removed; target: shell; signalName: "forgetDeviceRequested" }
    SignalSpy { id: links; target: shell; signalName: "moreRequested" }
    SignalSpy { id: power; target: shell; signalName: "devicePowerRequested" }

    TestCase {
        name: "OfflineDeviceRemoval"
        when: windowShown
        function test_confirm() {
            const card = findChild(shell.contentItem, "device-peer")
            const popup = findChild(shell, "devicePowerConfirmation")
            verify(card && popup)
            const trigger = findChild(card, "tools-peer")
            function open() {
                shell.confirmDevicePower(card, "forget", shell.deviceEpoch, trigger)
                tryCompare(popup, "opened", true)
                compare(popup.confirmation.label, "移除")
                compare(popup.confirmation.title, "要移除「客厅电脑」吗？")
            }
            open()
            const manage = findChild(popup.contentItem, "manageTailnetDevices")
            verify(manage.visible)
            manage.clicked()
            compare(links.count, 1)
            compare(links.signalArguments[0][0], "manage-tailnet-devices")
            compare(removed.count, 0)
            verify(popup.opened)
            popup.respond(false)
            tryCompare(popup, "visible", false)
            open()
            catalog.setProperty(0, "online", true)
            tryCompare(popup, "visible", false)
            catalog.setProperty(0, "online", false)
            open()
            shell.deviceEpoch++
            tryCompare(popup, "visible", false)
            compare(removed.count, 0)
            open()
            popup.respond(true)
            compare(removed.count, 1)
            compare(removed.signalArguments[0][0], "peer")
            compare(removed.signalArguments[0][1], 6)
            compare(power.count, 0)
            shell.hide()
        }
    }
}
