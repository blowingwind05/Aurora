// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import "../../common"

Column {
    id: settings
    property var editor
    property string pairingFeedback
    property int inset: 14
    property bool active: false
    property bool showRestart: false
    readonly property var pending: editor.state.pairingRequests || []
    property string selectedPairing: ""

    Timer {
        interval: 3000
        repeat: true
        running: settings.active && settings.editor.ready
        onTriggered: {
            if (!settings.editor.state.busy)
                settings.editor.command("hostSettingsRefreshPairings")
        }
    }

    onPendingChanged: {
        if (pending.some(function(item) { return item.id === selectedPairing }))
            return
        selectedPairing = pending.length ? pending[0].id : ""
        if (pin)
            pin.clear()
    }
    signal restartRequested()

    AuroraTransientNotice {
        id: settingsNotice
        message: settings.editor.state.status === "idle" || settings.editor.state.status === "loading"
            ? qsTr("正在读取本机被控设置…") : settings.editor.state.note || ""
    }

    spacing: 12
    onActiveChanged: { if (!active) pin.clear() }

    component CopyText: Text {
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        font.family: AuroraTheme.font
        font.pixelSize: 13
        color: AuroraTheme.muted
    }

    component SectionHeading: CopyText {
        font.pixelSize: 15
        font.weight: AuroraTheme.headingWeight
        color: AuroraTheme.ink
        Accessible.role: Accessible.Heading
    }

    component Card: Rectangle {
        color: AuroraTheme.surface
        radius: 11
        border.color: AuroraTheme.panelLine
    }

    Card {
        objectName: "hostSettingsCommon"
        width: parent.width
        height: common.height + 10
        visible: settings.editor.ready

        Column {
            id: common
            x: settings.inset
            width: parent.width - 2 * x

            RowLayout {
                width: parent.width
                height: 46
                SectionHeading {
                    Layout.fillWidth: true
                    text: qsTr("常用设置")
                }
            }
            HostSettingField {
                width: parent.width
                settingKey: "sunshine_name"
                label: qsTr("被控电脑显示名")
                placeholder: qsTr("系统名称")
                editor: settings.editor
            }
            HostSettingField {
                width: parent.width
                settingKey: "stream_audio"
                label: qsTr("将本机声音发送到主控端")
                kind: "toggle"
                editor: settings.editor
            }
            AuroraButton {
                id: restart
                objectName: "hostSettingsRestart"
                anchors.right: parent.right
                visible: settings.showRestart
                enabled: !settings.editor.state.busy && !settings.editor.continuation
                text: qsTr("重启被控服务")
                implicitWidth: implicitContentWidth + 20
                background: Rectangle {
                    radius: 7
                    color: restart.hovered ? AuroraTheme.hover : AuroraTheme.surface
                    border.color: restart.visualFocus ? AuroraTheme.blue : AuroraTheme.panelLine
                    border.width: restart.visualFocus ? 2 : 1
                }
                onClicked: settings.restartRequested()
            }
        }
    }

    Card {
        width: parent.width
        height: pairing.height + 24
        visible: settings.editor.ready && settings.pending.length > 0

        Column {
            id: pairing
            x: settings.inset
            y: 12
            width: parent.width - 2 * x
            spacing: 8

            SectionHeading { text: qsTr("主控端配对请求") }
            AuroraSettingChoice {
                id: pairingChoice
                width: parent.width
                model: settings.pending.map(function(item) { return item.name })
                selectedIndex: settings.pending.findIndex(function(item) { return item.id === settings.selectedPairing })
                Accessible.name: qsTr("要确认的主控设备")
                onSelectionRequested: function(index) {
                    settings.selectedPairing = settings.pending[index].id
                    pin.clear()
                }
            }
            HostSettingsInput {
                id: pin
                width: parent.width
                placeholderText: qsTr("主控端显示的四位 PIN")
                Accessible.name: placeholderText
                maximumLength: 4
                echoMode: TextInput.Password
                inputMethodHints: Qt.ImhDigitsOnly | Qt.ImhSensitiveData
            }
            AuroraButton {
                enabled: !settings.editor.state.busy && pairingChoice.selectedIndex >= 0 && pairingChoice.selectedIndex < settings.pending.length
                primary: true
                text: qsTr("确认配对")
                onClicked: {
                    const code = pin.text
                    pin.clear()
                    settings.editor.command("hostSettingsApprovePairing", { pairingId: settings.selectedPairing, pin: code })
                }
            }
        }
    }

    Column {
        width: parent.width
        visible: !!settings.editor.state.status
        spacing: 4
        CopyText {
            width: parent.width
            visible: text.length > 0
            text: settingsNotice.text
        }
        AuroraButton {
            visible: settings.editor.state.status === "unavailable"
            enabled: !settings.editor.state.busy
            quiet: true
            hoverFill: AuroraTheme.clear
            text: qsTr("重新读取被控设置")
            implicitWidth: implicitContentWidth + 16
            onClicked: settings.editor.command("hostSettingsLoad")
        }
    }

    CopyText {
        width: parent.width
        visible: text.length > 0
        text: settings.pairingFeedback
    }
    AuroraButton {
        visible: settings.editor.state.reauthorizeAvailable === true
        enabled: !settings.editor.state.busy
        quiet: true
        hoverFill: AuroraTheme.clear
        text: qsTr("允许当前账号的设备连接")
        implicitWidth: implicitContentWidth + 16
        onClicked: settings.editor.command("hostSettingsReauthorize", {
            pairingConfirmation: settings.editor.state.pairingConfirmation || ""
        })
    }

    HostSettingsFeedback {
        width: parent.width
        visible: height > 0
        editor: settings.editor
    }
}
