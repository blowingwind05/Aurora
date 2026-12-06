// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Controls 2.15
import "../../common"

TextField {
    id: field
    implicitHeight: 34
    leftPadding: 8
    rightPadding: 8
    topPadding: 0
    bottomPadding: 0
    verticalAlignment: TextInput.AlignVCenter
    font.family: AuroraTheme.font
    font.pixelSize: 13
    color: enabled ? AuroraTheme.ink : AuroraTheme.muted
    selectionColor: AuroraTheme.blue
    selectByMouse: true
    background: Rectangle {
        radius: 6
        color: field.enabled ? AuroraTheme.surface : AuroraTheme.subtleSurface
        border.color: field.activeFocus ? AuroraTheme.blue : AuroraTheme.fieldLine
        border.width: field.activeFocus ? 2 : 1
    }
}
