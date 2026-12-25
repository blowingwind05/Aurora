// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../desktop/app/qml/common" as Aurora

Item {
    width: 560
    height: 540

    ListModel {
        id: catalog
        ListElement {
            deviceId: "test-device"
            displayName: "Fixture"
            online: true
            canConnect: true
            supportsPower: false
            canQueryPower: false
            lanAddress: "192.0.2.10"
            tailscaleAddress: ""
            ipv6Address: ""
            wallpaperUrl: ""
        }
    }

    Loader {
        id: devices
        anchors.fill: parent
    }

    SignalSpy {
        id: confirmation
        target: devices.item
        signalName: "powerConfirmationRequested"
    }

    TestCase {
        name: "DevicePower"
        when: windowShown

        function openMenu(card) {
            const button = findChild(card, "tools-test-device")
            const menu = findChild(button, "deviceMenu-test-device")
            mouseClick(button)
            tryCompare(menu, "opened", true)
            return menu
        }

        function test_previewCardsCannotBeUsedBeforeDiscovery() {
            devices.setSource(Qt.resolvedUrl("../../desktop/app/qml/pages/devices/DevicesPage.qml"), {
                deviceModel: catalog, accessState: "preview", deviceEpoch: 3
            })
            tryCompare(devices, "status", Loader.Ready)
            const card = findChild(devices.item, "device-test-device")
            verify(card.visible && !card.enabled)
            verify(!findChild(card, "tools-test-device").enabled)
            compare(card.deviceEpoch, -1)
            devices.item.accessState = "ready"
            tryVerify(function() { return findChild(devices.item, "device-test-device").enabled })
            devices.source = ""
        }

        function test_catalogUpdatesAndReasons() {
            devices.setSource(Qt.resolvedUrl("../../desktop/app/qml/pages/devices/DevicesPage.qml"), {
                deviceModel: catalog, accessState: "ready", deviceEpoch: 3
            })
            tryCompare(devices, "status", Loader.Ready)
            const page = devices.item
            const card = findChild(page, "device-test-device")
            const menu = openMenu(card)
            const lock = findChild(menu, "lock-test-device")
            const restart = findChild(menu, "restart-test-device")
            const shutdown = findChild(menu, "shutdown-test-device")
            const reason = findChild(menu, "powerUnavailable-test-device")
            const copyAddress = findChild(menu, "copyAddresses-test-device")
            // Make the platform's window text resemble the disabled color.
            menu.palette.windowText = Aurora.AuroraTheme.disabled

            compare(lock.enabled, false)
            compare(restart.enabled, false)
            compare(shutdown.enabled, false)
            compare(restart.contentItem.children[1].color, Aurora.AuroraTheme.disabled)
            verify(reason.visible)
            compare(reason.text, "被控端未声明支持远程电源操作。")
            mouseClick(restart)
            compare(confirmation.count, 0)

            catalog.setProperty(0, "canConnect", false)
            tryCompare(reason, "text", "未发现可用的被控服务。")
            catalog.setProperty(0, "online", false)
            tryCompare(reason, "text", "设备离线。")
            const forget = findChild(menu, "forget-test-device")
            tryCompare(forget, "visible", true)
            compare(forget.text, "移除设备")
            compare(forget.icon.color, Aurora.AuroraTheme.danger)
            compare(reason.visible, false)
            mouseClick(forget)
            tryCompare(confirmation, "count", 1)
            compare(confirmation.signalArguments[0][1], "forget")
            compare(confirmation.signalArguments[0][2], 3)
            confirmation.clear()
            openMenu(card)
            catalog.set(0, { online: true, canConnect: true, supportsPower: true })
            tryCompare(restart, "enabled", true)
            compare(forget.visible, false)
            catalog.setProperty(0, "supportsPower", false)
            tryCompare(restart, "enabled", false)
            catalog.setProperty(0, "canQueryPower", true)
            tryCompare(restart, "enabled", true)
            compare(shutdown.enabled, true)
            compare(reason.visible, false)
            compare(restart.contentItem.children[1].color, Aurora.AuroraTheme.ink)
            compare(shutdown.contentItem.children[1].color, Aurora.AuroraTheme.ink)
            compare(copyAddress.contentItem.children[1].color, Aurora.AuroraTheme.ink)
            compare(shutdown.contentItem.children[0].icon.color, Aurora.AuroraTheme.ink)

            if (!menu.opened)
                openMenu(card)
            mouseClick(shutdown)
            tryCompare(confirmation, "count", 1)
            compare(confirmation.signalArguments[0][0], card)
            compare(confirmation.signalArguments[0][1], "shutdown")
            compare(confirmation.signalArguments[0][2], 3)

            openMenu(card)
            mouseClick(restart, restart.leftPadding + restart.icon.width / 2, restart.height / 2)
            tryCompare(confirmation, "count", 2)
            compare(confirmation.signalArguments[1][1], "restart")
            openMenu(card)
            compare(lock.text, "锁屏")
            verify(lock.icon.source.toString().endsWith("/lock.svg"))
            mouseClick(lock)
            tryCompare(confirmation, "count", 3)
            compare(confirmation.signalArguments[2][1], "lock")

            page.deviceEpoch = -1
            openMenu(card)
            compare(lock.enabled, false)
            compare(restart.enabled, false)
            compare(shutdown.enabled, false)
            compare(reason.text, "设备列表状态已失效，请刷新。")
            menu.close()
        }

        function test_copyAddresses() {
            devices.setSource(Qt.resolvedUrl("../../desktop/app/qml/pages/devices/DevicesPage.qml"), {
                deviceModel: catalog, accessState: "ready", deviceEpoch: 3
            })
            tryCompare(devices, "status", Loader.Ready)
            const card = findChild(devices.item, "device-test-device")
            const copied = createTemporaryQmlObject('import QtTest 1.2; SignalSpy { signalName: "copyRequested" }', card)
            copied.target = card
            catalog.set(0, {lanAddress: "", tailscaleAddress: "", ipv6Address: ""})
            const menu = openMenu(card)
            const rootPanel = findChild(menu, "deviceToolsRoot-test-device")
            const subPanel = findChild(menu, "addressMenu-test-device")
            const entry = findChild(menu, "copyAddresses-test-device")
            const back = findChild(menu, "copyAddressBack-test-device")
            const separator = findChild(menu, "copyAddressSeparator-test-device")
            const autoUnlock = findChild(menu, "autoUnlock-test-device")
            verify(!entry.visible && !separator.visible)
            compare(autoUnlock.text, "自动解锁")
            compare(autoUnlock.icon.source, Aurora.AuroraTheme.icon("key-round"))

            const cases = [
                ["lanAddress", "192.0.2.10", "copyLan", "局域网地址"],
                ["tailscaleAddress", "100.64.1.10", "copyTailnet", "Tailscale 地址"],
                ["ipv6Address", "2001:db8::56", "copyIpv6", "IPv6 地址"]
            ]
            for (let index = 0; index < cases.length; ++index) {
                if (!menu.opened)
                    openMenu(card)
                const [role, address, name, label] = cases[index]
                catalog.setProperty(0, role, address)
                verify(entry.visible && separator.visible)
                compare(entry.text, "复制 IP 地址")
                compare(entry.icon.source, Aurora.AuroraTheme.icon("copy"))
                compare(entry.trailingIcon, Aurora.AuroraTheme.icon("chevron-right"))
                verify(rootPanel.visible && !subPanel.visible)

                if (index === 2) {
                    keyClick(Qt.Key_Down)
                    tryCompare(entry, "activeFocus", true)
                    keyClick(Qt.Key_Right)
                } else {
                    mouseClick(entry)
                }
                tryCompare(subPanel, "visible", true)
                verify(!rootPanel.visible)
                verify(menu.opened)
                compare(back.text, "复制 IP 地址")

                // Return to root via back button / Esc / Left arrow without closing the menu.
                if (index === 0)
                    mouseClick(back)
                else if (index === 1)
                    keyClick(Qt.Key_Escape)
                else
                    keyClick(Qt.Key_Left)
                tryCompare(rootPanel, "visible", true)
                verify(!subPanel.visible)
                verify(menu.opened)
                tryCompare(entry, "activeFocus", true)

                // Re-enter copy panel and copy the address.
                if (index === 2)
                    keyClick(Qt.Key_Right)
                else
                    mouseClick(entry)
                tryCompare(subPanel, "visible", true)

                const copy = findChild(subPanel, name + "-test-device")
                compare(copy.text, label)
                compare(copy.icon.source, Aurora.AuroraTheme.icon("copy"))
                for (let item = 0; item < cases.length; ++item)
                    compare(findChild(subPanel, cases[item][2] + "-test-device").visible, item === index)
                if (index === 2) {
                    keyClick(Qt.Key_Down)
                    tryCompare(copy, "activeFocus", true)
                    keyClick(Qt.Key_Space)
                } else {
                    mouseClick(copy)
                }
                tryCompare(copied, "count", index + 1)
                compare(copied.signalArguments[index][0], address)
                tryCompare(menu, "opened", false)
                catalog.setProperty(0, role, "")
            }
            catalog.setProperty(0, "lanAddress", "192.0.2.10")
        }

        function test_deviceActionFailureExpiresAndCanShowAgain() {
            devices.source = ""
            devices.setSource(Qt.resolvedUrl("../../desktop/app/qml/pages/devices/DevicesPage.qml"), {
                deviceModel: catalog, accessState: "ready", deviceEpoch: 3, reduceMotion: true
            })
            tryCompare(devices, "status", Loader.Ready)
            const page = devices.item
            const feedback = findChild(page, "refreshFeedback")
            page.refreshFailed = true
            page.refreshFeedback = "无法重新启动这台设备。"
            page.refreshRevision = 1
            tryCompare(feedback, "visible", true)
            compare(feedback.text, page.refreshFeedback)
            tryCompare(feedback, "visible", false, 5300)
            page.refreshRevision = 2
            tryCompare(feedback, "visible", true)
        }
    }
}
