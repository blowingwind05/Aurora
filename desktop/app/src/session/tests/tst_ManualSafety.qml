// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../../qml/stream" as Stream

Item {
    width: 760
    height: 520

    Stream.StreamSessionChrome {
        id: chrome
        anchors.fill: parent
        phase: Stream.StreamSessionChrome.Connected
        reduceMotion: true
    }
    Stream.MacStreamControls { id: mac; visible: false }
    SignalSpy { id: winCalls; target: chrome; signalName: "sessionSafetyRequested" }
    SignalSpy { id: macCalls; target: mac; signalName: "safetyRequested" }

    TestCase {
        name: "ManualSafety"
        when: windowShown

        function test_manual_data() {
            return [{tag: "windows", cocoa: false}, {tag: "mac", cocoa: true}]
        }

        function test_manual(data) {
            const root = data.cocoa ? mac : chrome
            const calls = data.cocoa ? macCalls : winCalls
            chrome.visible = !data.cocoa
            mac.visible = data.cocoa
            function state(safety) {
                if (data.cocoa) mac.controlState = {sessionSafety: safety}
                else chrome.sessionSafety = safety
            }
            state({})
            if (!data.cocoa) mouseClick(findChild(chrome, "controlCenter"))
            tryVerify(() => !!findChild(root, "controlPage:input"))
            mouseClick(findChild(root, "controlPage:input"))
            const button = findChild(root, "sendCtrlAltDel")
            verify(button && !button.visible)
            state({sasAvailable: true, busy: true})
            tryVerify(() => button.visible && !button.enabled)
            compare(calls.count, 0)
            state({sasAvailable: true})
            tryVerify(() => button.enabled)
            waitForRendering(button)
            mouseClick(button)
            compare(calls.count, 1)
            compare(Array.from(calls.signalArguments[0]), ["sas", true])
            const note = findChild(root, "sasMessage")
            verify(!note.visible)
            state({sasAvailable: true, sasMessage: "被控电脑的系统策略未允许发送 Ctrl+Alt+Del。"})
            tryVerify(() => note.visible)
            state({sasAvailable: false})
            verify(!button.visible && !note.visible)
            compare(calls.count, 1)
            chrome.closePanel(false)
            mac.visible = false
        }
    }
}

