// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../desktop/app/qml/pages" as Pages
import "../../desktop/app/qml/common" as Aurora
import "../../desktop/app/qml/stream" as Stream

Item {
    width: 880
    height: 620

    Pages.GeneralSettingsPage { id: page; anchors.fill: parent }
    QtObject {
        id: auroraBridge
        function setFullScreenTopBarReveal(enabled) {
            page.preferences = Object.assign({}, page.preferences, {fullScreenTopBarReveal: enabled})
        }
        function setFullScreenFloatingBall(enabled) {
            page.preferences = Object.assign({}, page.preferences, {fullScreenFloatingBall: enabled})
        }
        readonly property var state: ({generalSettings: page.preferences})
    }
    Component { id: sessionWindow; Stream.NativeSessionWindow { session: null } }
    SignalSpy { id: pictures; target: page; signalName: "pictureRequested" }
    SignalSpy { id: revealRequests; target: page; signalName: "fullScreenTopBarRevealRequested" }
    SignalSpy { id: floatingBallRequests; target: page; signalName: "fullScreenFloatingBallRequested" }

    TestCase {
        name: "GeneralSettingsFocusMute"
        when: windowShown

        function init() {
            page.preferences = {closeToTray: true, startupEnabled: true, startupAvailable: true,
                                trayAvailable: true, sleepMode: "System"}
            page.updating = false
            page.startupFeedback = ""
            revealRequests.clear()
            floatingBallRequests.clear()
        }

        function test_advancedVideoPreferences() {
            pictures.clear()
            const codec = findChild(page, "videoCodecChoice")
            const decoder = findChild(page, "videoDecoderChoice")
            compare(codec.selectedIndex, 0)
            codec.selectionRequested(2)
            compare(Array.from(pictures.signalArguments[0]), ["video-codec", "HEVC"])
            page.preferences = Object.assign({}, page.preferences,
                {videoCodec: "HEVC", videoDecoder: "software", hdrEnabled: true})
            compare(codec.selectedIndex, 2)
            compare(decoder.selectedIndex, 0)
            verify(!decoder.enabled)
            page.preferences = Object.assign({}, page.preferences, {hdrEnabled: false})
            compare(decoder.selectedIndex, 2)
            verify(decoder.enabled)
        }

        function test_actionErrorAndStartupNoticeExpire() {
            page.preferences = Object.assign({}, page.preferences, {
                startupAvailable: false
            })
            page.startupFeedback = "此系统或应用包无法登记开机自启动。"
            const startup = findChild(page, "startupFeedback")
            compare(startup.text, page.startupFeedback)
            tryCompare(startup, "text", "", 5300)
            verify(!findChild(page, "startupSwitch").enabled)
        }

        function test_fullScreenTopBarReveal() {
            const control = findChild(page, "fullScreenTopBarRevealSwitch")
            verify(control && !control.visible)
            page.preferences = Object.assign({}, page.preferences, {fullScreenTopBarReveal: true})
            verify(control.visible && control.enabled && control.checked)
            compare(control.Accessible.name, "全屏时顶边呼出顶栏")
            const viewer = createTemporaryObject(sessionWindow, null)
            const chrome = findChild(viewer.contentItem, "streamTitleBar").session
            compare(chrome.fullScreenTopBarReveal, true)
            mouseClick(control)
            compare(revealRequests.count, 1)
            compare(revealRequests.signalArguments[0][0], false)
            compare(control.checked, true)
            page.updating = true
            verify(!control.enabled)
            page.preferences = Object.assign({}, page.preferences, {fullScreenTopBarReveal: false})
            compare(control.checked, false)
            if (viewer.windowsChrome)
                compare(chrome.fullScreenTopBarReveal, false)
            page.updating = false
            mouseClick(control)
            compare(revealRequests.count, 2)
            compare(revealRequests.signalArguments[1][0], true)
            if (viewer.windowsChrome) {
                chrome.fullScreenTopBarRevealRequested(true)
                compare(control.checked, true)
                chrome.fullScreenFloatingBallRequested(false)
                compare(chrome.fullScreenFloatingBall, false)
                compare(control.checked, true)
            }
        }

        function test_fullScreenFloatingBall() {
            const control = findChild(page, "fullScreenFloatingBallSwitch")
            verify(control && !control.visible)
            page.preferences = Object.assign({}, page.preferences, {fullScreenFloatingBall: true})
            verify(control.visible && control.enabled && control.checked)
            compare(control.Accessible.name, "全屏时显示悬浮球")
            mouseClick(control)
            compare(floatingBallRequests.count, 1)
            compare(floatingBallRequests.signalArguments[0][0], false)
            verify(control.checked)

            page.updating = true
            verify(!control.enabled)
            page.preferences = Object.assign({}, page.preferences, {fullScreenFloatingBall: false})
            verify(!control.checked)
            page.updating = false
            mouseClick(control)
            compare(floatingBallRequests.count, 2)
            compare(floatingBallRequests.signalArguments[1][0], true)
        }

        function test_legacyMutePreferenceHasNoControl() {
            page.preferences = Object.assign({}, page.preferences, {muteOnFocusLoss: true})
            compare(findChild(page, "muteOnFocusLossSwitch"), null)
        }
    }
}
