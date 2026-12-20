// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Controls 2.15

Button {
    id: control
    property bool selected: false
    property bool primary: false
    property bool quiet: false
    property bool danger: false
    readonly property bool hasLabel: text.length > 0 && display !== AbstractButton.IconOnly
    // Fixed-width sidebar rows position their own icon and text inside an unsized contentItem.
    readonly property int labelPadding: hasLabel && implicitContentWidth > 0 ? (primary ? 12 : 10) : 0
    property string hint: ""
    property color hoverFill: danger ? AuroraTheme.dangerHover : AuroraTheme.hover
    property int focusOffset: 0
    property color foreground: primary ? AuroraTheme.onAccent : !enabled ? AuroraTheme.disabled
        : danger ? (quiet && !(hovered || down || visualFocus) ? AuroraTheme.muted : AuroraTheme.danger)
        : selected || (quiet && (hovered || visualFocus)) ? AuroraTheme.blue
        : quiet ? AuroraTheme.muted : hovered ? AuroraTheme.hoverInk : AuroraTheme.ink
    opacity: primary && !enabled ? AuroraTheme.disabledPrimaryOpacity : 1

    flat: false
    hoverEnabled: true
    leftPadding: labelPadding
    rightPadding: labelPadding
    topPadding: 0
    bottomPadding: 0
    leftInset: 0
    rightInset: 0
    topInset: 0
    bottomInset: 0
    implicitWidth: Math.max(34, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: 34
    spacing: 5
    font.family: AuroraTheme.font
    font.pixelSize: 13
    font.weight: primary ? AuroraTheme.emphasisWeight : Font.Normal
    palette.buttonText: foreground
    icon.color: foreground
    icon.width: 16
    icon.height: 16

    Accessible.name: text
    AuroraToolTip {
        id: tooltip
        anchorItem: control
        text: control.hint
        active: control.enabled && !control.down && control.hovered
        focused: control.enabled && !control.down && control.visualFocus
    }

    Connections {
        target: control
        function onClicked() { tooltip.dismiss() }
    }

    background: Rectangle {
        radius: 7
        color: control.primary && control.danger ? AuroraTheme.danger
            : control.primary ? (control.enabled && (control.hovered || control.down) ? AuroraTheme.blueHover : AuroraTheme.blue)
            : control.selected ? AuroraTheme.selected
            : control.enabled && (control.hovered || control.down) ? control.hoverFill : AuroraTheme.clear
        border.width: control.visualFocus && control.focusOffset === 0 ? 2 : 0
        border.color: AuroraTheme.blue

        Rectangle {
            anchors.fill: parent
            anchors.margins: -control.focusOffset - border.width
            visible: control.visualFocus && control.focusOffset > 0
            radius: parent.radius + control.focusOffset + border.width
            color: AuroraTheme.clear
            border.width: 2
            border.color: AuroraTheme.blue
        }
    }

    Keys.onReturnPressed: control.clicked()
    Keys.onEnterPressed: control.clicked()
}
