// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Controls 2.15
import "../common"

AuroraButton {
    id: trigger
    objectName: "desktopUpdate"
    property bool available: false
    property string currentVersion
    property string version
    property string notes
    property int progress: -1
    property bool busy: false
    property bool canInstall: true
    property bool reduceMotion: false
    readonly property bool running: progress >= 0
    signal openRequested()
    signal installRequested()

    function showDetails() {
        if (available && !running && !details.visible) {
            details.keyboardOpen = visualFocus
            details.open()
        }
    }

    visible: available || running
    width: 32
    height: 32
    padding: 0
    display: AbstractButton.IconOnly
    focusPolicy: Qt.TabFocus
    text: progress === 102 ? qsTr("正在安装并重启…")
        : progress === 101 ? qsTr("远控结束后自动更新")
        : running ? qsTr("正在下载 %1%").arg(progress)
        : version ? qsTr("查看 %1 更新详情").arg(version) : qsTr("查看更新详情")
    hint: details.visible ? "" : text
    hoverFill: down ? AuroraTheme.updatePressed : AuroraTheme.updateHover
    Component.onCompleted: background.radius = 8
    onClicked: if (available && !running) openRequested()
    onRunningChanged: if (running) details.close()
    onAvailableChanged: if (!available) details.close()
    onProgressChanged: glyph.requestPaint()

    contentItem: Item {
        Canvas {
            id: glyph
            anchors.centerIn: parent
            width: AuroraTheme.mac ? 24 : 23
            height: width
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                ctx.scale(width / 24, height / 24)
                ctx.fillStyle = trigger.running ? AuroraTheme.updateTrack : AuroraTheme.blue
                ctx.beginPath()
                ctx.arc(12, 12, 10, 0, Math.PI * 2)
                ctx.fill()
                ctx.lineWidth = 2
                ctx.lineCap = "round"
                ctx.lineJoin = "round"
                ctx.beginPath()
                if (trigger.running) {
                    ctx.strokeStyle = AuroraTheme.blue
                    const start = -Math.PI / 2
                    ctx.arc(12, 12, 9, start, start + Math.min(trigger.progress, 100) * Math.PI / 50)
                } else {
                    ctx.strokeStyle = AuroraTheme.onAccent
                    ctx.moveTo(12, 6.8)
                    ctx.lineTo(12, 16.5)
                    ctx.moveTo(8, 12.5)
                    ctx.lineTo(12, 16.5)
                    ctx.lineTo(16, 12.5)
                }
                ctx.stroke()
            }
        }
    }

    Popup {
        id: details
        objectName: "updateDetails"
        property bool keyboardOpen: false
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: parent ? Math.min(412, parent.width - 28) : 412
        height: body.implicitHeight + 2 * padding
        padding: 24
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        Overlay.modal: Rectangle { color: AuroraTheme.updateBackdrop }
        enter: Transition {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: trigger.reduceMotion ? 0 : 160; easing.type: Easing.OutQuad }
        }
        onOpened: {
            scroll.contentY = 0
            later.forceActiveFocus(keyboardOpen ? Qt.TabFocusReason : Qt.OtherFocusReason)
            later.focusReason = keyboardOpen ? Qt.TabFocusReason : Qt.OtherFocusReason
        }
        background: Rectangle {
            radius: 14
            color: AuroraTheme.surface
            border.color: AuroraTheme.panelLine
            Repeater {
                model: 10
                Rectangle {
                    z: -1
                    anchors.fill: parent
                    anchors.margins: -index * 2
                    anchors.topMargin: 8 - index * 2
                    anchors.bottomMargin: -8 - index * 2
                    radius: 14 + index * 2
                    color: AuroraTheme.updateShadow
                }
            }
        }

        contentItem: Column {
            id: body
            Keys.onPressed: event => {
                if (event.key === Qt.Key_PageDown || event.key === Qt.Key_PageUp) {
                    scroll.contentY = Math.max(0, Math.min(scroll.contentHeight - scroll.height,
                        scroll.contentY + (event.key === Qt.Key_PageDown ? scroll.height : -scroll.height)))
                    event.accepted = true
                }
            }
            Row {
                id: header
                width: parent.width
                spacing: 14
                Image {
                    width: 44
                    height: 44
                    anchors.verticalCenter: parent.verticalCenter
                    source: AuroraTheme.desktopAsset("Aurora.png")
                }
                Column {
                    width: header.width - 58
                    spacing: 3
                    Text {
                        color: AuroraTheme.ink
                        font.family: AuroraTheme.font
                        width: parent.width
                        font.pixelSize: 21
                        font.weight: AuroraTheme.headingWeight
                        text: qsTr("发现新版本")
                    }
                    Row {
                        width: parent.width
                        spacing: 8
                        Text {
                            textFormat: Text.PlainText
                            font.family: AuroraTheme.font
                            font.pixelSize: 13
                            elide: Text.ElideRight
                            width: Math.min(implicitWidth, parent.width - targetVersion.width - parent.spacing)
                            color: AuroraTheme.muted
                            text: "Aurora" + (trigger.currentVersion ? " " + trigger.currentVersion : "")
                                + (trigger.version && trigger.currentVersion ? "  →" : "")
                        }
                        Text {
                            textFormat: Text.PlainText
                            font.family: AuroraTheme.font
                            font.pixelSize: 13
                            elide: Text.ElideRight
                            id: targetVersion
                            objectName: "updateTargetVersion"
                            width: Math.min(implicitWidth, parent.width * 0.5)
                            text: trigger.version
                            color: AuroraTheme.blue
                            font.weight: AuroraTheme.emphasisWeight
                        }
                    }
                }
            }
            Item { width: 1; height: 19 }
            Rectangle { width: parent.width; height: 1; color: AuroraTheme.divider }
            Item { width: 1; height: 16 }
            Text {
                color: AuroraTheme.ink
                font.family: AuroraTheme.font
                id: heading
                text: qsTr("更新内容")
                font.pixelSize: 15
                font.weight: AuroraTheme.headingWeight
            }
            Item { width: 1; height: 10 }
            Flickable {
                id: scroll
                objectName: "updateNotesScroll"
                width: parent.width
                height: Math.min(contentHeight, Math.max(44, (details.parent ? details.parent.height : 400) - 36
                    - 2 * details.padding - header.height - heading.height - actions.height - 68))
                contentHeight: lines.implicitHeight
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                Column {
                    id: lines
                    width: parent.width - 10
                    spacing: 9
                    Repeater {
                        model: trigger.notes.trim() ? trigger.notes.trim().split(/\r?\n+/) : [qsTr("暂无更新说明")]
                        Row {
                            width: lines.width
                            Text { width: 18; text: "•"; font.family: AuroraTheme.font; font.pixelSize: 14; color: AuroraTheme.blue; lineHeightMode: Text.FixedHeight; lineHeight: 22 }
                            Text {
                                color: AuroraTheme.ink
                                font.family: AuroraTheme.font
                                textFormat: Text.PlainText
                                objectName: "updateNote"
                                width: parent.width - 18
                                text: modelData.replace(/^[-*•]\s+/, "")
                                font.pixelSize: 14
                                lineHeightMode: Text.FixedHeight
                                lineHeight: 22
                                wrapMode: Text.Wrap
                                elide: Text.ElideNone
                            }
                        }
                    }
                }
            }
            Item { width: 1; height: 22 }
            Flow {
                id: actions
                width: parent.width
                spacing: 9
                layoutDirection: Qt.RightToLeft
                AuroraButton {
                    id: confirm
                    objectName: "updateConfirm"
                    primary: true
                    focusPolicy: Qt.TabFocus
                    width: Math.max(76, implicitContentWidth + 32)
                    text: !trigger.canInstall ? qsTr("查看发布页")
                        : trigger.busy ? qsTr("远控结束后更新并重启") : qsTr("更新并重启")
                    onClicked: {
                        if (!details.opened || trigger.running || !trigger.available)
                            return
                        details.close()
                        trigger.installRequested()
                    }
                }
                AuroraButton {
                    id: later
                    objectName: "updateLater"
                    text: qsTr("稍后")
                    width: 76
                    focusPolicy: Qt.TabFocus
                    onClicked: details.close()
                }
            }
        }
    }
}
