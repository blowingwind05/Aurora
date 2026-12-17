// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Window 2.15
import QtTest 1.2
import "../../desktop/app/qml/stream" as Stream

Item {
    width: 400
    height: 200

    component SessionFixture: Window {
        id: owner
        property alias chrome: chrome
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
            connectionMetrics: ({resolution: "2560 × 1440", latency: "17 ms"})
            preferences: ({audioConfiguration: {value: "stereo", writable: true, options: [
                {value: "stereo", label: "立体声"}, {value: "5.1", label: "5.1 环绕声"}]}})
            onFullScreenFloatingBallRequested: enabled => fullScreenFloatingBall = enabled
            onFullScreenTopBarRevealRequested: enabled => fullScreenTopBarReveal = enabled
            windowsOverlays: true
            windowControls: owner
            fullScreen: owner.visibility === Window.FullScreen
        }
    }
    Component { id: sessionFixture; SessionFixture {} }
    Component {
        id: nativeSessionFixture
        Stream.NativeSessionWindow {
            transientParent: null
            deviceName: "Resize fixture"
            session: QtObject {
                property bool fullScreen: false
                signal topBarRevealRequested()
                property bool videoReady: true
                property var lastViewport: Qt.rect(0, 0, 0, 0)
                property int viewportUpdates: 0
                property var controlState: ({})
                property var displayState: ({})
                property int displayListRequests: 0
                property var connectionMetrics: ({})
                property var sessionSafety: ({})
                property var audioGain: ({})
                property bool networkPoor: false
                property var privacyScreen: null
                property string privacyScreenMessage: ""
                property var privacyAppearance: ({})
                function setViewport(rect, suppressed) {
                    lastViewport = rect
                    viewportUpdates += 1
                }
                function requestStop() {}
                function requestDisplay(operation) {
                    if (operation === "list")
                        displayListRequests += 1
                }
            }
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

    SignalSpy { id: requests; target: tests.chrome; signalName: "fullScreenRequested" }

    TestCase {
        id: tests
        name: "StreamWindowFullscreen"
        when: windowShown
        property var window
        readonly property var chrome: window ? window.chrome : null

        function init() {
            if (typeof failOnWarning === "function")
                failOnWarning(/Binding loop detected/)
            requests.clear()
            window = createTemporaryObject(sessionFixture, null)
            window.showNormal()
            window.transientParent = null
            tryCompare(window, "visibility", Window.Windowed)
            window.requestActivate()
            tryCompare(window, "active", true)
            mouseMove(window.contentItem, 180, 150)
            waitForRendering(window.contentItem)
        }

        function cleanup() {
            chrome.closePanel(false)
            otherWindow.hide()
            window.hide()
        }

        function openFloatingMenu() {
            tryVerify(function() { return chrome.overlays !== null })
            const button = chrome.overlays.floatingButton
            moveOffTopEdge()
            tryCompare(button.Window.window, "visible", true)
            mouseClick(button)
            tryCompare(chrome, "panelKind", "controls")
            const popup = findChild(chrome, "streamPanelOverlay")
            tryVerify(function() { return popup && popup.visible })
            const exit = findChild(popup.contentItem, "fullScreen")
            verify(exit && exit.visible && exit.enabled)
            return exit
        }

        function moveOffTopEdge() {
            const toolbar = findChild(chrome, "streamToolbarOverlay")
            if (toolbar.visible)
                mouseMove(toolbar.contentItem, 180, 150)
            mouseMove(window.contentItem, 180, 150)
        }

        function openFloatingDetails() {
            openFloatingMenu()
            const popup = findChild(chrome, "streamPanelOverlay")
            const entry = findChild(popup.contentItem, "controlConnectionDetails")
            verify(entry.visible)
            compare(entry.text, "连接详情")
            mouseClick(entry)
            tryCompare(chrome, "panelKind", "connection")
            compare(chrome.panelAnchor, chrome.overlays.floatingButton)
            compare(chrome.floatingPanel, true)
            compare(chrome.controlsVisible, false)
            compare(findChild(popup.contentItem, "metric:画面分辨率").text, "2560 × 1440")
        }

        function test_floatingDetailsDismissal_data() {
            return [{tag: "ball"}, {tag: "escape"}, {tag: "outside"}]
        }

        function test_floatingDetailsDismissal(data) {
            window.showFullScreen()
            openFloatingDetails()
            const popup = findChild(chrome, "streamPanelOverlay")
            tryVerify(function() { return popup.activeFocusItem !== null })
            if (data.tag === "ball") {
                mouseClick(chrome.overlays.floatingButton)
            } else if (data.tag === "escape") {
                keyClick(Qt.Key_Escape)
                tryCompare(chrome, "panelKind", "controls")
                tryCompare(findChild(popup.contentItem, "controlConnectionDetails"), "activeFocus", true)
                keyClick(Qt.Key_Escape)
            } else {
                mouseClick(window.contentItem, 80, chrome.height - 30)
                window.requestActivate()
            }
            tryCompare(popup, "visible", false)
            compare(chrome.panelKind, "")
            compare(chrome.controlsVisible, false)
        }

        function test_dragPlacementAndResize() {
            window.showFullScreen()
            openFloatingMenu()
            const overlays = chrome.overlays
            const ball = overlays.floatingButton
            const popup = findChild(chrome, "streamPanelOverlay")
            const panel = findChild(popup.contentItem, "streamPanel")
            const size = overlays.floatingSize
            const inset = overlays.floatingInset
            compare(overlays.floatingX, chrome.width - size - inset)
            compare(overlays.floatingY, inset)
            compare(popup.x + popup.width, window.x + overlays.floatingX + size)
            compare(popup.y, window.y + inset + size + 6)

            const start = ball.mapToGlobal(20, 20)
            const dx = 40 - overlays.floatingX
            const dy = chrome.height - 2 * inset - size
            mousePress(ball, 20, 20)
            mouseMove(ball, 22, 20, 5, Qt.LeftButton)
            compare(chrome.floatingPanel, true)
            mouseMove(ball, 20 + dx, 20 + dy, 5, Qt.LeftButton)
            tryCompare(overlays, "floatingX", 40)
            tryCompare(overlays, "floatingY", chrome.height - inset - size)
            compare(chrome.panelOpen, false)
            // Deliver the same global position again after the tool window has moved.
            const local = ball.mapFromGlobal(start.x + dx, start.y + dy)
            mouseMove(ball, local.x, local.y, 5, Qt.LeftButton)
            compare(overlays.floatingX, 40)
            mouseMove(ball, local.x + 10, local.y, 5, Qt.LeftButton)
            tryCompare(overlays, "floatingX", 50)
            mouseRelease(ball, local.x, local.y)
            compare(overlays.floatingX, 50)
            compare(overlays.floatingY, chrome.height - inset - size)
            compare(chrome.panelOpen, false)

            openFloatingMenu()
            compare(popup.x, window.x + overlays.floatingX)
            tryCompare(panel, "floatingAbove", true)
            compare(popup.y + popup.height, window.y + overlays.floatingY - 6)
            mouseClick(findChild(popup.contentItem, "controlPage:audio"))
            const choice = findChild(popup.contentItem, "audioConfigurationSelect")
            mouseClick(choice)
            tryCompare(choice.popup, "opened", true)
            const list = choice.popup.contentItem
            const origin = list.mapToItem(popup.contentItem, 0, 0)
            verify(origin.y >= choice.popup.topPadding)
            verify(origin.y + list.height + choice.popup.bottomPadding <= popup.height)
            choice.popup.close()
            chrome.closePanel(false)

            mousePress(ball, 20, 20)
            mouseMove(ball, chrome.width + 100, 120, 5, Qt.LeftButton)
            compare(overlays.floatingX, chrome.width - size - inset)
            compare(overlays.floatingY, chrome.height - size - inset)
            mouseRelease(ball, 20, 20)
            window.showNormal()
            window.width = 400
            window.height = 280
            tryCompare(overlays, "floatingX", 400 - inset - size)
            tryCompare(overlays, "floatingY", 280 - inset - size)
        }

        function test_floatingKeyboardActivation_data() {
            return [{tag: "return", key: Qt.Key_Return}, {tag: "enter", key: Qt.Key_Enter},
                    {tag: "space", key: Qt.Key_Space}]
        }

        function test_floatingKeyboardActivation(data) {
            window.showFullScreen()
            openFloatingDetails()
            const popup = findChild(chrome, "streamPanelOverlay")
            tryVerify(function() { return popup.activeFocusItem !== null })
            keyClick(Qt.Key_Escape)
            tryCompare(chrome, "panelKind", "controls")
            keyClick(Qt.Key_Escape)
            const ball = chrome.overlays.floatingButton
            tryCompare(ball, "activeFocus", true)
            keyClick(data.key)
            tryCompare(chrome, "panelKind", "controls")
            compare(chrome.floatingPanel, true)
        }

        function test_dockAndStow_data() {
            return [{tag: "left", side: "left"}, {tag: "right", side: "right"},
                    {tag: "bottom", side: "bottom"}]
        }

        function test_dockAndStow(data) {
            window.showFullScreen()
            chrome.fullScreenTopBarReveal = false
            const overlays = chrome.overlays
            const ball = overlays.floatingButton
            tryCompare(ball.Window.window, "visible", true)
            const x = data.side === "left" ? 18 : data.side === "right" ? chrome.width - 62 : chrome.width / 2
            const y = data.side === "bottom" ? chrome.height - 65 : 95
            const dx = x - overlays.floatingX
            const dy = y - overlays.floatingY
            mousePress(ball, 20, 20)
            mouseMove(ball, 20 + dx, 20 + dy, 5, Qt.LeftButton)
            mouseRelease(ball, 20, 20)
            compare(overlays.dockSide, "")
            mouseMove(ball, -60, -60)
            mouseMove(window.contentItem, 150, 200)
            wait(300)
            compare(overlays.dockSide, "")
            tryCompare(overlays, "dockSide", data.side, 1200)
            tryCompare(ball, "width", data.side === "bottom" ? 42 : 18)
            tryCompare(ball, "height", data.side === "bottom" ? 18 : 42)
            const orb = ball.Window.window
            if (data.side === "left") compare(orb.x, window.x)
            if (data.side === "right") compare(orb.x + orb.width, window.x + chrome.width)
            if (data.side === "bottom") compare(orb.y + orb.height, window.y + chrome.height)
            mouseMove(ball, 5, 5)
            tryCompare(ball, "width", 42)
            tryCompare(ball, "height", 42)
            mouseClick(ball)
            tryCompare(chrome, "floatingPanel", true)
            mouseMove(ball, -60, -60)
            chrome.closePanel(false)
            tryCompare(overlays, "stowed", true)
        }

        function test_initialAutoDockWithoutDrag() {
            window.showFullScreen()
            chrome.fullScreenTopBarReveal = false
            const overlays = chrome.overlays
            const ball = overlays.floatingButton
            tryCompare(ball.Window.window, "visible", true)
            mouseMove(window.contentItem, 150, 200)
            compare(overlays.dockSide, "")
            tryCompare(overlays, "dockSide", "right", 3500)
            tryCompare(overlays, "stowed", true, 800)
            tryCompare(ball, "width", 18)
        }

        function test_controlsRemainAnchoredWithoutOrb() {
            window.showFullScreen()
            openFloatingMenu()
            const popup = findChild(chrome, "streamPanelOverlay")
            mouseClick(findChild(popup.contentItem, "controlPage:controls"))
            const left = popup.x
            const top = popup.y
            mouseClick(findChild(popup.contentItem, "floatingBallSwitch"))
            tryCompare(chrome.overlays.floatingButton.Window.window, "visible", false)
            compare(chrome.floatingPanel, true)
            compare(popup.x, left)
            compare(popup.y, top)
            mouseClick(findChild(popup.contentItem, "topBarRevealSwitch"))
            compare(chrome.fullScreenTopBarReveal, false)
            chrome.closePanel(false)
            const toolbar = findChild(chrome, "streamToolbarOverlay")
            tryCompare(toolbar, "visible", false)
            chrome.revealTopBarFromShortcut()
            tryCompare(toolbar, "height", chrome.barHeight)
            tryCompare(toolbar, "active", true)
            tryCompare(findChild(toolbar.contentItem, "controlCenter"), "activeFocus", true)
            keyClick(Qt.Key_Escape)
            tryCompare(toolbar, "visible", false)
        }

        function test_topEdgeRevealSetting() {
            window.showFullScreen()
            const toolbar = findChild(chrome, "streamToolbarOverlay")
            tryCompare(toolbar, "visible", true)
            moveOffTopEdge()
            tryCompare(toolbar, "height", 2)
            mouseMove(toolbar.contentItem, 100, 1)
            tryCompare(chrome, "controlsVisible", true)
            compare(toolbar.height, chrome.barHeight)
            chrome.fullScreenTopBarReveal = false
            tryCompare(toolbar, "visible", false)
            mouseMove(window.contentItem, 105, 1)
            compare(chrome.controlsVisible, false)
            openFloatingDetails()
            compare(toolbar.visible, false)
            mouseClick(chrome.overlays.floatingButton)
            chrome.fullScreenTopBarReveal = true
            tryCompare(toolbar, "visible", true)
            mouseMove(toolbar.contentItem, 110, 1)
            tryCompare(chrome, "controlsVisible", true)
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
            tryVerify(function() { return popup.activeFocusItem !== null })
            otherWindow.show()
            otherWindow.transientParent = null
            otherWindow.requestActivate()
            tryCompare(otherWindow, "active", true)
            tryCompare(popup, "visible", false, 800)
            compare(chrome.panelKind, "")
        }

        function test_nativeSessionReveal_data() {
            return [{tag: "worker"}, {tag: "local"}]
        }

        function test_nativeSessionReveal(data) {
            const viewer = createTemporaryObject(nativeSessionFixture, null)
            if (!viewer.windowsChrome) { skip("Windows session overlay"); return }
            viewer.session.fullScreen = true
            viewer.showFullScreen()
            viewer.requestActivate()
            tryCompare(viewer, "active", true)
            const toolbar = findChild(viewer, "streamToolbarOverlay")
            const chrome = findChild(toolbar.contentItem, "streamTitleBar").session
            chrome.fullScreenFloatingBall = false
            chrome.fullScreenTopBarReveal = false
            tryCompare(toolbar, "visible", false)
            if (data.tag === "worker") {
                viewer.session.topBarRevealRequested()
            } else {
                viewer.requestActivate()
                viewer.contentItem.forceActiveFocus()
                tryCompare(viewer.contentItem, "activeFocus", true)
                keyClick(Qt.Key_Z, Qt.ControlModifier | Qt.AltModifier | Qt.ShiftModifier)
            }
            tryCompare(toolbar, "active", true)
            tryCompare(findChild(toolbar.contentItem, "controlCenter"), "activeFocus", true)
            keyClick(Qt.Key_Return)
            tryCompare(chrome, "panelKind", "controls")
            compare(viewer.session.displayListRequests, 1)
            tryCompare(findChild(chrome, "streamPanelOverlay"), "active", true)
            keyClick(Qt.Key_Escape)
            tryCompare(chrome, "panelOpen", false)
            tryCompare(findChild(toolbar.contentItem, "controlCenter"), "activeFocus", true)
            keyClick(Qt.Key_Escape)
            tryCompare(toolbar, "visible", false)
            viewer.hide()
        }

        function test_nativeDisplayMenuRefreshesWhenIdle() {
            const viewer = createTemporaryObject(nativeSessionFixture, null)
            if (!viewer.windowsChrome) { skip("Windows display controls"); return }
            const inventory = {
                activeDisplayId: "1",
                canSelect: true,
                displays: [{ id: "1", name: "Primary", kind: "physical", selectable: true }]
            }
            viewer.session.displayState = inventory
            viewer.showNormal()
            viewer.requestActivate()
            tryCompare(viewer, "active", true)

            const toolbar = findChild(viewer, "streamTitleBar")
            const chrome = toolbar.session
            tryVerify(function() { return toolbar.displayEntry() && toolbar.displayEntry().enabled })
            mouseClick(toolbar.displayEntry())
            tryCompare(chrome, "panelKind", "displays")
            compare(viewer.session.displayListRequests, 1)
            chrome.closePanel(false)

            viewer.session.displayState = Object.assign({}, inventory, { busy: true })
            tryVerify(function() { return toolbar.displayEntry() && toolbar.displayEntry().enabled })
            mouseClick(toolbar.displayEntry())
            tryCompare(chrome, "panelKind", "displays")
            compare(viewer.session.displayListRequests, 1)
            viewer.hide()
        }

        function test_nativeSessionWindowResizesFreelyWithoutAspectLock() {
            const viewer = createTemporaryObject(nativeSessionFixture, null)
            verify(viewer !== null)
            viewer.showNormal()
            viewer.transientParent = null
            tryCompare(viewer, "visibility", Window.Windowed)
            tryCompare(viewer, "visible", true)

            const inset = viewer.windowsChrome ? 5 : 0
            compare(viewer.resizeInset, inset)
            compare(viewer.videoViewport.x, inset)
            compare(viewer.videoViewport.y, viewer.videoTop)
            compare(viewer.videoViewport.width, viewer.width - inset * 2)
            compare(viewer.videoViewport.height, viewer.height - viewer.videoTop - inset)
            tryCompare(viewer.session, "lastViewport", viewer.videoViewport)

            const edges = [
                Qt.LeftEdge, Qt.RightEdge, Qt.TopEdge, Qt.BottomEdge,
                Qt.LeftEdge | Qt.TopEdge, Qt.RightEdge | Qt.TopEdge,
                Qt.LeftEdge | Qt.BottomEdge, Qt.RightEdge | Qt.BottomEdge
            ]
            for (let i = 0; i < edges.length; ++i) {
                const handle = findChild(viewer.contentItem, "streamResizeHandle-" + edges[i])
                if (viewer.windowsChrome)
                    verify(handle !== null && handle.visible)
                else
                    compare(handle, null)
            }

            // Resize to a non-16:9 tall shape to confirm no aspect ratio lock.
            viewer.width = 520
            viewer.height = 610
            tryCompare(viewer, "width", 520)
            tryCompare(viewer, "height", 610)
            tryCompare(viewer.session, "lastViewport", Qt.rect(inset, viewer.videoTop, 520 - inset * 2, 610 - viewer.videoTop - inset))

            // Maximized and fullscreen remove the resize border so video fills edge-to-edge.
            viewer.showMaximized()
            tryCompare(viewer, "visibility", Window.Maximized)
            tryCompare(viewer, "resizeInset", 0)
            compare(viewer.videoViewport.x, 0)
            tryVerify(() => viewer.videoViewport.width === viewer.width
                      && viewer.videoViewport.height === viewer.height - viewer.videoTop)
            tryCompare(viewer.session, "lastViewport", viewer.videoViewport)
            compare(findChild(viewer.contentItem, "streamResizeHandle-" + Qt.RightEdge), null)

            viewer.session.fullScreen = true
            viewer.showFullScreen()
            tryCompare(viewer, "visibility", Window.FullScreen)
            tryCompare(viewer, "resizeInset", 0)
            tryVerify(() => viewer.videoViewport.width === viewer.width && viewer.videoViewport.height === viewer.height)
            compare(viewer.videoViewport, Qt.rect(0, 0, viewer.width, viewer.height))
            tryCompare(viewer.session, "lastViewport", viewer.videoViewport)

            viewer.session.fullScreen = false
            viewer.showNormal()
            tryCompare(viewer, "visibility", Window.Windowed)
            tryCompare(viewer, "resizeInset", inset)
            viewer.hide()
        }
    }
}
