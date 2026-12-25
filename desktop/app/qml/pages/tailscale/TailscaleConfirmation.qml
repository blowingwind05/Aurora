// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Window 2.15
import "../../common"

Popup {
    id: dialog
    objectName: "tailscaleConfirmation"
    property var confirmation: null
    property int answeredId: 0
    property Item returnFocusItem: null
    property Item priorFocus: null
    property bool hostBusy: false
    signal decision(int id, bool approved)
    property bool showManageDevices: false
    signal manageDevicesRequested()

    readonly property bool waiting: !!confirmation && confirmation.id === answeredId
    anchors.centerIn: Overlay.overlay
    width: Math.min(430, parent ? parent.width - 24 : 430)
    padding: 20
    modal: true
    focus: true
    closePolicy: Popup.NoAutoClose
    visible: confirmation !== null

    function respond(approved) {
        if (!confirmation || waiting)
            return
        answeredId = confirmation.id
        decision(confirmation.id, approved)
    }

    onAboutToShow: priorFocus = returnFocusItem
    onOpened: cancel.forceActiveFocus()
    onClosed: if (!hostBusy) restoreFocus()
    onHostBusyChanged: if (!hostBusy && !visible) restoreFocus()

    function restoreFocus() {
        if (priorFocus && priorFocus.visible && priorFocus.enabled)
            priorFocus.forceActiveFocus()
        priorFocus = null
    }

    Overlay.modal: Rectangle { color: AuroraTheme.scrim }
    background: Rectangle {
        radius: 12
        color: AuroraTheme.surface
        border.color: AuroraTheme.panelLine
    }

    contentItem: Column {
        spacing: 12
        Keys.onEscapePressed: dialog.respond(false)

        Text {
            width: parent.width
            text: dialog.confirmation ? dialog.confirmation.title : ""
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: AuroraTheme.ink
            font.family: AuroraTheme.font
            font.pixelSize: 18
            font.weight: AuroraTheme.headingWeight
            Accessible.role: Accessible.Heading
        }

        Text {
            width: parent.width
            text: dialog.confirmation ? dialog.confirmation.body : ""
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: AuroraTheme.muted
            font.family: AuroraTheme.font
            font.pixelSize: 13
        }

        AbstractButton {
            id: manage
            objectName: "manageTailnetDevices"
            visible: dialog.showManageDevices
            enabled: visible && !dialog.waiting
            text: qsTr("前往 Tailscale 管理设备")
            focusPolicy: Qt.StrongFocus
            hoverEnabled: true
            implicitHeight: 26
            implicitWidth: label.implicitWidth + 18
            KeyNavigation.tab: cancel
            KeyNavigation.backtab: approve
            onClicked: dialog.manageDevicesRequested()
            Keys.onReturnPressed: clicked()
            background: Rectangle {
                color: AuroraTheme.clear
                radius: 4
                border.width: manage.visualFocus ? 1 : 0
                border.color: AuroraTheme.blue
            }
            contentItem: Row {
                spacing: 3
                Text {
                    id: label
                    anchors.verticalCenter: parent.verticalCenter
                    text: manage.text
                    color: AuroraTheme.blue
                    font.family: AuroraTheme.font
                    font.pixelSize: 14
                    font.underline: manage.hovered
                }
                AuroraGlyph {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 14
                    height: 14
                    rotation: -45
                    icon.source: AuroraTheme.icon("arrow-right")
                    icon.color: AuroraTheme.blue
                }
            }
        }

        Row {
            anchors.right: parent.right
            spacing: 8

            AuroraButton {
                id: cancel
                objectName: "cancelTailscaleConfirmation"
                text: qsTr("取消")
                width: Math.max(64, implicitWidth)
                enabled: !dialog.waiting
                KeyNavigation.tab: approve
                KeyNavigation.backtab: manage.visible ? manage : approve
                onClicked: dialog.respond(false)
            }
            AuroraButton {
                id: approve
                objectName: "approveTailscaleConfirmation"
                readonly property bool destructive: !!dialog.confirmation && dialog.confirmation.destructive
                text: dialog.confirmation ? dialog.confirmation.label : ""
                primary: !destructive
                width: Math.max(76, implicitWidth)
                foreground: destructive ? AuroraTheme.danger : AuroraTheme.onAccent
                enabled: !dialog.waiting
                KeyNavigation.tab: manage.visible ? manage : cancel
                KeyNavigation.backtab: cancel
                onClicked: dialog.respond(true)

                background: Rectangle {
                    radius: 7
                    color: approve.destructive ? (approve.hovered ? AuroraTheme.dangerHover : AuroraTheme.dangerFill) : AuroraTheme.blue
                    border.color: AuroraTheme.blue
                    border.width: approve.visualFocus ? 2 : 0
                }
            }
        }
    }
}