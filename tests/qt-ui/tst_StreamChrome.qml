// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../desktop/app/qml/stream" as Stream
import "../../desktop/app/qml/common" as Aurora

Item {
    width: 1000
    height: 620

    Rectangle {
        id: surface
        objectName: "testSurface"
        x: 0
        y: chrome.contentTop
        width: chrome.width
        height: chrome.height - y
        color: "#151D2A"
    }

    Stream.StreamControlPreferences {
        id: streamChoices
        values: ({fps: "60"})
        writable: true
    }

    Stream.StreamSessionChrome {
        id: chrome
        width: parent.width
        height: parent.height
        deviceName: "书房主机"
        reduceMotion: true
        phase: Stream.StreamSessionChrome.Connected
        canCancel: true
        canDisconnect: true
        canSetFullScreen: true
        canCreateDisplay: true
    }

    SignalSpy { id: selectSpy; target: chrome; signalName: "displayRequested" }
    SignalSpy { id: createSpy; target: chrome; signalName: "createDisplayRequested" }
    SignalSpy { id: removeSpy; target: chrome; signalName: "removeDisplayRequested" }
    SignalSpy { id: cancelSpy; target: chrome; signalName: "cancelRequested" }
    SignalSpy { id: disconnectSpy; target: chrome; signalName: "disconnectRequested" }
    SignalSpy { id: fpsSpy; target: chrome; signalName: "frameRateRequested" }
    SignalSpy { id: hdrSpy; target: chrome; signalName: "hdrRequested" }
    SignalSpy { id: adaptiveSpy; target: chrome; signalName: "adaptiveBitrateEnabledRequested" }
    SignalSpy { id: bitrateSpy; target: chrome; signalName: "bitrateRequested" }
    SignalSpy { id: privacySpy; target: chrome; signalName: "privacyModeRequested" }
    SignalSpy { id: safetySpy; target: chrome; signalName: "sessionSafetyRequested" }
    SignalSpy { id: remoteAudioSpy; target: chrome; signalName: "remoteAudioMutedRequested" }
    SignalSpy { id: fullscreenSpy; target: chrome; signalName: "fullScreenRequested" }

    TestCase {
        id: tests
        name: "StreamChrome"
        when: windowShown

        function lookup(name) {
            var item = findChild(chrome, name)
            verify(item !== null, name)
            return item
        }

        function click(name) {
            wait(20)
            var item = lookup(name)
            verify(item.visible, name + " is visible")
            mouseClick(item, item.width / 2, item.height / 2)
            wait(20)
            return item
        }

        function choose(name, index) {
            const combo = click(name + "Select")
            tryCompare(combo.popup, "opened", true)
            const list = combo.popup.contentItem
            const selected = list.itemAtIndex(combo.selectedIndex)
            compare(String(selected.background.color).toUpperCase(), "#E2E7EF")
            compare(selected.contentItem.color, Aurora.AuroraTheme.actionBlue)
            verify(selected.children.some(child => child.visible && child.icon &&
                child.icon.source.toString().endsWith("/check-bold.svg")))
            mouseClick(list.itemAtIndex(index))
            tryCompare(combo.popup, "opened", false)
        }

        function menu(page) {
            click("controlCenter")
            tryCompare(chrome, "panelKind", "controls")
            verify(!lookup("controlPage:quality").visualFocus)
            verify(lookup("streamPanelScroll").height >= lookup("fullScreen").height)
            click("controlPage:" + page)
            tryCompare(lookup("controlBack"), "activeFocus", true)
        }

        function init() {
            chrome.closePanel(false)
            surface.forceActiveFocus()
            chrome.width = 1000
            chrome.height = 620
            chrome.brandAtEnd = false
            chrome.trailingWindowInset = 138
            chrome.leadingWindowInset = 0
            chrome.nativeWindowCorners = false
            chrome.fullScreen = false
            chrome.videoSettingsApplyDuringSession = false
            chrome.audioGain = ({})
            chrome.revealControls = false
            chrome.networkQuality = Stream.StreamSessionChrome.Normal
            chrome.phase = Stream.StreamSessionChrome.Connected
            chrome.displays = [
                { id: "main", name: "显示器 1", ready: true, resolution: "2560 × 1440", kind: "主显示器" },
                { id: "virtual", name: "虚拟显示器 1", shortName: "虚拟屏 1", ready: true, removable: true },
                { id: "pending", name: "远端显示器 3", ready: false }
            ]
            chrome.activeDisplayId = "main"
            chrome.connectionMetrics = ({ fps: "不使用", latency: "12 ms", frameRate: "59.9 fps", networkLoss: "0%", networkPath: "Tailscale · DERP" })
            chrome.preferences = ({
                resolution: { value: "1920x1080", writable: true, options: [
                    {value: "1280x720", label: "720p"}, {value: "1920x1080", label: "1080p"},
                    {value: "2560x1440", label: "1440p"}, {value: "3840x2160", label: "4K"} ] },
                frameRate: streamChoices.settings.frameRate,
                bitrate: {value: 20000, writable: true, minimum: 500, maximum: 150000, step: 500},
                codec: {value: "auto", writable: true, options: [
                    {value: "auto", label: "自动"}, {value: "h264", label: "H.264"},
                    {value: "hevc", label: "HEVC"}, {value: "av1", label: "AV1"} ] },
                hdr: {value: false, writable: true},
                remoteAudioMuted: {value: true, writable: true},
                swapMouseButtons: {value: false, writable: true},
                reverseScroll: {value: false, writable: true}
            })
            chrome.privacyScreen = null
            chrome.sessionSafety = null
            chrome.creatingDisplay = false
            chrome.canCreateDisplay = true
            chrome.displayActionError = ""
            var spies = [selectSpy, createSpy, removeSpy, cancelSpy, disconnectSpy, fpsSpy, hdrSpy, adaptiveSpy,
              bitrateSpy, privacySpy, safetySpy, remoteAudioSpy, fullscreenSpy]
            spies.forEach(function(spy) { spy.clear() })
            wait(20)
        }

        function test_hdrOnShortWindow() {
            chrome.height = 300
            menu("quality")
            const hdr = lookup("hdr")
            const adaptive = lookup("adaptiveBitrate")
            verify(hdr.y > adaptive.y)
            hdr.forceActiveFocus(Qt.TabFocusReason)
            tryVerify(() => hdr.activeFocus && hdr.mapToItem(chrome, 0, hdr.height).y <= chrome.height)
            keyClick(Qt.Key_Space)
            tryCompare(hdrSpy, "count", 1)
            compare(hdrSpy.signalArguments[0][0], "on")
            compare(adaptiveSpy.count, 0)
            chrome.preferences = Object.assign({}, chrome.preferences, {hdr: {value: true, writable: true}})
            tryVerify(() => hdr.Accessible.checked)
        }

        function test_nativeWindowOwnsCornerClipping() {
            const toolbar = lookup("streamTitleBar")
            const rounded = grabImage(toolbar)
            verify(String(rounded.pixel(1, 1)) !== String(rounded.pixel(24, 1)))

            chrome.nativeWindowCorners = true
            const rectangular = grabImage(toolbar)
            compare(rectangular.pixel(1, 1), rectangular.pixel(24, 1))
        }

        function test_connectionAndDismissal() {
            chrome.phase = Stream.StreamSessionChrome.Connecting
            compare(lookup("connectionStatus").text, "连接中")
            verify(!lookup("controlCenter").enabled)
            verify(!lookup("addDisplay").enabled)
            click("endSession")
            compare(cancelSpy.count, 1)

            chrome.phase = Stream.StreamSessionChrome.Failed
            compare(lookup("connectionStatus").text, "连接失败")
            verify(!lookup("endSession").visible)
            compare(surface.y, 44)

            chrome.phase = Stream.StreamSessionChrome.Connected
            chrome.networkQuality = Stream.StreamSessionChrome.Poor
            compare(lookup("connectionStatus").text, "网络较差")
            const arrow = lookup("connectionDetailsChevron")
            verify(arrow.visible)
            compare(arrow.width, 14)
            click("connectionStatus")
            tryCompare(chrome, "panelKind", "connection")
            compare(lookup("metric:接收帧率").text, "59.9 fps")
            compare(lookup("metric:连接路径").text, "Tailscale · DERP")
            chrome.connectionMetrics = Object.assign({}, chrome.connectionMetrics, {networkPath: "Tailscale · P2P", adaptiveKbps: 8500})
            tryVerify(function() { return lookup("metric:连接路径").text === "Tailscale · P2P" })
            compare(lookup("metric:自适应目标").text, "8.5 Mbps")
            compare(lookup("metric:网络丢帧").text, "0%")
            compare(findChild(chrome, "metric:平均解码耗时"), null)
            mouseClick(surface, 700, 480)
            compare(chrome.panelKind, "")

            chrome.networkQuality = Stream.StreamSessionChrome.Bad
            compare(lookup("connectionStatus").text, "网络很差")
            click("connectionStatus")
            keyClick(Qt.Key_Escape)
            compare(chrome.panelKind, "")
            verify(lookup("connectionStatus").activeFocus)
            verify(!lookup("endSession").visible)
            click("controlCenter")
            click("disconnectRemote")
            compare(disconnectSpy.count, 1)
        }

        function test_displayLifecycle() {
            click("displayTab:main")
            tryCompare(chrome, "panelKind", "displays")
            compare(lookup("metric:桌面分辨率").text, "2560 × 1440")
            click("displayTab:main")
            compare(chrome.panelKind, "")

            click("displayTab:pending")
            compare(selectSpy.count, 0)
            click("displayTab:virtual")
            compare(selectSpy.signalArguments[0][0], "virtual")
            compare(chrome.activeDisplayId, "main")
            chrome.activeDisplayId = "virtual"
            click("closeTab:virtual")
            compare(removeSpy.signalArguments[0][0], "virtual")
            compare(chrome.displays.length, 3)
            chrome.displays = [chrome.displays[0], chrome.displays[2]]
            chrome.activeDisplayId = "main"
            compare(findChild(chrome, "closeTab:virtual"), null)
            click("addDisplay")
            compare(createSpy.count, 1)
            chrome.creatingDisplay = true
            click("addDisplay")
            compare(createSpy.count, 1)
            chrome.creatingDisplay = false
            chrome.displayActionError = "暂时无法新增虚拟显示器"
            click("addDisplay")
            compare(createSpy.count, 2)
        }

        function test_controlMenuFitsItsRowsOnReturn() {
            click("controlCenter")
            tryCompare(lookup("streamPanel"), "height", 281)
            click("controlPage:quality")
            // The current quality page can be as tall as the main menu.
            tryVerify(function() { return lookup("adaptiveBitrate").visible })
            const quality = lookup("streamPanel")
            tryVerify(function() { return quality.preferredHeight > 0 && quality.height === quality.preferredHeight })
            keyClick(Qt.Key_Escape)
            tryCompare(lookup("streamPanel"), "height", 281)
            const disconnect = lookup("disconnectRemote")
            mouseMove(disconnect, disconnect.width / 2, disconnect.height / 2)
            tryCompare(disconnect, "hovered", true)
            compare(disconnect.foreground, Aurora.AuroraTheme.danger)
            click("disconnectRemote")
            compare(disconnectSpy.count, 1)
            compare(chrome.panelKind, "")

            click("controlCenter")
            const bar = lookup("streamTitleBar")
            mousePress(bar, 3, bar.height / 2)
            const panelWhilePressed = chrome.panelKind
            mouseRelease(bar, 3, bar.height / 2)
            compare(panelWhilePressed, "")
        }

        function test_displayFailureExpiresAndControlCenterReopensClean() {
            menu("safety")
            chrome.autoUnlockMessage = "自动解锁未成功，请手动输入密码"
            verify(lookup("autoUnlockMessage").visible)
            chrome.closePanel(false)
            menu("safety")
            compare(lookup("autoUnlockMessage").visible, false)
            chrome.closePanel(false)
            chrome.autoUnlockMessage = ""

            chrome.displayActionError = "被控端未能切换显示器。"
            const banner = lookup("displayError")
            verify(banner.visible)
            tryCompare(banner, "visible", false, 5300)
            chrome.displayActionError = "暂时无法更改显示器。"
            verify(banner.visible)
        }

        function test_fullScreenExitIsAnAction() {
            chrome.fullScreen = true
            chrome.revealControls = true
            click("controlCenter")
            tryCompare(chrome, "panelKind", "controls")
            const exit = lookup("fullScreen")
            compare(exit.text, "退出全屏")
            mouseMove(lookup("controlPage:quality"))
            tryCompare(exit, "hovered", false)
            compare(exit.background.color, exit.idleFill)

            click("fullScreen")
            compare(fullscreenSpy.count, 1)
            compare(fullscreenSpy.signalArguments[0][0], false)
            compare(chrome.panelKind, "")
        }

        function test_compactAndScrolling() {
            chrome.width = 760
            verify(lookup("displayStrip").visible)
            chrome.width = 759
            verify(lookup("compactDisplays").visible)
            compare(lookup("controlCenter").width, 32)
            chrome.width = 490
            compare(lookup("connectionStatus").width, 94)
            chrome.width = 489
            compare(lookup("connectionStatus").width, 25)
            chrome.width = 400
            chrome.height = 280
            click("compactDisplays")
            tryCompare(chrome, "panelKind", "displays")
            compare(lookup("streamPanel").x, 8)
            click("displayOption:virtual")
            compare(selectSpy.signalArguments[0][0], "virtual")
            chrome.activeDisplayId = "virtual"
            verify(lookup("displayOption:virtual").selected)
            click("closeOption:virtual")
            compare(removeSpy.signalArguments[0][0], "virtual")
            chrome.displays = [chrome.displays[0],
                { id: "virtual", name: "虚拟显示器 1", ready: true, removable: true, removalPending: true },
                chrome.displays[2]]
            click("closeOption:virtual")
            compare(removeSpy.count, 1)
            click("controlCenter")
            compare(lookup("streamPanel").x, 400 - 344 - 8)
            click("controlPage:quality")
            var scroller = lookup("streamPanelScroll")
            const backY = lookup("controlBack").mapToItem(chrome, 0, 0).y
            verify(scroller.contentHeight > scroller.height)
            lookup("adaptiveBitrate").forceActiveFocus(Qt.TabFocusReason)
            verify(scroller.contentY > 0)
            compare(lookup("controlBack").mapToItem(chrome, 0, 0).y, backY)
            chrome.width = 320
            compare(lookup("streamPanel").width, 304)
            compare(lookup("streamPanel").x, 8)
            chrome.width = 400
            var device = lookup("streamDeviceName")
            verify(device.width > 0)
            chrome.trailingWindowInset = 114
            tryCompare(device, "truncated", false)
            compare(surface.y, 44)
        }

        function test_qualityLatestPerSetting() {
            menu("quality")
            function send(fps) {
                chrome.videoSettingsPending = true
                chrome.pendingPreferences = {fps: String(fps)}
            }
            chrome.frameRateRequested.connect(send)
            try {
                click("frameRate:30")
                click("frameRate:120")
                click("frameRate:144")
                verify(lookup("frameRate:144").selected)
                compare(fpsSpy.count, 1)
                const slider = lookup("bitrateSlider")
                slider.forceActiveFocus(Qt.TabFocusReason)
                keyClick(Qt.Key_Right)
                keyClick(Qt.Key_Right)
                compare(slider.value, 21000)
                compare(bitrateSpy.count, 0)
                click("adaptiveBitrate")
                verify(!lookup("adaptiveBitrate").Accessible.checked)
                compare(adaptiveSpy.count, 0)
                chrome.closePanel(false)
                chrome.preferences = Object.assign({}, chrome.preferences, {
                    frameRate: Object.assign({}, chrome.preferences.frameRate, {value: 30})})
                chrome.pendingPreferences = ({})
                chrome.videoSettingsPending = false
                tryCompare(fpsSpy, "count", 2)
                compare(fpsSpy.signalArguments[1][0], 144)
                menu("quality")
                verify(lookup("frameRate:144").selected)
                compare(lookup("bitrateSlider").value, 21000)
                // Rejection leaves the confirmed 30 FPS in place.
                chrome.pendingPreferences = ({})
                chrome.videoSettingsPending = false
                tryCompare(bitrateSpy, "count", 1)
                compare(bitrateSpy.signalArguments[0][0], 21000)
                tryCompare(adaptiveSpy, "count", 1)
                verify(lookup("frameRate:30").selected)
                tryCompare(lookup("bitrateSlider"), "value", 20000)
            } finally {
                chrome.frameRateRequested.disconnect(send)
                chrome.pendingPreferences = ({})
                chrome.videoSettingsPending = false
            }
        }

        function test_qualityResolutionReturnToConfirmed() {
            menu("quality")
            const spy = []
            function collect(value) { spy.push(value) }
            chrome.resolutionRequested.connect(collect)
            try {
                chrome.videoSettingsPending = true
                chrome.pendingPreferences = {resolution: "2560x1440"}
                choose("resolution", 0)
                compare(lookup("resolutionSelect").displayText, "720p")
                choose("resolution", 1)
                compare(lookup("resolutionSelect").displayText, "1080p")
                chrome.pendingPreferences = ({})
                chrome.videoSettingsPending = false
                wait(20)
                compare(spy.length, 0)
            } finally {
                chrome.resolutionRequested.disconnect(collect)
                chrome.pendingPreferences = ({})
                chrome.videoSettingsPending = false
            }
        }

        function test_qualityRevokedAndDisconnected() {
            menu("quality")
            const original = chrome.preferences
            try {
                chrome.bitratePending = true
                click("frameRate:120")
                chrome.preferences = Object.assign({}, original, {
                    frameRate: Object.assign({}, original.frameRate, {writable: false}),
                    bitrate: Object.assign({}, original.bitrate, {writable: false})})
                verify(!lookup("frameRate:30").enabled)
                verify(!lookup("adaptiveBitrate").enabled)
                verify(!lookup("bitrateSlider").enabled)
                chrome.bitratePending = false
                tryVerify(() => lookup("frameRate:60").selected)
                compare(fpsSpy.count, 0)
                chrome.preferences = original
                chrome.bitratePending = true
                click("frameRate:144")
                chrome.phase = Stream.StreamSessionChrome.Connecting
                chrome.phase = Stream.StreamSessionChrome.Connected
                chrome.bitratePending = false
                menu("quality")
                verify(lookup("frameRate:60").selected)
                compare(fpsSpy.count, 0)
            } finally {
                chrome.bitratePending = false
            }
        }

        function test_keyboardAndControlRequests() {
            chrome.focusControls()
            keyClick(Qt.Key_Return)
            tryCompare(lookup("controlPage:quality"), "activeFocus", true)
            verify(lookup("controlPage:quality").visualFocus)
            keyClick(Qt.Key_Return)
            tryCompare(lookup("controlBack"), "activeFocus", true)
            click("frameRate:30")
            compare(fpsSpy.signalArguments[0][0], 30)
            click("frameRate:120")
            compare(fpsSpy.signalArguments[1][0], 120)
            click("frameRate:144")
            compare(fpsSpy.signalArguments[2][0], 144)
            verify(lookup("frameRate:60").selected)
            verify(!lookup("frameRate:30").selected)
            const hdr = lookup("adaptiveBitrate")
            mouseMove(hdr, 12, hdr.height / 2)
            tryCompare(hdr, "hovered", true)
            compare(hdr.background.color, hdr.idleFill)
            compare(hdr.foreground, Aurora.AuroraTheme.ink)
            mousePress(hdr, 12, hdr.height / 2)
            verify(hdr.down)
            compare(hdr.background.color, hdr.idleFill)
            mouseRelease(hdr, 12, hdr.height / 2)
            compare(adaptiveSpy.signalArguments[0][0], false)
            tryCompare(hdr.Accessible, "checked", true)
            lookup("controlBack").forceActiveFocus(Qt.TabFocusReason)
            hdr.forceActiveFocus(Qt.TabFocusReason)
            verify(hdr.visualFocus)
            compare(hdr.background.border.width, 2)
            compare(findChild(chrome, "performanceOverlay"), null)
            var slider = lookup("bitrateSlider")
            slider.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Right)
            tryCompare(bitrateSpy, "count", 1)
            compare(bitrateSpy.signalArguments[0][0], 20500)
            tryCompare(slider, "value", 20000)
            keyClick(Qt.Key_Escape)
            tryCompare(lookup("controlPage:quality"), "activeFocus", true)
            keyClick(Qt.Key_Escape)
            tryCompare(lookup("controlCenter"), "activeFocus", true)
        }

        function test_stereoGainOnly() {
            chrome.videoSettingsApplyDuringSession = true
            menu("quality")
            verify(lookup("adaptiveBitrate").visible)
            chrome.closePanel(false)
            menu("audio")
            chrome.audioGain = {available: true, writable: true, value: 70}
            compare(findChild(chrome, "audioConfigurationSelect"), null)
            compare(findChild(chrome, "nextConnectionNote"), null)
            const gain = lookup("captureAudioGainSlider")
            verify(gain.visible)
            compare(gain.handle.color, Aurora.AuroraTheme.blue)
            compare(gain.background.children[0].color, Aurora.AuroraTheme.blue)
            chrome.audioGain = {available: true, writable: false, value: 70}
            compare(gain.handle.color, Aurora.AuroraTheme.disabled)
            chrome.audioGain = ({})
        }

        function test_audioSettingsAndTabWrap() {
            chrome.focusControls()
            keyClick(Qt.Key_Return)
            tryCompare(lookup("controlPage:quality"), "activeFocus", true)
            keyClick(Qt.Key_Tab, Qt.ShiftModifier)
            tryCompare(lookup("disconnectRemote"), "activeFocus", true)
            keyClick(Qt.Key_Tab)
            tryCompare(lookup("controlPage:quality"), "activeFocus", true)
            click("controlPage:audio")
            compare(findChild(chrome, "muteOnFocusLoss"), null)
            verify(!lookup("remoteAudioMuted").visible)
            chrome.sessionSafety = {capabilitiesKnown: false, commandAvailable: true}
            verify(!lookup("remoteAudioMuted").visible)
            chrome.sessionSafety = {capabilitiesKnown: true, muteAvailable: true}
            verify(!lookup("remoteAudioMuted").visible)
            chrome.sessionSafety = {unsupported: true}
            verify(lookup("remoteAudioMuted").visible)
            const prefs = chrome.preferences
            chrome.preferences = Object.assign({}, prefs, {remoteAudioMuted: {value: true, writable: false}})
            verify(!lookup("remoteAudioMuted").visible)
            chrome.preferences = prefs
            click("remoteAudioMuted")
            compare(remoteAudioSpy.count, 1)
            compare(remoteAudioSpy.signalArguments[0][0], false)
            verify(lookup("remoteAudioMuted").Accessible.checked)
            chrome.phase = Stream.StreamSessionChrome.Failed
            compare(chrome.panelOpen, false)
        }

        function test_displayTabsExpandWithAvailableSpace() {
            chrome.displays = chrome.displays.concat([
                { id: "extra", name: "Aurora 虚拟显示器 2", ready: true, removable: true }
            ])
            const strip = lookup("displayStrip")
            chrome.width = 900
            const narrowWidth = strip.width
            chrome.width = 1460
            tryVerify(function() { return strip.width > 434 && strip.width > narrowWidth })
            compare(strip.contentWidth, strip.width)
            const toolbar = lookup("streamTitleBar")
            const add = lookup("addDisplay")
            const controls = lookup("controlCenter")
            verify(add.mapToItem(toolbar, add.width, 0).x <= controls.mapToItem(toolbar, 0, 0).x)
            chrome.width = 760
            tryVerify(function() { return strip.contentWidth > strip.width })
            chrome.activeDisplayId = "extra"
            tryVerify(function() { return strip.contentX > 0 })
        }

        function test_wideTabOverflow() {
            var toolbar = lookup("streamTitleBar")
            chrome.width = 760
            var model = chrome.displays.slice()
            for (var i = 0; i < 8; ++i)
                model.push({ id: "extra" + i, name: "Display " + i, ready: true })
            chrome.displays = model
            var strip = lookup("displayStrip")
            tryVerify(function() { return strip.contentWidth > strip.width })
            wait(20)
            var add = lookup("addDisplay")
            var addX = add.mapToItem(toolbar, 0, 0).x
            chrome.activeDisplayId = "extra7"
            tryVerify(function() { return strip.contentX > 0 })
            compare(add.mapToItem(toolbar, 0, 0).x, addX)
            click("displayTab:extra7")
            compare(chrome.panelKind, "displays")
        }

        function test_returnFromSafetyDialog() {
            chrome.restoreSafetyEntry("manageUnlockPassword")
            tryCompare(lookup("manageUnlockPassword"), "activeFocus", true)
            keyClick(Qt.Key_Escape)
            tryCompare(lookup("controlPage:safety"), "activeFocus", true)
            keyClick(Qt.Key_Escape)
            tryCompare(lookup("controlCenter"), "activeFocus", true)
        }

        function test_safetySwitchesStayInPlaceDuringRefreshAndWrite() {
            chrome.sessionSafety = ({confirmed: false, commandAvailable: true})
            menu("safety")
            const mute = lookup("sessionSafetyMute")
            const lock = lookup("sessionSafetyLockOnEnd")
            const note = lookup("sessionSafetyMessage")
            const status = lookup("sessionSafetyStatus")
            verify(mute.visible && lock.visible && !mute.enabled)
            verify(!note.visible && !status.visible)
            const unconfirmed = status.text
            chrome.sessionSafety = ({commandAvailable: false, unsupported: true})
            verify(status.visible && status.text !== unconfirmed)
            const originalY = mute.y

            chrome.sessionSafety = ({confirmed: true, muted: false, muteAvailable: true,
                                     lockAvailable: true, lockOnEnd: false, keepMutedAvailable: true})
            verify(mute.enabled && lock.enabled && !status.visible)
            click("sessionSafetyMute")
            compare(safetySpy.count, 1)
            compare(safetySpy.signalArguments[0][0], "mute")
            compare(safetySpy.signalArguments[0][1], true)

            chrome.sessionSafety = ({confirmed: false, capabilitiesKnown: true, muted: false, muteAvailable: true,
                                     lockAvailable: true, lockOnEnd: false, keepMutedAvailable: true,
                                     requested: { muted: true }})
            compare(lookup("sessionSafetyMute"), mute)
            compare(mute.y, originalY)
            verify(mute.visible && mute.setting.value && mute.enabled)
            verify(lock.enabled && !note.visible)

            chrome.sessionSafety = ({confirmed: true, muted: true, muteAvailable: true,
                                     lockAvailable: true, lockOnEnd: false, keepMutedAvailable: true})
            verify(mute.visible && mute.setting.value && mute.enabled)
            verify(!note.visible)
        }

        function test_safetyUnavailableNoticesExpireWithoutChangingCapabilities() {
            chrome.sessionSafety = ({capabilitiesKnown: true, muteAvailable: false, keepMutedAvailable: false})
            chrome.autoUnlockMessage = "辅助服务不可用：连接中断"
            menu("safety")
            const mute = lookup("sessionSafetyMute")
            const muteNote = lookup("sessionSafetyMuteNote")
            const restoreNote = lookup("sessionSafetyRestoreNote")
            chrome.autoUnlockMessage = "被控端不支持锁屏状态查询"
            const unlockNote = lookup("autoUnlockMessage")
            verify(muteNote.visible && restoreNote.visible && unlockNote.visible)
            tryCompare(unlockNote, "visible", false, 5300)
            verify(!muteNote.visible && !restoreNote.visible)
            verify(!mute.enabled && mute.Accessible.description.length > 0)
            chrome.autoUnlockMessage = ""
        }

        function test_startingSafetyShowsKnownPolicy() {
            chrome.sessionSafety = ({starting: true, confirmed: false, commandAvailable: true,
                                     lockOnEnd: true, restoreAudio: true, lockAvailable: true})
            menu("safety")
            const lock = lookup("sessionSafetyLockOnEnd")
            verify(lock.visible && lock.setting.value && !lock.enabled)
            const mute = lookup("sessionSafetyMute")
            verify(mute.visible && !mute.enabled)
            verify(!lookup("sessionSafetyMuteNote").visible)
            compare(safetySpy.count, 0)
        }

        function test_privacyModesUseConfirmedState() {
            menu("safety")
            var choices = lookup("privacyScreen")
            var off = lookup("privacyScreen:off")
            var displayOff = lookup("privacyScreen:display-off")
            var screensaver = lookup("privacyScreen:screensaver")
            compare(choices.label, "隐私保护")
            compare(choices.setting.options.length, 3)
            compare(off.text, "关闭")
            compare(displayOff.text, "关闭显示器")
            compare(screensaver.text, "隐私屏保")
            var options = [off, displayOff, screensaver]
            options.forEach(function(option) {
                verify(!option.enabled)
                verify(!option.selected)
            })

            chrome.privacyScreen = ({mode: "off", writable: true})
            verify(off.selected)
            click("privacyScreen:off")
            compare(privacySpy.count, 0)
            click("privacyScreen:display-off")
            compare(privacySpy.count, 1)
            compare(privacySpy.signalArguments[0][0], "display-off")
            verify(off.selected)
            verify(!displayOff.selected)

            chrome.privacyScreen = ({mode: "display-off", writable: false})
            verify(displayOff.selected)
            verify(!off.enabled)
            verify(!displayOff.enabled)
            verify(!screensaver.enabled)
            click("privacyScreen:screensaver")
            compare(privacySpy.count, 1)

            chrome.privacyScreen = ({mode: "display-off", writable: true})
            click("privacyScreen:screensaver")
            compare(privacySpy.count, 2)
            compare(privacySpy.signalArguments[1][0], "screensaver")
            verify(displayOff.selected)

            chrome.privacyScreen = ({mode: "screensaver", writable: true})
            verify(screensaver.selected)
            click("privacyScreen:off")
            compare(privacySpy.count, 3)
            compare(privacySpy.signalArguments[2][0], "off")
            verify(screensaver.selected)
        }

        function test_privacyScreensaverOnly() {
            chrome.privacyScreen = ({mode: "off", writable: true, displayOffSupported: false})
            menu("safety")
            const modes = lookup("privacyScreen")
            const button = lookup("privacyAppearance")
            const appearance = button.contentItem
            const line = appearance.children[0]
            const label = line.children.find(item => item.text === button.text)
            const gear = line.children.find(item => item.icon && item.icon.source.toString())
            verify(label && gear && gear.visible)
            compare(gear.mapToItem(chrome, 0, 0).x, modes.mapToItem(chrome, 0, 0).x)
            compare(gear.x, 0)
            compare(label.x, 21)
            verify(button.icon.source.toString().endsWith("/lucide/image.svg"))
            verify(button.trailingIcon.toString().endsWith("/chevron-right.svg"))
            const password = lookup("manageUnlockPassword")
            verify(password.icon.source.toString().endsWith("/lucide/key-round.svg"))
            compare(password.spacing + password.icon.width, 21)
            compare(lookup("autoUnlock").leftPadding, 0)
            compare(lookup("sessionSafetyStatus").leftPadding, 0)
            compare(appearance.mapToItem(chrome, appearance.width, 0).x, modes.mapToItem(chrome, modes.width, 0).x)
            compare(modes.setting.options.length, 2)
            compare(findChild(chrome, "privacyScreen:display-off"), null)
            verify(lookup("privacyScreen:off").selected)
            click("privacyScreen:screensaver")
            compare(privacySpy.count, 1)
            compare(privacySpy.signalArguments[0][0], "screensaver")
        }

        function test_immediateControls() {
            menu("input")
            compare(findChild(chrome, "mouseModeSelect"), null)
            verify(lookup("swapMouseButtons").visible)
            verify(lookup("reverseScroll").visible)
            click("controlBack")
            click("fullScreen")
            compare(fullscreenSpy.signalArguments[0][0], true)
            compare(chrome.fullScreen, false)
            surface.forceActiveFocus()
            chrome.fullScreen = true
            compare(surface.y, 0)
            chrome.focusControls()
            tryCompare(lookup("controlCenter"), "activeFocus", true)
            keyClick(Qt.Key_Escape)
            compare(fullscreenSpy.signalArguments[1][0], false)
            compare(surface.y, 0)
        }
    }
}
