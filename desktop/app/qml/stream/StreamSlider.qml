// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Controls 2.15
import "../common" as Aurora

Slider {
    id: slider
    height: 20
    padding: 0
    readonly property color accent: enabled ? Aurora.AuroraTheme.blue : Aurora.AuroraTheme.disabled

    background: Rectangle {
        x: slider.leftPadding
        width: slider.availableWidth
        height: 4
        y: (slider.height - height) / 2
        radius: 3
        color: Aurora.AuroraTheme.divider
        border.color: Aurora.AuroraTheme.frameLine

        Rectangle {
            x: 1
            y: 1
            width: Math.max(0, slider.position * (parent.width - 2))
            height: parent.height - 2
            radius: 3
            color: slider.accent
        }
    }

    handle: Rectangle {
        implicitWidth: 15
        implicitHeight: 15
        x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
        y: (slider.height - height) / 2
        radius: 8
        color: slider.accent
        border.width: slider.visualFocus ? 2 : 0
        border.color: Aurora.AuroraTheme.ink
    }
}
