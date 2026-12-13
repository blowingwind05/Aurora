// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../desktop/app/qml/stream" as Stream

Item {
    width: 500
    height: 620

    Stream.StreamControlPreferences {
        id: projection
        writable: true
    }

    QtObject {
        id: mockSession
        readonly property var preferences: projection.settings
        readonly property bool canSetFullScreen: false
        readonly property bool fullScreen: false
        readonly property bool canDisconnect: true
        readonly property bool mouseCaptured: false
        readonly property var mouseMode: null
        readonly property string videoSettingsMessage: ""
        readonly property var privacyScreen: null
        readonly property string privacyScreenMessage: ""
        readonly property bool privacyAppearanceAvailable: false
        property var clipboardSync: null
        property string clipboardSyncMessage: ""
        property bool hasUnlockPassword: false
        property string autoUnlockMessage: ""
        signal clipboardSyncRequested(bool enabled)
        signal autoUnlockRequested(bool enabled)
        signal manageUnlockPasswordRequested(bool enableAfterSave)
        onClipboardSyncRequested: function(enabled) {
            projection.values = ({"clipboard-sync": enabled ? "on" : "off"})
        }
        onAutoUnlockRequested: function(enabled) {
            projection.values = ({autoUnlock: {value: enabled, writable: true}})
        }
    }

    Loader {
        id: panel
        width: 320
        Component.onCompleted: setSource(Qt.resolvedUrl("../../desktop/app/qml/stream/StreamControlCenter.qml"),
            {session: mockSession})
    }
    readonly property var controls: panel.item
    SignalSpy { id: manage; target: mockSession; signalName: "manageUnlockPasswordRequested" }

    TestCase {
        name: "StreamDesktopPreferences"
        when: windowShown

        function init() {
            panel.visible = true
            controls.page = ""
            projection.values = ({})
            mockSession.clipboardSync = null
            mockSession.hasUnlockPassword = false
            mockSession.clipboardSyncMessage = ""
            mockSession.autoUnlockMessage = ""
            manage.clear()
        }

        function test_input() {
            mouseClick(findChild(controls, "controlPage:input"))
            const toggle = findChild(controls, "clipboardSync")
            const note = findChild(controls, "clipboardSyncNote")
            verify(toggle.setting.value)
            verify(toggle.enabled)
            mouseClick(toggle)
            compare(toggle.setting.value, false)
            mouseClick(toggle)
            compare(toggle.setting.value, true)
            compare(note.visible, false)
            mockSession.clipboardSyncMessage = "剪贴板文本超过 256 KB，已跳过同步"
            compare(note.visible, true)
            compare(note.text, mockSession.clipboardSyncMessage)
            mockSession.clipboardSync = ({value: false, writable: false})
            compare(toggle.setting.value, false)
            compare(toggle.enabled, false)
        }

        function test_safety() {
            mouseClick(findChild(controls, "controlPage:safety"))
            const toggle = findChild(controls, "autoUnlock")
            compare(toggle.setting.value, false)
            mouseClick(toggle)
            compare(toggle.setting.value, false)
            compare(manage.count, 1)
            compare(manage.signalArguments[0][0], true)
            const button = findChild(controls, "manageUnlockPassword")
            compare(button.text, "设置解锁密码")
            mockSession.hasUnlockPassword = true
            compare(button.text, "更新解锁密码")
            mouseClick(toggle)
            compare(toggle.setting.value, true)
            compare(manage.count, 1)
            mouseClick(button)
            compare(manage.count, 2)
            compare(manage.signalArguments[1][0], false)
            const note = findChild(controls, "autoUnlockMessage")
            compare(note.visible, false)
            mockSession.autoUnlockMessage = "已保存"
            compare(note.visible, false)
            for (const message of ["已自动解锁远端桌面", "远端桌面已解锁"]) {
                mockSession.autoUnlockMessage = message
                compare(note.text, "")
                compare(note.visible, false)
            }
            mockSession.autoUnlockMessage = "请先保存此设备的解锁密码"
            compare(note.visible, true)
            compare(note.text, mockSession.autoUnlockMessage)
        }

        function test_safetyNoticesExpireAndDoNotReturn() {
            controls.page = "safety"
            const unlock = findChild(controls, "autoUnlockMessage")
            mockSession.autoUnlockMessage = "无法读取已保存的密码，请手动解锁"
            verify(unlock.visible)

            controls.page = "input"
            const clipboard = findChild(controls, "clipboardSyncNote")
            mockSession.clipboardSyncMessage = "正在连接被控端辅助服务…"
            verify(clipboard.visible)
            compare(clipboard.text, mockSession.clipboardSyncMessage)
            tryCompare(clipboard, "visible", false, 5300)

            controls.page = "safety"
            compare(findChild(controls, "autoUnlockMessage").visible, false)
            mockSession.autoUnlockMessage = "检查中…"
            verify(findChild(controls, "autoUnlockMessage").visible)
            mockSession.autoUnlockMessage = "自动解锁未成功，请手动输入密码"
            verify(findChild(controls, "autoUnlockMessage").visible)
            panel.visible = false
            panel.visible = true
            controls.page = "safety"
            compare(findChild(controls, "autoUnlockMessage").visible, false)
        }
    }
}
