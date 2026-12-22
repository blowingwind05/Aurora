// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../desktop/app/qml/shell" as Shell
import "../../desktop/app/qml/common" as Aurora

Item {
    width: 500
    height: 440
    Shell.AuroraSidebar {
        id: sidebar
        width: compact ? 52 : 184
        height: parent.height
        reduceMotion: true
    }
    SignalSpy { id: requests; target: sidebar; signalName: "moreRequested" }

    TestCase {
        name: "DesktopLogExport"
        when: windowShown

        function test_menu_data() {
            return [{tag: "expanded", compact: false}, {tag: "compact", compact: true}]
        }
        function test_menu(data) {
            sidebar.compact = data.compact
            requests.clear()
            mouseClick(findChild(sidebar, "navMore"))
            const menu = findChild(sidebar, "sidebarMenu")
            tryCompare(menu, "opened", true)
            const entry = findChild(sidebar, "exportLogs")
            const source = findChild(sidebar, "moreSourceMenu")
            const update = findChild(sidebar, "checkUpdates")
            compare(entry.text, "导出日志")
            compare(entry.y, update.y + update.height)
            compare(source.y, entry.y + entry.height)
            compare(entry.height, source.height)
            compare(entry.icon.width, source.icon.width)
            compare(entry.icon.height, source.icon.height)
            compare(entry.icon.color, source.icon.color)
            compare(entry.icon.source.toString(), Aurora.AuroraTheme.icon("file-down").toString())
            mouseClick(entry)
            tryCompare(menu, "visible", false)
            compare(requests.count, 1)
            compare(requests.signalArguments[0][0], "exportLogs")
        }
    }
}
