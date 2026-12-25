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
    SignalSpy { id: revealRequests; target: page; signalName: "fullScreenTopBarRevealRequested" }
    SignalSpy { id: floatingBallRequests; target: page; signalName: "fullScreenFloatingBallRequested" }
    SignalSpy { id: captureRequests; target: page; signalName: "captureSystemKeysRequested" }

    TestCase {
        name: "GeneralSettingsFocusMute"
        when: windowShown

        function init() {
            page.selectTab(false, Qt.OtherFocusReason)
            page.preferences = {closeToTray: true, startupEnabled: true, startupAvailable: true,
                                trayAvailable: true, sleepMode: "System"}
            page.updating = false
            page.startupFeedback = ""
            revealRequests.clear()
            floatingBallRequests.clear()
            captureRequests.clear()
        }

        function test_settingsTabNavigation() {
            const general = findChild(page, "generalTab")
            const input = findChild(page, "inputTab")
            const capture = findChild(page, "captureSystemKeysChoice")
            const startup = findChild(page, "startupSwitch")
            const sleep = findChild(page, "sleepChoice")
            verify(general.selected && startup.visible && sleep.visible && !capture.visible)
            general.forceActiveFocus()
            keyClick(Qt.Key_Left)
            verify(input.activeFocus && input.selected)
            verify(!startup.visible && !sleep.visible && capture.visible)
            compare(capture.Accessible.name, "发送系统快捷键到被控端")
            compare(capture.displayText, "始终")
            keyClick(Qt.Key_Right)
            verify(general.activeFocus && general.selected)
            keyClick(Qt.Key_End)
            verify(input.activeFocus)
            keyClick(Qt.Key_Home)
            verify(general.activeFocus)
            keyClick(Qt.Key_Tab)
            verify(startup.activeFocus)
            mouseClick(input)
            keyClick(Qt.Key_Tab)
            verify(capture.activeFocus)
            keyClick(Qt.Key_Down)
            compare(captureRequests.count, 1)
            compare(captureRequests.signalArguments[0][0], "fullscreen")
            compare(capture.displayText, "始终")
            keyClick(Qt.Key_Tab, Qt.ShiftModifier)
            verify(input.activeFocus)
            page.preferences = null
            verify(!capture.enabled)
        }

        function test_compactSettingsScroll() {
            const small = Qt.createComponent("../../desktop/app/qml/pages/GeneralSettingsPage.qml")
            const view = createTemporaryObject(small, page, {width: 340, height: 280, preferences: page.preferences})
            const scroll = findChild(view, "settingsScroll")
            const input = findChild(view, "inputTab")
            const capture = findChild(view, "captureSystemKeysChoice")
            tryVerify(function() { return scroll.contentHeight > scroll.height })
            const top = input.mapToItem(view, 0, 0).y
            scroll.contentY = scroll.contentHeight - scroll.height
            compare(input.mapToItem(view, 0, 0).y, top)
            mouseClick(input)
            tryVerify(function() { return scroll.contentHeight <= scroll.height })
            compare(scroll.contentY, 0)
            verify(capture.visible)
            const bottomRight = capture.mapToItem(scroll, capture.width, capture.height)
            verify(bottomRight.x <= scroll.width && bottomRight.y <= scroll.height)
        }

        function test_videoChoicesRemoved() {
            for (const name of ["videoCodecChoice", "videoDecoderChoice", "videoHdrSwitch"])
                verify(!findChild(page, name))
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
