// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../desktop/app/qml" as App

Item {
    QtObject {
        id: auroraBridge
        property var state: ({windowVisible: false, reduceMotion: true})
        signal sendPreference(string action, int requestId, var preferenceValue)

        function acknowledge(id, mode, feedback) {
            state = Object.assign({}, state, {generalSettings: {
                acknowledgedRequestId: id, captureSystemKeys: mode, captureSystemKeysFeedback: feedback,
                startupAvailable: true, startupEnabled: false, closeToTray: true, trayAvailable: true,
                sleepMode: "System", startupFeedback: "", closeFeedback: "", sleepFeedback: ""
            }})
        }
    }
    QtObject {
        id: auroraMore
        property string versionLabel: ""
        property string feedbackAddress: ""
        property bool checking: false
        property bool updateAvailable: false
        property string updateVersion: ""
        property string updateNotes: ""
        property int updateProgress: -1
        property bool updateBusy: false
        signal showUpdateDetails()
        signal notice(string message)
    }
    Component { id: mainWindow; App.Main {} }
    SignalSpy { id: requests; target: auroraBridge; signalName: "sendPreference" }

    TestCase {
        name: "SettingsShortcuts"
        when: windowShown

        function test_preferenceRoundTrip() {
            const shell = createTemporaryObject(mainWindow, null)
            shell.navigationRequested("settings")
            compare(Array.from(requests.signalArguments[0]), ["read-general-settings", 1, null])
            auroraBridge.acknowledge(1, "always", "")
            const page = findChild(shell.contentItem, "liveGeneralSettings")
            const choice = findChild(page, "captureSystemKeysChoice")
            const notice = findChild(page, "captureSystemKeysFeedback")
            findChild(page, "inputTab").clicked()
            compare(choice.displayText, "始终")
            choice.activated(0)
            compare(requests.count, 1)
            const modes = ["always", "fullscreen", "never"]
            const labels = ["始终", "仅全屏时", "从不"]
            for (const index of [1, 2, 0]) {
                const previous = choice.displayText
                const id = requests.count + 1
                choice.activated(index)
                compare(requests.count, id)
                compare(Array.from(requests.signalArguments[id - 1]), ["set-capture-system-keys", id, modes[index]])
                verify(!choice.enabled)
                compare(choice.displayText, previous)
                auroraBridge.acknowledge(id, modes[index], "")
                verify(choice.enabled)
                findChild(page, "generalTab").clicked()
                findChild(page, "inputTab").clicked()
                compare(choice.displayText, labels[index])
            }
            choice.activated(2)
            auroraBridge.acknowledge(5, "always", "保存失败")
            compare(choice.displayText, "始终")
            compare(notice.text, "保存失败")
            tryCompare(notice, "text", "", 5300)
        }
    }
}
