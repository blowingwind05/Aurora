// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Controls 2.15
import QtTest 1.2
import "../../desktop/app/qml/common" as Aurora

Item {
    width: 240
    height: 80

    Aurora.AuroraButton {
        id: button
        quiet: true
        icon.source: Aurora.AuroraTheme.icon("copy")
    }

    Aurora.AuroraButton {
        id: customRow
        y: 40
        width: 184
        text: "Account"
        contentItem: Item {
            Text { x: 42; text: customRow.text }
        }
    }

    TestCase {
        name: "AuroraButton"
        when: windowShown

        function test_horizontalPadding_data() {
            return [
                {tag: "quiet label", label: "重启被控服务", display: AbstractButton.TextOnly, primary: false, padding: 10},
                {tag: "primary label", label: "安装被控服务", display: AbstractButton.TextOnly, primary: true, padding: 12},
                {tag: "empty label", label: "", display: AbstractButton.TextBesideIcon, primary: false, padding: 0},
                {tag: "icon with accessible label", label: "复制", display: AbstractButton.IconOnly, primary: false, padding: 0}
            ]
        }

        function test_horizontalPadding(data) {
            button.text = data.label
            button.display = data.display
            button.primary = data.primary
            compare(button.leftPadding, data.padding)
            compare(button.rightPadding, data.padding)
            compare(button.implicitWidth, Math.max(34, button.implicitContentWidth + 2 * data.padding))
            if (data.padding === 0)
                compare(button.implicitWidth, 34)
        }

        function test_fixedWidthRowKeepsItsOwnInsets() {
            compare(customRow.contentItem.x, 0)
            compare(customRow.contentItem.width, customRow.width)
        }
    }
}
