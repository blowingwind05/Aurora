// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import QtQuick.Controls 2.15
import "../../desktop/app/qml/common" as Aurora
import "../../desktop/app/qml/pages/devices" as Devices
import "../../desktop/app/qml/pages/host" as Host
import "../../desktop/app/qml/pages/tailscale" as Tailscale
import "../../desktop/app/qml/shell" as Shell

Item {
    id: scene
    width: 720
    height: 440

    Shell.AuroraSidebar {
        id: sidebar
        width: 184
        height: scene.height
        accountName: "Chengjin Zhou"
        accountSubtitle: "GitHub"
    }

    Host.HostSettingsInput {
        id: hostName
        x: 220
        y: 12
        width: 235
        height: 34
        placeholderText: "系统名称"
    }

    Devices.DeviceCard {
        id: card
        x: 220
        y: 80
        width: 340
        deviceId: "fixture"
        displayName: "MacBook"
        enabledTools: ["files", "terminal", "ports"]
        online: true
        canConnect: true
        lanAddress: ""
        tailscaleAddress: ""
        wallpaperUrl: ""
        defaultWallpaper: Aurora.AuroraTheme.desktopAsset("Wallpapers/mountain-valley.webp")
    }

    Component {
        id: tailscaleAccount
        Tailscale.TailscaleAccountPage {
            width: 520
            height: 420
        }
    }

    TestCase {
        name: "DesktopVisualStates"
        when: windowShown

        function test_hostNameAlignment() {
            compare(hostName.verticalAlignment, TextInput.AlignVCenter)
            compare(hostName.topPadding, hostName.bottomPadding)
            mouseClick(hostName)
            verify(hostName.activeFocus)
            compare(hostName.background.border.width, 2)
        }

        function test_accountHoverAndKeyboardFocus() {
            const account = findChild(sidebar, "navAccount")
            const title = findChild(account, "navAccountTitle")
            verify(!title.truncated)
            mouseMove(scene, 700, 420)
            tryCompare(account, "hovered", false)
            mouseMove(account, 20, 24)
            tryCompare(account, "hovered", true)
            compare(account.background.color, Aurora.AuroraTheme.hover)
            verify(!account.visualFocus)
            mouseClick(hostName)
            account.forceActiveFocus(Qt.TabFocusReason)
            verify(account.visualFocus)
            sidebar.accountName = "A much longer Tailscale account name"
            tryCompare(title, "truncated", true)
            compare(account.hint, sidebar.accountName + " · GitHub")
            sidebar.accountName = "Chengjin Zhou"
        }

        function test_deviceToolbar_data() {
            return [{tag: "normal", width: 340}, {tag: "compact", width: 245}]
        }

        function test_deviceToolbar(data) {
            card.width = data.width
            const more = findChild(card, "tools-fixture")
            const columns = more.parent.parent.children.filter(item => item.height === more.parent.height && item.width > 0)
            compare(columns.length, 4)
            const labels = ["文件传输", "终端", "端口映射", "更多工具"]
            for (let i = 0; i < columns.length; ++i) {
                const button = columns[i].children.find(item => item.text === labels[i])
                verify(button && button.icon.source.toString())
                compare(button.enabled, i === 3)
                compare(button.display, card.compactTools ? AbstractButton.TextUnderIcon : AbstractButton.TextBesideIcon)
                compare(columns[i].width, more.parent.parent.width / 4)
            }
            card.width = 340
        }

        function test_deviceNameUsesThemeTypography() {
            const name = findChild(card, "deviceName-fixture")
            verify(name !== null)
            compare(name.font.family, Aurora.AuroraTheme.font)
            compare(name.font.weight, Aurora.AuroraTheme.emphasisWeight)
        }

        function test_tailscaleAccountOmitsConnectionHelp() {
            const page = createTemporaryObject(tailscaleAccount, scene, {
                account: { state: "Connected", mode: "embedded", supportsEmbedded: true }
            })
            verify(page !== null)
            verify(findChild(page, "tailscaleRuntimeCard") !== null)
            verify(findChild(page, "tailscaleIdentityCard") !== null)
            compare(findChild(page, "tailscaleHelp"), null)
        }

        function test_wallpaperFallbackAndHover() {
            const layer = findChild(card, "deviceWallpaper-fixture")
            const fallback = layer.children[0]
            tryCompare(fallback, "status", Image.Ready)
            mouseMove(scene, 700, 420)
            tryCompare(layer, "scale", 1)
            mouseMove(card, 160, 70)
            tryCompare(layer, "scale", 1.04)
            mouseMove(scene, 700, 420)
            tryCompare(layer, "scale", 1)
            card.online = false
            mouseMove(card, 160, 70)
            compare(layer.scale, 1)
            compare(fallback.status, Image.Ready)
        }
    }
}
