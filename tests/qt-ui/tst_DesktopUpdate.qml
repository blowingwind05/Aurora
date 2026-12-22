// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../desktop/app/qml/shell" as Shell

Item {
    width: 320
    height: 400
    Shell.AuroraUpdateButton {
        id: button
        anchors.right: parent.right
        reduceMotion: true
    }
    QtObject {
        id: auroraBridge
        property var state: ({reduceMotion: true})
        function send(action, target, epoch) {}
    }
    QtObject {
        id: auroraMore
        property string versionLabel: "版本 1.0"
        property string feedbackAddress: ""
        property bool checking: false
        property bool updateAvailable: true
        property string updateVersion: "1.1"
        property string updateNotes: "Release"
        property int updateProgress: -1
        property bool updateBusy: false
        // Deliberately omit canInstallUpdate for older integrations.
        signal showUpdateDetails()
        signal notice(string message)
        signal request(string action)
    }
    SignalSpy { id: requests; target: auroraMore; signalName: "request" }
    SignalSpy { id: opens; target: button; signalName: "openRequested" }
    SignalSpy { id: installs; target: button; signalName: "installRequested" }

    TestCase {
        name: "DesktopUpdate"
        when: windowShown
        property var popup
        function init() {
            opens.clear()
            installs.clear()
            button.available = true
            button.version = "2.3.4"
            button.currentVersion = "2.3.3"
            button.notes = "One\nTwo"
            button.busy = false
            button.canInstall = true
            button.progress = -1
            popup = findChild(button, "updateDetails")
            verify(popup)
        }
        function cleanup() {
            popup.close()
            tryCompare(popup, "visible", false)
        }
        function test_availabilityAndProgress() {
            button.available = false
            verify(!button.visible)
            button.showDetails()
            verify(!popup.visible)
            button.available = true
            button.version = ""
            compare(button.text, "查看更新详情")
            mouseClick(button)
            compare(opens.count, 1)
            verify(!popup.visible)
            verify(!button.visualFocus)
            button.showDetails()
            tryCompare(popup, "opened", true)
            const states = [0, 46, 100, 101, 102]
            const labels = ["正在下载 0%", "正在下载 46%", "正在下载 100%", "远控结束后自动更新", "正在安装并重启…"]
            for (let i = 0; i < states.length; ++i) {
                button.progress = states[i]
                compare(button.text, labels[i])
                mouseClick(button)
                button.showDetails()
                verify(!popup.visible)
            }
            compare(opens.count, 1)
            compare(installs.count, 0)
        }
        function test_keyboard() {
            button.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Return)
            compare(opens.count, 1)
            button.showDetails()
            tryCompare(popup, "opened", true)
            const later = findChild(popup, "updateLater")
            verify(later.visualFocus)
            keyClick(Qt.Key_Escape)
            tryCompare(popup, "visible", false)
            compare(installs.count, 0)
            button.showDetails()
            tryCompare(popup, "opened", true)
            keyClick(Qt.Key_Tab)
            const confirm = findChild(popup, "updateConfirm")
            verify(confirm.visualFocus)
            keyClick(Qt.Key_Return)
            compare(installs.count, 1)
        }
        function test_mainWindow() {
            const mainWindow = Qt.createComponent("../../desktop/app/qml/Main.qml")
            compare(mainWindow.status, Component.Ready, mainWindow.errorString())
            const shell = createTemporaryObject(mainWindow, null, {width: 320, height: 400})
            verify(shell)
            const icon = findChild(shell.contentItem, "desktopUpdate")
            tryVerify(function() { return icon.visible })
            compare(icon.currentVersion, "1.0")
            compare(icon.version, auroraMore.updateVersion)
            compare(icon.notes, auroraMore.updateNotes)
            verify(icon.canInstall)
            requests.clear()
            mouseClick(icon)
            compare(requests.count, 1)
            compare(requests.signalArguments[0][0], "openUpdate")
            const dialog = findChild(icon, "updateDetails")
            verify(!dialog.visible)
            auroraMore.showUpdateDetails()
            tryCompare(dialog, "opened", true)
            auroraMore.updateBusy = true
            const action = findChild(dialog, "updateConfirm")
            compare(action.text, "远控结束后更新并重启")
            wait(30)
            mouseClick(action)
            compare(requests.count, 2)
            compare(requests.signalArguments[1][0], "installUpdate")
            auroraMore.updateProgress = 101
            compare(icon.text, "远控结束后自动更新")
            shell.visible = false
        }
        function test_details() {
            button.notes = "<b>literal</b>\n" + "long ".repeat(300)
            mouseClick(button)
            button.showDetails()
            tryCompare(popup, "opened", true)
            const confirm = findChild(popup, "updateConfirm")
            const later = findChild(popup, "updateLater")
            verify(!later.visualFocus)
            compare(findChild(popup, "updateTargetVersion").text, button.version)
            const scroll = findChild(popup, "updateNotesScroll")
            const note = findChild(scroll, "updateNote")
            compare(note.textFormat, Text.PlainText)
            compare(note.text, "<b>literal</b>")
            tryVerify(function() { return scroll.contentHeight > scroll.height })
            keyClick(Qt.Key_PageDown)
            verify(scroll.contentY > 0)
            compare(confirm.text, "更新并重启")
            button.busy = true
            compare(confirm.text, "远控结束后更新并重启")
            wait(30)
            verify(popup.height <= 364)
            verify(confirm.x >= 0 && later.x >= 0)
            mouseClick(later)
            compare(installs.count, 0)
            button.canInstall = false
            button.showDetails()
            tryCompare(popup, "opened", true)
            compare(confirm.text, "查看发布页")
            mouseClick(confirm)
            compare(installs.count, 1)
            verify(!popup.visible)
        }
    }
}
