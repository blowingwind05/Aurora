// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../desktop/app/qml/stream" as Stream

Item {
    width: 750
    height: 390

    Stream.MacConnectionStage {
        id: connection
        anchors.fill: parent
        deviceName: "测试主机"
        reduceMotion: true
    }

    Stream.MacStreamControls {
        id: menu
        visible: false
        x: 12
        y: 8
    }

    SignalSpy { id: cancel; target: connection; signalName: "cancelRequested" }
    SignalSpy { id: retry; target: connection; signalName: "retryRequested" }
    SignalSpy { id: quitPrevious; target: connection; signalName: "quitPreviousRequested" }
    SignalSpy { id: page; target: menu; signalName: "controlPageOpened" }
    SignalSpy { id: fullscreen; target: menu; signalName: "toggleFullscreenRequested" }
    SignalSpy { id: details; target: menu; signalName: "connectionDetailsRequested" }
    SignalSpy { id: password; target: menu; signalName: "manageUnlockPasswordRequested" }
    SignalSpy { id: restoreOpener; target: menu; signalName: "restorePasswordOpener" }
    SignalSpy { id: disconnect; target: menu; signalName: "disconnectRequested" }
    SignalSpy { id: settings; target: menu; signalName: "settingRequested" }

    TestCase {
        name: "MacStreamChrome"
        when: windowShown

        function click(root, name) {
            var item = findChild(root, name)
            verify(item && item.visible && item.enabled, name)
            mouseClick(item)
            return item
        }

        function startSettings() {
            connection.visible = false
            menu.visible = true
            menu.controlState = {
                preferences: {resolution: "1920x1080", fps: "60", bitrate: "20000", hdr: "off",
                              "video-codec": "auto"},
                settingsWritable: true, bitrateWritable: true, canReconfigure: true
            }
            click(menu, "controlPage:quality")
        }

        function finishSettings() {
            menu.visible = false
            menu.controlState = ({})
            connection.visible = true
            page.clear()
        }

        function test_liveQualityControls() {
            startSettings()
            settings.clear()
            verify(!findChild(menu, "codecSelect"))
            verify(!findChild(menu, "hdr").enabled)
            click(menu, "adaptiveBitrate")
            compare(Array.from(settings.signalArguments[0]), ["adaptive-bitrate", "off"])
            menu.controlState = Object.assign({}, menu.controlState, {companion: {adaptiveBitrateEnabled: false}})
            compare(findChild(menu, "adaptiveBitrate").Accessible.checked, false)
            finishSettings()
        }

        function test_bitrateReply_data() {
            return [{tag: "confirmed", success: true}, {tag: "rejected", success: false}]
        }

        function test_floatingBallControl() {
            connection.visible = false
            menu.visible = true
            menu.showControlPage("")
            settings.clear()
            compare(click(menu, "controlPage:controls").text, "控件")
            const floatingBall = findChild(menu, "floatingBallSwitch")
            compare(floatingBall.text, "显示悬浮球")
            verify(floatingBall.Accessible.checked)
            const topBar = findChild(menu, "topBarRevealSwitch")
            verify(topBar.visible && topBar.Accessible.checked)
            mouseClick(floatingBall)
            compare(settings.count, 1)
            compare(Array.from(settings.signalArguments[0]), ["fullscreen-floating-ball", "off"])

            menu.controlState = {companion: {fullScreenFloatingBall: false, floatingBallFeedback: "保存失败"}}
            verify(!floatingBall.Accessible.checked)
            compare(menu.session.floatingBallFeedback, "保存失败")
            mouseClick(floatingBall)
            compare(settings.count, 2)
            compare(Array.from(settings.signalArguments[1]), ["fullscreen-floating-ball", "on"])
            mouseClick(topBar)
            compare(Array.from(settings.signalArguments[2]), ["fullscreen-top-bar-reveal", "off"])
            menu.controlState = {companion: {fullScreenTopBarReveal: false}}
            verify(!topBar.Accessible.checked)
            mouseClick(topBar)
            compare(Array.from(settings.signalArguments[3]), ["fullscreen-top-bar-reveal", "on"])
            finishSettings()
        }

        function test_bitrateReply(data) {
            startSettings()
            const slider = findChild(menu, "bitrateSlider")
            const field = slider.parent
            compare(slider.to, 150000)
            const confirmed = slider.value
            const initial = menu.controlState
            let requests = 0
            let submitted = 0
            function receive(kbps) {
                ++requests
                submitted = kbps
                menu.controlState = Object.assign({}, initial, {
                    pendingPreferences: {bitrate: String(kbps)}, videoSettingsPending: true, bitratePending: true})
            }
            menu.bitrateRequested.connect(receive)
            mousePress(slider, slider.handle.x + slider.handle.width / 2, slider.height / 2)
            mouseMove(slider, slider.width * 0.8, slider.height / 2)
            const dragged = slider.value
            verify(dragged > confirmed)
            compare(field.displayed, dragged)
            const thumb = [], readout = []
            function trackThumb() { thumb.push(slider.value) }
            function trackReadout() { readout.push(field.displayed) }
            slider.valueChanged.connect(trackThumb)
            field.displayedChanged.connect(trackReadout)
            mouseRelease(slider, slider.width * 0.8, slider.height / 2)
            compare(submitted, dragged)
            compare(slider.enabled, true)
            compare(field.displayed, dragged)
            verify(slider.Accessible.description.length > 0)
            compare(requests, 1)
            menu.controlState = Object.assign({}, initial, data.success
                ? {preferences: Object.assign({}, initial.preferences, {bitrate: String(submitted)})}
                : {bitrateError: "编码器拒绝更改"})
            tryCompare(slider, "enabled", true)
            wait(20)
            compare(thumb, data.success ? [] : [confirmed])
            compare(readout, data.success ? [] : [confirmed])
            compare(findChild(field, "bitrateError").text, data.success ? "" : "编码器拒绝更改")
            menu.bitrateRequested.disconnect(receive)
            finishSettings()
        }

        function test_pendingPreferenceContract() {
            startSettings()
            const initial = menu.controlState
            const cases = [
                ["resolution", "2560x1440", "resolutionSelect", "1440p"]
            ]
            for (const [key, value, name, expected] of cases) {
                const pending = {}
                pending[key] = value
                menu.controlState = Object.assign({}, initial, {pendingPreferences: pending, videoSettingsPending: true})
                const control = findChild(menu, name)
                compare(control.enabled, true)
                compare(control.displayText, expected)
                menu.controlState = Object.assign({}, initial, {videoSettingsErrorKey: key, videoSettingsMessage: "应用受限"})
                compare(findChild(menu, key + "Error").text, "应用受限")
                verify(control.enabled)
            }
            finishSettings()
        }

        function test_keyboardBitrateWithLegacyPublisher() {
            startSettings()
            const initial = menu.controlState
            const slider = findChild(menu, "bitrateSlider")
            function receive(kbps) {
                compare(kbps, 20500)
                menu.controlState = Object.assign({}, initial, {bitratePending: true})
            }
            menu.bitrateRequested.connect(receive)
            slider.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Right)
            compare(slider.value, 20500)
            wait(20)
            compare(slider.value, 20500)
            compare(slider.enabled, true)
            menu.controlState = Object.assign({}, initial, {
                preferences: Object.assign({}, initial.preferences, {bitrate: "20500"})})
            for (const legacyMessage of ["正在应用…", "已应用。"]) {
                menu.controlState = Object.assign({}, menu.controlState, {videoSettingsMessage: legacyMessage})
                compare(findChild(menu, "bitrateError").visible, false)
                compare(slider.value, 20500)
            }
            menu.bitrateRequested.disconnect(receive)
            finishSettings()
        }

        function test_hdrIndependentOfChroma() {
            startSettings()
            const initial = menu.controlState
            const hdr = findChild(menu, "hdr")
            verify(hdr && !hdr.enabled)
            menu.controlState = Object.assign({}, initial, {canConfigureHdr: true, canConfigureChroma: false})
            tryCompare(hdr, "enabled", true)
            verify(!findChild(menu, "chroma:444").enabled)
            settings.clear()
            tryVerify(() => hdr.mapToItem(menu, 0, hdr.height).y <= menu.height && hdr.y > 0)
            waitForRendering(menu)
            click(menu, "hdr")
            tryCompare(settings, "count", 1)
            compare(Array.from(settings.signalArguments[0]), ["hdr", "on"])
            menu.controlState = Object.assign({}, menu.controlState,
                {preferences: Object.assign({}, initial.preferences, {hdr: "on"})})
            tryVerify(() => hdr.Accessible.checked)
            finishSettings()
        }

        function test_chroma() {
            startSettings()
            const initial = menu.controlState
            const full = findChild(menu, "chroma:444")
            verify(full && !full.enabled)
            verify(findChild(menu, "chroma:420").selected)
            menu.controlState = Object.assign({}, initial, {canConfigureChroma: true})
            const events = []
            function record(key, value) { events.push(key + "=" + value) }
            menu.settingRequested.connect(record)
            tryCompare(full, "enabled", true)
            click(menu, "chroma:444")
            compare(events.join(","), "chroma=444")
            menu.controlState = Object.assign({}, initial, {canConfigureChroma: true,
                preferences: Object.assign({}, initial.preferences, {chroma: "444"})})
            tryCompare(full, "selected", true)
            menu.settingRequested.disconnect(record)
            finishSettings()
        }

        function test_qualityEncoderBusyAndAdaptiveEcho() {
            startSettings()
            const initial = Object.assign({}, menu.controlState, {canReleaseMouse: true,
                inputWritable: true, liveVideoBitrateLimit: 50000})
            menu.controlState = initial
            menu.controlState = Object.assign({}, initial, {bitrateWritable: false})
            settings.clear()
            verify(findChild(menu, "bitrateSlider").enabled)
            click(menu, "adaptiveBitrate")
            compare(settings.count, 0)
            menu.controlState = initial
            tryCompare(settings, "count", 1)
            compare(Array.from(settings.signalArguments[0]), ["adaptive-bitrate", "off"])
            click(menu, "adaptiveBitrate")
            verify(findChild(menu, "adaptiveBitrate").Accessible.checked)
            menu.controlState = Object.assign({}, initial, {companion: {adaptiveBitrateEnabled: false}})
            verify(findChild(menu, "adaptiveBitrate").Accessible.checked)
            tryCompare(settings, "count", 2)
            compare(Array.from(settings.signalArguments[1]), ["adaptive-bitrate", "on"])
            finishSettings()
        }

        function test_qualityReadOnlyAndSessionEnd() {
            startSettings()
            const initial = Object.assign({}, menu.controlState, {canReleaseMouse: true,
                inputWritable: true, canConfigureChroma: true})
            menu.controlState = initial
            settings.clear()
            menu.controlState = Object.assign({}, initial, {videoSettingsPending: true})
            click(menu, "frameRate:144")
            menu.controlState = Object.assign({}, initial, {inputWritable: false, settingsWritable: false})
            verify(!findChild(menu, "bitrateSlider").enabled)
            verify(!findChild(menu, "adaptiveBitrate").enabled)
            verify(!findChild(menu, "frameRate:30").enabled)
            tryVerify(() => findChild(menu, "frameRate:60").selected)
            menu.controlState = initial
            menu.controlState = Object.assign({}, initial, {videoSettingsPending: true})
            click(menu, "chroma:444")
            menu.controlState = Object.assign({}, initial, {canReleaseMouse: false})
            menu.controlState = initial
            wait(20)
            compare(settings.count, 0)
            verify(findChild(menu, "chroma:420").selected)
            finishSettings()
        }

        function test_qualityMaskedWhilePending() {
            startSettings()
            const initial = Object.assign({}, menu.controlState, {canReleaseMouse: true,
                inputWritable: true, canConfigureChroma: true})
            menu.controlState = initial
            settings.clear()
            menu.controlState = Object.assign({}, initial, {videoSettingsPending: true,
                pendingPreferences: {fps: "120"}, settingsWritable: false,
                bitrateWritable: false, canConfigureChroma: false})
            verify(findChild(menu, "bitrateSlider").enabled)
            verify(findChild(menu, "adaptiveBitrate").enabled)
            click(menu, "chroma:444")
            verify(findChild(menu, "chroma:444").selected)
            click(menu, "frameRate:30")
            click(menu, "frameRate:144")
            compare(settings.count, 0)
            menu.controlState = Object.assign({}, initial, {canConfigureChroma: false})
            tryCompare(settings, "count", 1)
            compare(Array.from(settings.signalArguments[0]), ["fps", "144"])
            verify(!findChild(menu, "chroma:444").enabled)
            finishSettings()
        }

        function test_qualityReply() {
            startSettings()
            const initial = menu.controlState
            const fps = findChild(menu, "frameRate")
            let changes = []
            function record() { changes.push(fps.setting.value) }
            fps.settingChanged.connect(record)
            function receive(key, value) {
                menu.controlState = Object.assign({}, initial, {videoSettingsPending: true,
                    pendingPreferences: {fps: value}})
            }
            menu.settingRequested.connect(receive)
            click(menu, "frameRate:120")
            verify(findChild(menu, "frameRate:120").selected)
            verify(findChild(menu, "frameRate:60").enabled)
            compare(findChild(menu, "controlPage:quality").summary, "1080p · 120 FPS")
            compare(findChild(menu, "fpsError").visible, false)
            menu.controlState = Object.assign({}, initial, {videoSettingsErrorKey: "fps", videoSettingsMessage: "帧率受限"})
            tryVerify(() => findChild(menu, "frameRate:60").selected)
            compare(findChild(menu, "controlPage:quality").summary, "1080p · 60 FPS")
            compare(findChild(menu, "fpsError").text, "帧率受限")
            verify(!findChild(menu, "resolutionError").visible)
            compare(changes.filter((value, i) => !i || value !== changes[i-1]), [120, 60])
            click(menu, "frameRate:120")
            changes = []
            menu.controlState = Object.assign({}, initial, {preferences: Object.assign({}, initial.preferences, {fps: "120"})})
            wait(20)
            verify(changes.every(value => value === 120))
            click(menu, "controlBack")
            compare(findChild(menu, "controlPage:quality").summary, "1080p · 120 FPS")
            menu.settingRequested.disconnect(receive)
            finishSettings()
        }

        function test_connectionActions() {
            connection.visible = true
            var titleBar = findChild(connection, "streamTitleBar")
            verify(titleBar !== null)
            var device = findChild(titleBar, "streamDeviceName")
            compare(device.text, connection.deviceName)
            verify(device.mapToItem(connection, 0, 0).x >= connection.trafficLightsInset)

            click(titleBar, "endSession")
            compare(cancel.count, 1)
            connection.connecting = false
            connection.failed = true
            compare(findChild(titleBar, "endSession").visible, false)
            click(connection, "sessionAction")
            compare(retry.count, 1)

            connection.failed = false
            connection.offerQuit = true
            click(connection, "sessionAction")
            compare(quitPrevious.count, 1)
            click(titleBar, "endSession")
            compare(cancel.count, 2)
        }

        function test_fullscreenMenuActions() {
            connection.visible = false
            menu.visible = true
            menu.fullScreen = true
            const initial = fullscreen.count
            click(menu, "controlConnectionDetails")
            compare(details.count, 1)
            tryCompare(menu, "width", 292)
            verify(findChild(menu, "detailsBack").visible)
            verify(menu.goBack(Qt.TabFocusReason))
            tryCompare(findChild(menu, "controlConnectionDetails"), "activeFocus", true)
            verify(findChild(menu, "controlPage:controls").visible)
            const exit = click(menu, "fullScreen")
            compare(exit.text, "退出全屏")
            compare(fullscreen.count, initial + 1)
            menu.fullScreen = false
            menu.visible = false
            connection.visible = true
            fullscreen.clear()
        }

        function test_passwordDialogFocusReturn() {
            connection.visible = false
            menu.visible = true
            menu.controlState = {settingsWritable: true, inputWritable: true, companion: {unlockDialogRevision: 3}}
            click(menu, "controlPage:safety")
            const toggle = findChild(menu, "autoUnlock")
            toggle.forceActiveFocus(Qt.TabFocusReason)
            tryCompare(toggle, "activeFocus", true)
            keyClick(Qt.Key_Space)
            compare(toggle.setting.value, false)
            compare(password.count, 1)
            compare(password.signalArguments[0][0], true)
            menu.visible = false
            menu.visible = true
            menu.controlState = {settingsWritable: true, inputWritable: true, companion: {unlockDialogRevision: 4}}
            compare(restoreOpener.count, 1)
            tryCompare(findChild(menu, "autoUnlock"), "activeFocus", true)
            compare(findChild(menu, "autoUnlock").setting.value, false)
            finishSettings()
        }

        function test_privacyStateRecoversWhileOpen() {
            connection.visible = false
            menu.visible = true
            menu.controlState = ({
                privacyScreen: { writable: false },
                privacyScreenMessage: "隐私保护状态暂未确认。"
            })
            click(menu, "controlPage:safety")
            const screensaver = findChild(menu, "privacyScreen:screensaver")
            const appearance = findChild(menu, "privacyAppearance")
            verify(screensaver.visible && !screensaver.enabled && !screensaver.selected)
            verify(appearance.visible && !appearance.enabled)

            menu.controlState = ({
                privacyScreen: { mode: "off", writable: true },
                privacyAppearanceAvailable: true
            })
            verify(findChild(menu, "privacyScreen:off").selected)
            verify(screensaver.enabled && appearance.enabled)
            click(menu, "controlBack")
            compare(findChild(menu, "controlPage:input").summary, "")
            menu.controlState = ({})
            menu.visible = false
            connection.visible = true
            page.clear()
        }

        function test_windowedMenuActions() {
            connection.visible = false
            menu.visible = true
            tryCompare(menu, "width", 344)
            tryVerify(function() { return menu.height > 160 })

            var ids = ["quality", "audio", "input", "safety", "controls"]
            var fields = ["resolution", "captureAudioGainSlider", "clipboardSync", "privacyScreen", "floatingBallSwitch"]
            for (var i = 0; i < ids.length; ++i) {
                click(menu, "controlPage:" + ids[i])
                compare(page.count, 2 * i + 1)
                compare(page.signalArguments[2 * i][0], ids[i])
                verify(findChild(menu, fields[i]).visible)
                click(menu, "controlBack")
                compare(page.signalArguments[2 * i + 1][0], "")
            }

            menu.focusInitial(Qt.TabFocusReason)
            tryCompare(findChild(menu, "controlPage:controls"), "activeFocus", true)
            compare(click(menu, "fullScreen").text, "全屏")
            compare(fullscreen.count, 1)
            click(menu, "disconnectRemote")
            compare(disconnect.count, 1)
        }
    }
}
