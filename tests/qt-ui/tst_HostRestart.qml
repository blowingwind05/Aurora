import QtQuick 2.15
import QtQuick.Controls 2.15
import QtTest 1.2
import "../../desktop/app/qml/pages/host" as Host

Item {
    id: root
    width: 950
    height: 740
    property int hostPageWidth: 950

    Host.HostPage { id: page; width: root.hostPageWidth; height: root.height; reduceMotion: true }
    SignalSpy { id: hostAction; target: page; signalName: "actionRequested" }
    SignalSpy { id: settingsAction; target: page; signalName: "hostSettingsRequested" }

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
                state.settings = {status: settingsStatus, session: "fixture", config: {values: {}}}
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
            const viewport = lookup("hostPageScroll")
            let ancestor = item.parent
            while (ancestor && ancestor !== viewport)
                ancestor = ancestor.parent
            if (ancestor === viewport) {
                const centerY = function() { return item.mapToItem(viewport, item.width / 2, item.height / 2).y }
                const y = centerY()
                if (y < 0 || y >= viewport.height) {
                    const start = viewport.originY
                    const end = start + Math.max(0, viewport.contentHeight - viewport.height)
                    viewport.contentY = Math.max(start, Math.min(end, viewport.contentY + y - viewport.height / 2))
                }
                tryVerify(function() { return centerY() >= 0 && centerY() < viewport.height }, 1000, name)
            }
            mouseClick(item)
        }

        function cleanup() {
            const dialog = lookup("hostSettingsRestartDialog")
            if (dialog.visible) dialog.close()
            const viewport = lookup("hostPageScroll")
            viewport.contentY = viewport.originY
            root.hostPageWidth = 950
            hostAction.clear()
            settingsAction.clear()
        }

        function test_settingsRoundTrip() {
            page.hostState = hostState(false, "running", "idle")
            tryCompare(settingsAction, "count", 1)
            compare(settingsAction.signalArguments[0][0], "hostSettingsLoad")
            const state = hostState(false, "running", "ready")
            state.settings.config.values = {sunshine_name: "Office", stream_audio: "enabled"}
            page.hostState = state
            compare(lookup("hostSettingsField:sunshine_name").text, "Office")
            click("hostSettingsField:stream_audio")
            tryCompare(settingsAction, "count", 2)
            const save = settingsAction.signalArguments[1]
            compare(save[0], "hostSettingsSave")
            compare(save[1].session, "fixture")
            compare(Object.keys(save[1].changes), ["stream_audio"])
            compare(save[1].changes.stream_audio, "disabled")
            state.settings.config.values.stream_audio = "disabled"
            state.settings.result = {id: save[1].id, saved: ["stream_audio"]}
            page.hostState = Object.assign({}, state, {settings: Object.assign({}, state.settings)})
            tryCompare(page, "hasUnfinishedSettings", false)
        }

        function test_lanDiagnostics_data() {
            const nic = "以太网 · Intel(R) Ethernet"
            return [
                {tag: "LAN and gateway", adapter: nic, ip: "10.0.0.121", gateway: "10.0.0.1",
                    expectedAdapter: nic, expectedLan: "10.0.0.121 · 网关 10.0.0.1"},
                {tag: "LAN only", adapter: nic, ip: "10.0.0.121", gateway: "",
                    expectedAdapter: nic, expectedLan: "10.0.0.121"},
                {tag: "gateway only", adapter: nic, ip: "", gateway: "10.0.0.1",
                    expectedAdapter: nic, expectedLan: "网关 10.0.0.1"},
                {tag: "disconnected", adapter: "", ip: "", gateway: "",
                    expectedAdapter: "未检测到", expectedLan: "未连接"}
            ]
        }

        function test_lanDiagnostics(data) {
            page.hostState = Object.assign(hostState(false, "disabled"), {
                allowed: false, networkAdapter: data.adapter, lanIp: data.ip, defaultGateway: data.gateway
            })
            verify(lookup("hostNetworkInfo").visible)
            const adapter = lookup("hostNetworkAdapter")
            compare(adapter.label, "活动网卡")
            compare(adapter.value, data.expectedAdapter)
            const lan = lookup("hostLanGateway")
            compare(lan.label, "局域网 / 网关")
            compare(lan.value, data.expectedLan)
        }

        function test_tailscaleDiagnostics_data() {
            return [
                {tag: "disconnected", adapter: "未启动", ip: "", expectedIp: "—"},
                {tag: "embedded", adapter: "内置组网（无虚拟网卡）", ip: "100.107.223.82", expectedIp: "100.107.223.82"},
                {tag: "system", adapter: "Tailscale Tunnel", ip: "100.100.0.18", expectedIp: "100.100.0.18"}
            ]
        }

        function test_tailscaleDiagnostics(data) {
            page.hostState = Object.assign(hostState(false, "disabled"), {
                allowed: false, tailscaleAdapter: data.adapter, tailscaleIp: data.ip
            })
            const adapter = lookup("hostTailscaleAdapter")
            compare(adapter.label, "Tailscale 网卡")
            compare(adapter.value, data.adapter)
            const ip = lookup("hostTailscaleIp")
            compare(ip.label, "Tailscale IP")
            compare(ip.value, data.expectedIp)
        }

        function test_publicIpv6Layout() {
            const address = "2001:db8:ffff:ffff:ffff:ffff:ffff:ffff"
            const state = Object.assign(hostState(false, "disabled"), {allowed: false})
            page.hostState = Object.assign({}, state, {ipv6Address: address})
            const network = lookup("hostNetworkInfo")
            const grid = lookup("hostNetworkGrid")
            const ipv6 = lookup("hostIpv6")

            verify(ipv6.visible)
            compare(ipv6.label, "公网 IPv6")
            compare(ipv6.value, address)
            compare(grid.columns, 2)
            tryVerify(function() { return grid.width > 0 && ipv6.width === grid.width })
            compare(ipv6.x, 0)
            const wideHeight = ipv6.height

            root.hostPageWidth = 240
            tryCompare(grid, "columns", 1)
            tryVerify(function() { return ipv6.width === grid.width && ipv6.height > wideHeight })
            const expandedHeight = grid.height

            page.hostState = state
            verify(network.visible && !ipv6.visible)
            tryVerify(function() { return grid.height < expandedHeight })
            page.hostState = Object.assign({}, state, {available: false})
            verify(!network.visible)
        }

        function test_networkDiagnosticsAreReadOnly() {
            page.hostState = Object.assign(hostState(false, "running", "ready"), {
                lanIp: "10.0.0.121", tailscaleIp: "100.107.223.82", ipv6Address: "2001:db8::56"
            })
            const network = lookup("hostNetworkInfo")
            verify(network.visible)
            const descendants = [network]
            while (descendants.length) {
                const item = descendants.pop()
                verify(!(item instanceof AbstractButton), item.objectName)
                for (const child of item.children)
                    descendants.push(child)
            }
        }

        function test_detectionFeedbackShowsOncePerResult() {
            const result = hostState(false, "running", "ready")
            result.refreshFeedback = "检测完成，本机被控正在运行。"
            result.refreshRevision = 1
            page.hostState = result

            const feedback = lookup("refreshFeedback")
            tryCompare(feedback, "visible", true)
            tryCompare(feedback, "visible", false, 5300)
            page.hostState = Object.assign({}, result, {lanAddress: "192.0.2.1"})
            wait(100)
            compare(feedback.visible, false)

            page.hostState = Object.assign({}, result, {refreshRevision: 2})
            tryCompare(feedback, "visible", true)
            compare(feedback.text, result.refreshFeedback)
        }

        function test_hostActionFeedbackExpires() {
            const result = hostState(false, "running", "ready")
            page.hostState = Object.assign(result, {feedback: "正在安装锁屏服务…", busy: true})
            const feedback = lookup("hostFeedback")
            verify(feedback.visible)
            compare(feedback.text, result.feedback)
            tryCompare(feedback, "visible", false, 5300)
            page.hostState = Object.assign({}, result, {feedback: "无法安装锁屏服务。", feedbackFailed: true, busy: false})
            compare(feedback.text, "无法安装锁屏服务。")
            tryCompare(feedback, "visible", false, 5300)
        }

        function test_runningMac_onlyCommonRestartAndConfirmation() {
            page.hostState = Object.assign(hostState(true, "running", "ready"), {permissionsGranted: true})
            tryCompare(lookup("hostPermissions"), "visible", false)
            tryCompare(lookup("hostSettingsRestart"), "visible", true)
            tryCompare(lookup("hostContinuePermissions"), "visible", false)
            click("hostSettingsRestart")
            tryCompare(lookup("hostSettingsRestartDialog"), "visible", true)
            compare(hostAction.count, 0)
            click("hostSettingsRestartDialog:cancel")
            compare(hostAction.count, 0)
            click("hostSettingsRestart")
            click("hostSettingsRestartDialog:confirm")
            compare(hostAction.count, 1)
            compare(hostAction.signalArguments[0][0], "hostContinuePermissions")
            compare(settingsAction.count, 0)
        }

        function test_runningMac_fallbackUntilSettingsAreReady() {
            page.hostState = hostState(true, "running", "loading")
            tryCompare(lookup("hostSettingsRestart"), "visible", false)
            tryCompare(lookup("hostContinuePermissions"), "visible", true)
            click("hostContinuePermissions")
            tryCompare(lookup("hostSettingsRestartDialog"), "visible", true)
            compare(hostAction.count, 0)
            click("hostSettingsRestartDialog:confirm")
            compare(hostAction.count, 1)
            compare(hostAction.signalArguments[0][0], "hostContinuePermissions")
        }

        function test_macPermissionsOpenSeparateSettingsWithoutRestart() {
            page.hostState = Object.assign(hostState(true, "starting"), {busy: true, accessibilityGranted: true})
            compare(lookup("hostPermissionProgress").text, "已授权 1 / 2")
            compare(lookup("hostOpenScreenRecordingStatus").text, "未授权")
            compare(lookup("hostOpenAccessibilityStatus").text, "已授权")
            verify(lookup("hostOpenScreenRecordingAction").visible)
            verify(!lookup("hostOpenAccessibilityAction").visible)
            click("hostOpenScreenRecording")
            click("hostOpenAccessibility")
            compare(hostAction.count, 2)
            compare(hostAction.signalArguments[0][0], "hostOpenScreenRecording")
            compare(hostAction.signalArguments[1][0], "hostOpenAccessibility")
            compare(settingsAction.count, 0)
            verify(!lookup("hostSettingsRestartDialog").visible)
        }

        function test_macPermissionAppCanBeDraggedWithoutRestart() {
            page.hostState = Object.assign(hostState(true, "notReady"), {permissionAppDraggable: true})
            const source = lookup("hostPermissionAppDrag")
            tryCompare(source, "visible", true)
            mouseDrag(source, 26, source.height / 2, 75, 0)
            compare(hostAction.count, 1)
            compare(hostAction.signalArguments[0][0], "hostDragPermissionApp")
            verify(!lookup("hostSettingsRestartDialog").visible)
        }

        function test_macPermissionGuideClosesOnGrantAndReappearsOnRevocation() {
            const running = hostState(true, "running", "ready")
            page.hostState = running
            tryCompare(lookup("hostPermissions"), "visible", true)
            const recording = lookup("hostOpenScreenRecordingStatus")
            const accessibility = lookup("hostOpenAccessibilityStatus")
            compare(recording.text, "未授权")
            compare(accessibility.text, "未授权")
            page.hostState = Object.assign({}, running, {
                permissionsGranted: true,
                screenRecordingGranted: true,
                accessibilityGranted: true,
                permissionsFeedback: "被控服务已启动。"
            })
            tryCompare(lookup("hostPermissions"), "visible", false)
            verify(!recording.visible && !accessibility.visible)
            page.hostState = Object.assign({}, page.hostState, {
                permissionsGranted: false,
                accessibilityGranted: false
            })
            tryCompare(lookup("hostPermissions"), "visible", true)
            compare(recording.text, "已授权")
            compare(accessibility.text, "未授权")
            compare(hostAction.count, 0)
        }

        function test_stoppedMac_onlyPermissionRetry() {
            page.hostState = hostState(true, "notReady")
            tryCompare(lookup("hostContinuePermissions"), "visible", true)
            tryCompare(lookup("hostRetry"), "visible", false)
            verify(!lookup("hostSettingsRestart").visible)
            click("hostContinuePermissions")
            compare(hostAction.count, 1)
            compare(hostAction.signalArguments[0][0], "hostContinuePermissions")
            compare(lookup("hostSettingsRestartDialog").visible, false)
        }

        function test_serviceInstallationRetryAfterFailure() {
            const state = hostState(false, "disabled")
            page.hostState = state
            verify(!lookup("hostProvisionService").visible)
            state.provisionRetryAvailable = true
            page.hostState = Object.assign({}, state)
            compare(lookup("hostProvisionService").text, "重试安装被控服务")
            verify(lookup("hostProvisionService").primary)
            click("hostProvisionService")
            compare(hostAction.count, 1)
            compare(hostAction.signalArguments[0][0], "hostProvisionRetry")
            verify(!lookup("hostProvisionDialog").visible)
        }

        function test_macWithPermissionsCanRetryStartupFromHostCard() {
            page.hostState = Object.assign(hostState(true, "notReady"), {permissionsGranted: true})
            tryCompare(lookup("hostPermissions"), "visible", false)
            click("hostRetry")
            compare(hostAction.count, 1)
            compare(hostAction.signalArguments[0][0], "hostRetry")
        }

        function test_serviceInstallationRequiresExplicitMigrationConsent() {
            const state = hostState(false, "disabled")
            state.provisionAvailable = true
            state.provisionMigrationAvailable = true
            page.hostState = state
            const action = lookup("hostProvisionService")
            const dialog = lookup("hostProvisionDialog")

            tryCompare(action, "visible", true)
            click("hostProvisionService")
            tryCompare(dialog, "visible", true)
            compare(hostAction.count, 1)
            compare(hostAction.signalArguments[0][0], "hostProvisionCheckMigration")
            click("hostProvisionDialog:cancel")
            tryCompare(dialog, "visible", false)
            compare(hostAction.count, 1)

            click("hostProvisionService")
            tryCompare(dialog, "visible", true)
            click("hostProvisionDialog:option")
            click("hostProvisionDialog:confirm")
            tryCompare(dialog, "visible", false)
            compare(hostAction.signalArguments[2][0], "hostProvisionMigrate")

            click("hostProvisionService")
            tryCompare(dialog, "visible", true)
            click("hostProvisionDialog:confirm")
            compare(hostAction.signalArguments[4][0], "hostProvisionInstall")
        }

        function test_runningWindows_usesSettingsRestart() {
            page.hostState = hostState(false, "running", "ready")
            tryCompare(lookup("hostSettingsRestart"), "visible", true)
            verify(!lookup("hostContinuePermissions").visible)
            click("hostSettingsRestart")
            click("hostSettingsRestartDialog:confirm")
            compare(hostAction.count, 0)
            compare(settingsAction.count, 1)
            compare(settingsAction.signalArguments[0][0], "hostSettingsRestart")
            compare(settingsAction.signalArguments[0][1].session, "fixture")
        }

        function test_serviceSettingsAndRestart() {
            const state = hostState(false, "running", "ready")
            state.serviceMode = true
            state.serviceInstalled = true
            state.serviceRestartAvailable = true
            state.provisionAvailable = true
            page.hostState = state
            tryCompare(lookup("hostSettingsCommon"), "visible", true)
            verify(!findChild(page, "hostRestartService"))
            verify(!lookup("hostProvisionService").visible)
            click("hostSettingsRestart")
            click("hostSettingsRestartDialog:confirm")
            compare(hostAction.count, 1)
            compare(hostAction.signalArguments[0][0], "hostRestart")

            verify(!findChild(page, "hostSettingsOpenAdvanced"))
            verify(!findChild(page, "hostSettingsBack"))
            tryCompare(lookup("hostSettingsCommon"), "visible", true)
        }

        function test_serviceProvisionAction_data() {
            return [
                {tag: "installed hides provision", serviceMode: true, installed: true, visible: false},
                {tag: "missing shows install", serviceMode: true, installed: false, visible: true},
                {tag: "legacy installed hides provision", serviceMode: true, visible: false},
                {tag: "legacy missing shows install", serviceMode: false, visible: true}
            ]
        }

        function test_serviceProvisionAction(data) {
            const state = hostState(false, "disabled")
            state.serviceMode = data.serviceMode
            state.provisionAvailable = true
            if (data.installed !== undefined)
                state.serviceInstalled = data.installed
            page.hostState = state

            const action = lookup("hostProvisionService")
            tryCompare(action, "visible", data.visible)
            if (!data.visible)
                return
            compare(action.text, "安装被控服务")
            compare(action.primary, true)
            click("hostProvisionService")
            const confirm = lookup("hostProvisionDialog:confirm")
            tryCompare(confirm, "visible", true)
            compare(confirm.danger, false)
            click("hostProvisionDialog:confirm")
            compare(hostAction.signalArguments[hostAction.count - 1][0], "hostProvisionInstall")
        }
    }
}
