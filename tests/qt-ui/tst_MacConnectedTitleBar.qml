// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../desktop/app/qml/stream" as Stream

Item {
    width: 900
    height: 150

    Stream.MacConnectedTitleBar {
        id: chrome
        width: 780
        height: implicitHeight
        layoutWidth: 880
        deviceName: "测试主机"
        reduceMotion: true
    }

    SignalSpy { id: panels; target: chrome; signalName: "nativePanelRequested" }

    SignalSpy { id: displayRequests; target: chrome; signalName: "displayRequested" }
    SignalSpy { id: createRequests; target: chrome; signalName: "createDisplayRequested" }

    TestCase {
        name: "MacConnectedTitleBar"
        when: windowShown

        function test_connectedState() {
            compare(chrome.height, 44)
            compare(chrome.statusText, "已连接")
            chrome.networkPoor = true
            compare(chrome.statusText, "网络较差")
            chrome.networkPoor = false
            compare(findChild(chrome, "streamDeviceName").text, chrome.deviceName)
            verify(findChild(chrome, "displayTab:current").visible)
            verify(!findChild(chrome, "displayTab:current").enabled)
            const add = findChild(chrome, "addDisplay")
            verify(add.visible)
            verify(!add.enabled)
            verify(chrome.createDisplayUnavailableReason.length > 0)
            verify(!findChild(chrome, "endSession").visible)
        }

        function test_activeTabShapeReachesToolbarEdge() {
            const toolbar = findChild(chrome, "streamTitleBar")
            const shape = findChild(chrome, "activeDisplayTabShape")
            verify(toolbar && shape && shape.visible)
            compare(shape.mapToItem(toolbar, 0, shape.height).y, toolbar.height)
        }

        function test_connectionTitleAlignsVisibleText() {
            const originalName = chrome.deviceName
            chrome.deviceName = "chengjinlaptop"
            const toolbar = findChild(chrome, "streamTitleBar")
            const name = findChild(chrome, "streamDeviceName")
            const status = findChild(chrome, "connectionStatusLabel")
            const dot = findChild(chrome, "connectionStatusDot")
            const arrow = findChild(chrome, "connectionDetailsChevron")
            const center = toolbar.height / 2
            tryVerify(function() {
                return Math.abs(name.mapToItem(toolbar, 0, 0).y + name.inkCenter - center) <= 0.5 &&
                    Math.abs(status.mapToItem(toolbar, 0, 0).y + status.inkCenter - center) <= 0.5 &&
                    Math.abs(dot.mapToItem(toolbar, 0, dot.height / 2).y - center) <= 0.5 &&
                    Math.abs(arrow.mapToItem(toolbar, 0, arrow.height / 2).y - center) <= 0.5
            })
            chrome.deviceName = originalName
        }

        function test_displayInventoryRespectsHostCapability() {
            var physical = {id: "10", name: "主显示器", kind: "physical", ready: true}
            var virtual = {id: "20", name: "Aurora 虚拟显示器", kind: "virtual", ready: true, removable: true}
            displayRequests.clear()
            createRequests.clear()
            chrome.displaySnapshot = {activeDisplayId: "10", canCreate: true, canSelect: false,
                                      displays: [physical, virtual]}
            tryVerify(function() { return !!findChild(chrome, "displayTab:20") })
            verify(!findChild(chrome, "displayTab:20").enabled)
            verify(findChild(chrome, "addDisplay").enabled)
            mouseClick(findChild(chrome, "addDisplay"))
            compare(createRequests.count, 1)
            compare(displayRequests.count, 0)

            chrome.displayRequestBusy = true
            verify(!findChild(chrome, "addDisplay").enabled)
            verify(!findChild(chrome, "closeTab:20").enabled)
            chrome.displayRequestBusy = false
            virtual.selectable = true
            chrome.displaySnapshot = {activeDisplayId: "10", canCreate: true, canSelect: true,
                                      displays: [physical, virtual]}
            var tab = findChild(chrome, "displayTab:20")
            verify(tab.enabled)
            mouseClick(tab)
            compare(displayRequests.count, 1)
            compare(displayRequests.signalArguments[0][0], "20")
            compare(chrome.activeDisplayId, "10")
            chrome.switchingDisplayId = "20"
            verify(chrome.activeDisplayId !== chrome.switchingDisplayId)
            chrome.switchingDisplayId = ""
            chrome.displaySnapshot = {}
        }

        function test_panelActions() {
            panels.clear()
            mouseClick(findChild(chrome, "connectionStatus"))
            compare(panels.count, 1)
            compare(panels.signalArguments[0][0], "connection")
            compare(chrome.panelOpen, false)

            var controls = findChild(chrome, "controlCenter")
            mouseClick(controls)
            compare(panels.count, 2)
            compare(panels.signalArguments[1][0], "controls")
            chrome.panelKind = "controls"
            verify(controls.selected)
            verify(!findChild(chrome, "streamPanel").visible)
            chrome.panelKind = ""

            chrome.focusNativeControls()
            tryCompare(controls, "visualFocus", true)
            keyClick(Qt.Key_Space)
            compare(panels.count, 3)
            compare(panels.signalArguments[2][0], "controls")
            compare(panels.signalArguments[2][1], true)
        }

        function test_usesWindowWidthForResponsiveLayout() {
            chrome.width = 655
            chrome.layoutWidth = 761
            compare(chrome.compact, false)
            const controls = findChild(chrome, "controlCenter")
            verify(controls.showLabel)
            verify(controls.availableWidth >= controls.implicitContentWidth,
                   "Control Center needs enough room for its icon and full label")
            chrome.layoutWidth = 759
            compare(chrome.compact, true)
            verify(!controls.showLabel)
            verify(findChild(chrome, "compactDisplays").visible)
            verify(!findChild(chrome, "compactDisplays").enabled)
            chrome.layoutWidth = 400
            chrome.width = 288
            compare(chrome.tight, true)
            verify(findChild(chrome, "connectionStatus").enabled)
            verify(findChild(chrome, "controlCenter").enabled)
            chrome.layoutWidth = 880
            chrome.width = 780
        }
    }
}
