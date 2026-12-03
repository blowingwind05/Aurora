// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Controls 2.15
import "../common" as Aurora

Column {
    id: center
    property var session
    property bool offerConnectionDetails: false
    property string page: ""
    property string previousPage: ""
    readonly property var sessionSafety: session && session.sessionSafety ? session.sessionSafety : null
    readonly property bool canMuteHostLive: sessionSafety !== null && sessionSafety.muteAvailable === true
    readonly property bool safetyUnconfirmed: sessionSafety !== null && sessionSafety.confirmed === false
        && sessionSafety.commandAvailable === true
    readonly property var nextConnectionMute: session && session.preferences
        ? session.preferences.remoteAudioMuted || null : null
    readonly property bool offersNextConnectionMute: !canMuteHostLive && !safetyUnconfirmed && nextConnectionMute !== null
        && typeof nextConnectionMute.value === "boolean" && nextConnectionMute.writable === true
    readonly property var groups: [
        { id: "quality", label: qsTr("画质"), icon: Aurora.AuroraTheme.icon("monitor") },
        { id: "audio", label: qsTr("声音"), icon: Qt.resolvedUrl("icons/volume.svg") },
        { id: "input", label: qsTr("输入"), icon: Qt.resolvedUrl("icons/mouse.svg") },
        { id: "safety", label: qsTr("安全"), icon: Qt.resolvedUrl("icons/shield.svg") }
    ]
    signal pageChangedByUser(int reason)
    signal connectionDetailsRequested()

    function layoutNativeHome() {
        home.forceLayout()
        center.forceLayout()
    }

    function focusInitial(reason) {
        if (page !== "") {
            back.forceActiveFocus(reason)
            return
        }
        for (var i = 0; i < groups.length; ++i) {
            if (groups[i].id === previousPage) {
                categories.itemAt(i).forceActiveFocus(reason)
                return
            }
        }
        const first = categories.itemAt(0) || fullScreenButton
        first.forceActiveFocus(reason)
    }

    function goBack(reason) {
        if (!page)
            return false
        previousPage = page
        page = ""
        pageChangedByUser(reason)
        return true
    }

    Column {
        id: home
        width: parent.width
        visible: center.page === ""

        Repeater {
            id: categories
            model: center.groups
            StreamButton {
                objectName: "controlPage:" + modelData.id
                width: parent.width
                height: 34
                cornerRadius: 6
                rowStyle: true
                trailingIcon: Aurora.AuroraTheme.icon("chevron-right")
                text: modelData.label
                icon.source: modelData.icon
                onClicked: {
                    center.page = modelData.id
                    center.pageChangedByUser(visualFocus ? Qt.TabFocusReason : Qt.MouseFocusReason)
                }
            }
        }

        Item {
            width: 1
            height: 5
        }
        Rectangle {
            width: parent.width - 12
            x: 6
            height: 1
            color: Aurora.AuroraTheme.divider
        }

        Item {
            width: 1
            height: 5
        }
        StreamButton {
            objectName: "controlConnectionDetails"
            width: parent.width
            height: 34
            cornerRadius: 6
            rowStyle: true
            visible: center.offerConnectionDetails
            text: qsTr("连接详情")
            icon.source: Aurora.AuroraTheme.icon("info")
            onClicked: center.connectionDetailsRequested()
        }

        StreamButton {
            id: fullScreenButton
            objectName: "fullScreen"
            width: parent.width
            height: 34
            cornerRadius: 6
            rowStyle: true
            enabled: center.session.canSetFullScreen
            text: center.session.fullScreen ? qsTr("退出全屏") : qsTr("全屏")
            icon.source: Qt.resolvedUrl(center.session.fullScreen ? "icons/unfull.svg" : "icons/full.svg")
            onClicked: {
                const session = center.session
                const next = !session.fullScreen
                session.closePanel(false)
                session.fullScreenRequested(next)
            }
        }

        StreamButton {
            objectName: "disconnectRemote"
            width: parent.width
            height: 34
            cornerRadius: 6
            rowStyle: true
            enabled: center.session.canDisconnect
            text: qsTr("断开远控")
            icon.source: Aurora.AuroraTheme.icon("log-out")
            hoverFill: "#F6E4E7"
            foreground: !enabled ? Aurora.AuroraTheme.disabled
                : hovered || down ? "#9A3241" : Aurora.AuroraTheme.ink
            onClicked: {
                center.session.closePanel(false)
                center.session.disconnectRequested()
            }
        }
    }

    Item {
        width: parent.width
        height: 38
        visible: center.page !== ""

        StreamButton {
            id: back
            objectName: "controlBack"
            x: 2
            width: 27
            height: 27
            cornerRadius: 6
            text: qsTr("返回控制中心")
            hint: text
            showLabel: false
            icon.source: Aurora.AuroraTheme.icon("chevron-right")
            contentItem.rotation: 180
            onClicked: center.goBack(visualFocus ? Qt.TabFocusReason : Qt.MouseFocusReason)
        }

        StreamText {
            x: 34
            height: back.height
            font.weight: Font.DemiBold
            text: {
                for (var i = 0; i < center.groups.length; ++i) {
                    if (center.groups[i].id === center.page)
                        return center.groups[i].label
                }
                return ""
            }
        }

        StreamText {
            objectName: "nextConnectionNote"
            height: back.height
            anchors.right: parent.right
            anchors.rightMargin: 8
            visible: (center.page === "quality" && !center.session.videoSettingsApplyDuringSession)
                || (center.page === "audio" && !center.session.audioSettingsApplyDuringSession
                    && center.session.audioGain.available !== true)
            text: qsTr("下次连接生效")
            color: Aurora.AuroraTheme.muted
            font.pixelSize: 11
        }
    }

    Loader {
        id: pageBody
        x: 8
        width: parent.width - 16
        visible: center.page !== ""
        active: center.page !== ""
        sourceComponent: center.page === "quality" ? qualityPage
                       : center.page === "audio" ? audioPage
                       : center.page === "input" ? inputPage : safetyPage
    }

    StreamText {
        x: 8
        width: parent.width - 16
        visible: (center.page === "audio" || center.page === "input") && text.length > 0
        text: center.session.videoSettingsMessage || ""
        wrapMode: Text.Wrap
        color: Aurora.AuroraTheme.muted
    }

    Component {
        id: qualityPage
        Column {
            spacing: 10
            Text {
                width: parent.width
                visible: text.length > 0
                text: center.session.videoSettingsMessage
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Aurora.AuroraTheme.muted
                font.family: Aurora.AuroraTheme.font
                font.pixelSize: 12
            }
            StreamChoices {
                width: parent.width
                objectName: "resolution"
                label: qsTr("分辨率")
                setting: center.session.preferences.resolution || null
                onRequested: function(value) { center.session.resolutionRequested(value) }
            }
            StreamChoices {
                width: parent.width
                objectName: "frameRate"
                label: qsTr("帧率")
                setting: center.session.preferences.frameRate || null
                onRequested: function(value) { center.session.frameRateRequested(value) }
            }
            StreamBitrate {
                width: parent.width
                setting: center.session.preferences.bitrate || null
                liveLimit: center.session.liveVideoBitrateLimit
                onRequested: function(kbps) { center.session.bitrateRequested(kbps) }
            }
            StreamChoices {
                width: parent.width
                objectName: "codec"
                label: qsTr("视频编码")
                setting: center.session.preferences.codec || null
                onRequested: function(value) { center.session.codecRequested(value) }
            }
            StreamToggle {
                width: parent.width
                objectName: "hdr"
                text: qsTr("启用 HDR（实验）")
                setting: center.session.preferences.hdr || null
                onChangeRequested: function(enabled) { center.session.hdrRequested(enabled) }
            }
        }
    }

    Component {
        id: audioPage
        Column {
            id: audio
            readonly property var gain: center.session.audioGain || ({})
            spacing: 10

            Column {
                width: parent.width
                spacing: 3
                visible: audio.gain.available === true

                Item {
                    width: parent.width
                    height: gainLabel.implicitHeight
                    StreamText {
                        id: gainLabel
                        text: qsTr("采集音量")
                    }
                    StreamText {
                        anchors.right: parent.right
                        text: qsTr("%1%").arg(gainSlider.value)
                        color: Aurora.AuroraTheme.muted
                        font.pixelSize: 12
                    }
                }

                Slider {
                    id: gainSlider
                    objectName: "captureAudioGainSlider"
                    width: parent.width
                    height: 20
                    padding: 0
                    from: 0
                    to: 100
                    stepSize: 1
                    snapMode: Slider.SnapAlways
                    value: audio.gain.value || 0
                    enabled: audio.gain.writable === true
                    Accessible.name: gainLabel.text
                    Accessible.description: qsTr("调节主控端听到的串流声音")
                    ToolTip.text: Accessible.description
                    ToolTip.visible: hovered && !pressed
                    onMoved: center.session.audioGainRequested(Math.round(value))
                }
            }

            StreamText {
                width: parent.width
                visible: text.length > 0
                text: audio.gain.message || ""
                wrapMode: Text.Wrap
                color: audio.gain.pending === true ? Aurora.AuroraTheme.muted : "#A82539"
                font.pixelSize: 11
            }

            StreamChoices {
                width: parent.width
                objectName: "audioConfiguration"
                label: qsTr("音频配置")
                setting: center.session.preferences.audioConfiguration || null
                onRequested: function(value) { center.session.audioConfigurationRequested(value) }
            }
            StreamText {
                visible: audio.gain.available === true && !center.session.audioSettingsApplyDuringSession
                text: qsTr("音频配置下次连接生效")
                color: Aurora.AuroraTheme.muted
                font.pixelSize: 11
            }
            StreamToggle {
                width: parent.width
                objectName: "remoteAudioMuted"
                text: qsTr("远端扬声器静音")
                visible: center.offersNextConnectionMute
                setting: center.nextConnectionMute
                onChangeRequested: function(muted) { center.session.remoteAudioMutedRequested(muted) }
            }
        }
    }

    Component {
        id: inputPage
        Column {
            spacing: 10
            StreamChoices {
                width: parent.width
                objectName: "mouseMode"
                vertical: true
                setting: center.session.mouseMode
                onRequested: function(value) { center.session.mouseModeRequested(value) }
            }
            StreamText {
                width: parent.width
                visible: center.session.mouseCaptured && center.session.releaseMouseShortcut.length > 0
                text: qsTr("释放鼠标 %1").arg(center.session.releaseMouseShortcut)
                wrapMode: Text.Wrap
                font.pixelSize: 11
                color: Aurora.AuroraTheme.muted
            }
            StreamText {
                visible: !center.session.inputSettingsApplyDuringSession
                text: qsTr("下次连接生效")
                font.pixelSize: 11
                color: Aurora.AuroraTheme.muted
            }
            StreamToggle {
                width: parent.width
                objectName: "swapMouseButtons"
                text: qsTr("交换鼠标左右键")
                setting: center.session.preferences.swapMouseButtons || null
                onChangeRequested: function(enabled) { center.session.swapMouseButtonsRequested(enabled) }
            }
            StreamToggle {
                width: parent.width
                objectName: "reverseScroll"
                text: qsTr("反转滚轮方向")
                setting: center.session.preferences.reverseScroll || null
                onChangeRequested: function(enabled) { center.session.reverseScrollRequested(enabled) }
            }
            StreamButton {
                width: parent.width
                height: 32
                visible: center.session.canReleaseMouse === true
                rowStyle: true
                text: qsTr("释放当前鼠标")
                icon.source: Qt.resolvedUrl("icons/mouse.svg")
                onClicked: center.session.releaseMouseRequested()
            }
        }
    }

    component SafetyNote: StreamText {
        width: parent.width
        visible: text.length > 0
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        font.pixelSize: 11
        color: Aurora.AuroraTheme.muted
    }

    component SafetySetting: Column {
        id: row
        width: parent.width
        property string label
        property string controlName
        property string description
        property var setting
        property bool unconfirmed: false
        signal changeRequested(bool enabled)

        StreamToggle {
            width: parent.width
            visible: !row.unconfirmed
            objectName: row.controlName
            text: row.label
            Accessible.description: row.description
            setting: row.setting
            onChangeRequested: function(enabled) { row.changeRequested(enabled) }
        }
        Item {
            width: parent.width
            height: 31
            visible: row.unconfirmed
            StreamText {
                anchors.verticalCenter: parent.verticalCenter
                text: row.label
            }
            ComboBox {
                objectName: row.controlName + ":unconfirmed"
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                width: 84
                height: 26
                enabled: !!row.setting && row.setting.writable
                model: [qsTr("开启"), qsTr("关闭")]
                currentIndex: -1
                displayText: qsTr("未确认")
                Accessible.name: row.label
                onActivated: function(index) {
                    row.changeRequested(index === 0)
                    currentIndex = -1
                }
            }
        }
    }

    Component {
        id: safetyPage
        Column {
            id: safety
            spacing: 5
            readonly property var snapshot: center.sessionSafety
            readonly property bool waiting: snapshot !== null && snapshot.busy === true

            function settingFor(valueKey, capabilityKey) {
                if (!snapshot)
                    return null
                return {
                    value: snapshot[valueKey],
                    writable: !waiting && (center.safetyUnconfirmed || snapshot[capabilityKey] === true)
                }
            }

            SafetySetting {
                controlName: "sessionSafetyLockOnEnd"
                label: qsTr("远程结束后自动锁屏")
                description: lockNote.text
                unconfirmed: center.safetyUnconfirmed
                setting: safety.settingFor("lockOnEnd", "lockAvailable")
                onChangeRequested: function(enabled) {
                    center.session.sessionSafetyRequested("lock-on-end", enabled)
                }
            }
            SafetyNote {
                id: lockNote
                text: center.safetyUnconfirmed || (safety.snapshot && safety.snapshot.lockAvailable === true)
                    ? "" : qsTr("被控端暂不支持结束后锁屏。")
            }
            SafetySetting {
                controlName: "sessionSafetyMute"
                label: qsTr("被控端静音")
                description: muteNote.text
                unconfirmed: center.safetyUnconfirmed
                setting: safety.settingFor("muted", "muteAvailable")
                onChangeRequested: function(enabled) {
                    center.session.sessionSafetyRequested("mute", enabled)
                }
            }
            SafetyNote {
                id: muteNote
                objectName: "sessionSafetyMuteNote"
                text: center.canMuteHostLive || center.safetyUnconfirmed ? ""
                    : center.offersNextConnectionMute ? qsTr("被控端暂不支持即时静音。可在「声音」中设置下次连接时静音。")
                    : qsTr("被控端暂不支持即时静音。")
            }
            SafetySetting {
                controlName: "sessionSafetyRestoreAudio"
                label: qsTr("结束后恢复被控端声音")
                description: restoreNote.text
                unconfirmed: center.safetyUnconfirmed
                setting: safety.settingFor("restoreAudio", "keepMutedAvailable")
                onChangeRequested: function(enabled) {
                    center.session.sessionSafetyRequested("restore-audio", enabled)
                }
            }
            SafetyNote {
                id: restoreNote
                objectName: "sessionSafetyRestoreNote"
                text: center.safetyUnconfirmed || (safety.snapshot && safety.snapshot.keepMutedAvailable === true)
                    ? "" : qsTr("被控端暂不支持在远控结束后保持静音。")
            }
            Row {
                width: parent.width
                spacing: 4
                visible: safetyMessage.visible || retrySafety.visible
                SafetyNote {
                    id: safetyMessage
                    objectName: "sessionSafetyMessage"
                    width: parent.width - (retrySafety.visible ? retrySafety.width + parent.spacing : 0)
                    anchors.verticalCenter: parent.verticalCenter
                    text: (safety.snapshot && safety.snapshot.message)
                        || (safety.waiting ? qsTr("等待被控端确认…") : "")
                    color: safety.waiting ? Aurora.AuroraTheme.muted : "#A82539"
                }
                StreamButton {
                    id: retrySafety
                    objectName: "retrySessionSafety"
                    width: 68
                    height: 26
                    text: qsTr("重新读取")
                    visible: center.safetyUnconfirmed && center.session.offersSafetyRefresh === true
                    enabled: center.session.canRefreshSafety === true && !safety.waiting
                    onClicked: center.session.refreshSafetyRequested()
                }
            }
            Rectangle {
                width: parent.width
                height: 1
                color: Aurora.AuroraTheme.divider
            }
            StreamChoices {
                readonly property var privacy: center.session.privacyScreen
                readonly property bool displayOffSupported: !privacy || privacy.displayOffSupported !== false
                readonly property var modeOptions: [
                    {value: "off", label: qsTr("关闭")},
                    {value: "display-off", label: qsTr("关闭显示器")},
                    {value: "screensaver", label: qsTr("隐私屏保")}
                ].filter(mode => mode.value !== "display-off" || displayOffSupported)

                width: parent.width
                objectName: "privacyScreen"
                label: qsTr("隐私保护")
                setting: ({
                    value: privacy ? privacy.mode : undefined,
                    writable: privacy ? privacy.writable : false,
                    options: modeOptions
                })
                onRequested: function(mode) { center.session.privacyModeRequested(mode) }
            }
            StreamButton {
                objectName: "privacyAppearance"
                width: parent.width
                height: 32
                rowStyle: true
                text: qsTr("设置隐私屏保")
                enabled: center.session.privacyAppearanceAvailable
                icon.source: Aurora.AuroraTheme.icon("settings")
                trailingIcon: Aurora.AuroraTheme.icon("chevron-right")
                onClicked: center.session.privacyAppearanceRequested()
            }
            StreamText {
                width: parent.width
                text: center.session.privacyScreenMessage
                    || (center.session.privacyScreen ? "" : qsTr("被控端未提供隐私保护"))
                visible: text.length > 0
                wrapMode: Text.Wrap
                color: Aurora.AuroraTheme.muted
                font.pixelSize: 11
            }
        }
    }
}
