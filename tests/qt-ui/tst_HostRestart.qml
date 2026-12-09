import QtQuick 2.15
import QtQuick.Controls 2.15
import QtTest 1.2
import "../../desktop/app/qml/common" as Aurora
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

        function test_addressCopyUsesIconOnlyHover() {
            page.hostState = Object.assign(hostState(false, "running", "ready"), {
                lanAddress: "192.0.2.1", tailscaleAddress: "100.100.0.18"
            })
            wait(20)
            const addresses = ["hostCopyLan", "hostCopyTailnet"]
            for (const name of addresses) {
                const button = lookup(name)
                compare(button.hoverFill, Qt.rgba(0, 0, 0, 0))
                mousePress(button, button.width / 2, button.height / 2)
                verify(button.down, name)
                compare(button.background.color, Qt.rgba(0, 0, 0, 0))
                mouseRelease(button, button.width / 2, button.height / 2)
            }
            compare(hostAction.count, addresses.length)
            compare(hostAction.signalArguments[0][0], addresses[0])
            compare(hostAction.signalArguments[1][0], addresses[1])

            const lan = lookup(addresses[0])
            lan.forceActiveFocus(Qt.TabFocusReason)
            verify(lan.visualFocus)
            compare(lan.icon.color, Aurora.AuroraTheme.blue)
            compare(lan.background.border.width, 2)
        }

        function test_ipv6AddressCopy() {
            const state = hostState(false, "running", "ready")
            page.hostState = state
            const addresses = lookup("hostAddresses")
            const ipv6 = lookup("hostIpv6")
            const button = lookup("hostCopyIpv6")
            verify(!addresses.visible && !ipv6.visible && !button.visible)

            page.hostState = Object.assign({}, state, {ipv6Address: "2001:db8::56"})
            verify(addresses.visible && ipv6.visible && button.visible)
            compare(ipv6.label, "公网 IPv6")
            compare(ipv6.value, "2001:db8::56")
            compare(button.Accessible.name, "复制公网 IPv6 地址")
            click("hostCopyIpv6")
            compare(hostAction.count, 1)
            compare(hostAction.signalArguments[0][0], "hostCopyIpv6")

            page.hostState = Object.assign({}, state, {lanAddress: "192.0.2.1"})
            verify(addresses.visible && !ipv6.visible && !button.visible)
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
            wait(4650)
            compare(feedback.text, result.feedback)
            page.hostState = Object.assign({}, result, {feedback: "无法安装锁屏服务。", feedbackFailed: true, busy: false})
            compare(feedback.text, "无法安装锁屏服务。")
            tryCompare(feedback, "visible", false, 5300)
        }

        function test_runningMac_onlyCommonRestartAndConfirmation() {
            page.hostState = Object.assign(hostState(true, "running", "ready"), {permissionsGranted: true})
            tryCompare(lookup("hostPermissions"), "visible", false)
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
            verify(!lookup("sunshineRestartDialog").visible)
        }

        function test_macPermissionAppCanBeDraggedWithoutRestart() {
            page.hostState = Object.assign(hostState(true, "notReady"), {permissionAppDraggable: true})
            const source = lookup("hostPermissionAppDrag")
            tryCompare(source, "visible", true)
            mouseDrag(source, 26, source.height / 2, 75, 0)
            compare(hostAction.count, 1)
            compare(hostAction.signalArguments[0][0], "hostDragPermissionApp")
            verify(!lookup("sunshineRestartDialog").visible)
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
            verify(!lookup("sunshineRestart").visible)
            click("hostContinuePermissions")
            compare(hostAction.count, 1)
            compare(hostAction.signalArguments[0][0], "hostContinuePermissions")
            compare(lookup("sunshineRestartDialog").visible, false)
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
            tryCompare(lookup("sunshineRestart"), "visible", true)
            verify(!lookup("hostContinuePermissions").visible)
            click("sunshineRestart")
            click("sunshineRestartDialog:confirm")
            compare(hostAction.count, 0)
            compare(settingsAction.count, 1)
            compare(settingsAction.signalArguments[0][0], "sunshineRestart")
            compare(settingsAction.signalArguments[0][1].session, "fixture")
        }

        function test_serviceSettingsAndRestart() {
            const state = hostState(false, "running", "ready")
            state.serviceMode = true
            state.serviceInstalled = true
            state.serviceRestartAvailable = true
            state.provisionAvailable = true
            page.hostState = state
            tryCompare(lookup("sunshineCommon"), "visible", true)
            verify(!findChild(page, "hostRestartService"))
            verify(!lookup("hostProvisionService").visible)
            click("sunshineRestart")
            click("sunshineRestartDialog:confirm")
            compare(hostAction.count, 1)
            compare(hostAction.signalArguments[0][0], "hostRestart")

            verify(!findChild(page, "sunshineOpenAdvanced"))
            verify(!findChild(page, "sunshineBack"))
            tryCompare(lookup("sunshineCommon"), "visible", true)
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
