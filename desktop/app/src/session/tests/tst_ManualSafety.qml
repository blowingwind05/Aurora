// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../../qml/stream" as Stream

Item {
    width: 760
    height: 520

    Stream.StreamControlPreferences {
        id: inputs
        values: ({"mouse-buttons-swap": "off", "reverse-scroll-direction": "off"})
        writable: true
    }
    Stream.StreamSessionChrome {
        id: chrome
        anchors.fill: parent
        phase: Stream.StreamSessionChrome.Connected
        reduceMotion: true
        preferences: inputs.settings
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
                if (data.cocoa) mac.controlState = {sessionSafety: safety, preferences: inputs.values,
                                                    inputWritable: true, settingsWritable: true}
                else chrome.sessionSafety = safety
            }
            state({})
            if (!data.cocoa) mouseClick(findChild(chrome, "controlCenter"))
            tryVerify(() => !!findChild(root, "controlPage:input"))
            mouseClick(findChild(root, "controlPage:input"))
            tryVerify(() => !!findChild(root, "clipboardSync"))
            for (const safety of [{}, {sasAvailable: true, busy: true},
                                  {sasAvailable: true, sasMessage: "发送失败"}, {sasAvailable: false}]) {
                state(safety)
                for (const name of ["clipboardSync", "swapMouseButtons", "reverseScroll"])
                    verify(findChild(root, name).visible, name)
                verify(!findChild(root, "sendCtrlAltDel"))
                verify(!findChild(root, "sasMessage"))
                compare(calls.count, 0)
            }
            chrome.closePanel(false)
            mac.visible = false
        }
    }
}

