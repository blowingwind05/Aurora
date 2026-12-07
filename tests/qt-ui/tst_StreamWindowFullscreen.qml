// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Window 2.15
import QtTest 1.2
import "../../desktop/app/qml/stream" as Stream

Item {
    width: 400
    height: 200

    Window {
        id: window
        transientParent: null
        width: 720
        height: 450
        x: 24
        y: 24

        Stream.StreamSessionChrome {
            id: chrome
            anchors.fill: parent
            deviceName: "Fullscreen fixture"
            phase: Stream.StreamSessionChrome.Connected
            canSetFullScreen: true
            canDisconnect: true
            windowsOverlays: true
            windowControls: window
            fullScreen: window.visibility === Window.FullScreen
        }
    }

    Window {
        id: otherWindow
        transientParent: null
        width: 460
        height: 300
        x: 120
        y: 75
    }

    SignalSpy { id: requests; target: chrome; signalName: "fullScreenRequested" }

    TestCase {
        name: "StreamWindowFullscreen"
        when: windowShown

        function init() {
            requests.clear()
            chrome.closePanel(false)
            chrome.revealControls = false
            window.showNormal()
            window.transientParent = null
            tryCompare(window, "visibility", Window.Windowed)
            window.requestActivate()
            tryCompare(window, "active", true)
        }

        function cleanup() {
            chrome.closePanel(false)
            otherWindow.hide()
            window.hide()
        }

        function openFloatingMenu() {
            tryVerify(function() { return chrome.overlays !== null })
            const button = chrome.overlays.floatingButton
            chrome.togglePanel("controls", button)
            tryCompare(chrome, "panelKind", "controls")
            const popup = findChild(chrome, "streamPanelOverlay")
            tryVerify(function() { return popup && popup.visible })
            const exit = findChild(popup.contentItem, "fullScreen")
            verify(exit && exit.visible && exit.enabled)
            return exit
        }

        function test_exitRequestThroughOverlay() {
            window.showFullScreen()
            tryCompare(chrome, "fullScreen", true)
            const exit = openFloatingMenu()
            compare(exit.text, "退出全屏")
            mouseClick(exit)
            tryCompare(requests, "count", 1, 1200)
            compare(requests.signalArguments[0][0], false)
            compare(chrome.panelKind, "")
            window.showNormal()
            tryCompare(chrome, "fullScreen", false)
            compare(chrome.contentTop, chrome.barHeight)
        }

        function test_exitActionHasNoPersistentHighlight() {
            window.showFullScreen()
            tryCompare(chrome, "fullScreen", true)
            const exit = openFloatingMenu()
            compare(exit.text, "退出全屏")
            compare(exit.selected, false)
        }

        function test_panelClosesWhenAnotherWindowActivates() {
            const anchor = findChild(chrome, "connectionStatus")
            chrome.togglePanel("connection", anchor)
            const popup = findChild(chrome, "streamPanelOverlay")
            tryCompare(popup, "visible", true)
            tryCompare(popup, "active", true)
            otherWindow.show()
            otherWindow.transientParent = null
            otherWindow.requestActivate()
            tryCompare(otherWindow, "active", true)
            tryCompare(popup, "visible", false, 800)
            compare(chrome.panelKind, "")
        }
    }
}
