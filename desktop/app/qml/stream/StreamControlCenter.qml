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
    readonly property bool safetyCapabilitiesKnown: sessionSafety !== null &&
        (sessionSafety.capabilitiesKnown === true || sessionSafety.confirmed === true)
    readonly property bool canMuteHostLive: sessionSafety !== null && sessionSafety.muteAvailable === true
    readonly property var nextConnectionMute: session && session.preferences
        ? session.preferences.remoteAudioMuted || null : null
    readonly property bool offersNextConnectionMute: !canMuteHostLive &&
        (safetyCapabilitiesKnown || sessionSafety === null || sessionSafety.commandAvailable === false) &&
        nextConnectionMute !== null && typeof nextConnectionMute.value === "boolean" && nextConnectionMute.writable === true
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
            text: center.session.immersiveFullscreenLabels === true
                ? (center.session.fullScreen ? qsTr("退出沉浸全屏") : qsTr("沉浸全屏"))
                : (center.session.fullScreen ? qsTr("退出全屏") : qsTr("全屏"))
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
            hoverFill: Aurora.AuroraTheme.dangerHover
            foreground: !enabled ? Aurora.AuroraTheme.disabled
                : hovered || down ? Aurora.AuroraTheme.danger : Aurora.AuroraTheme.ink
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
            font.weight: Aurora.AuroraTheme.headingWeight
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

                StreamSlider {
                    id: gainSlider
                    objectName: "captureAudioGainSlider"
                    width: parent.width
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
                color: audio.gain.pending === true ? Aurora.AuroraTheme.muted : Aurora.AuroraTheme.danger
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
            StreamToggle {
                width: parent.width
                objectName: "clipboardSync"
                text: qsTr("同步剪贴板")
                setting: center.session.clipboardSync || center.session.preferences.clipboardSync || null
                enabled: setting !== null && setting.writable === true && typeof setting.value === "boolean"
                    && typeof center.session.clipboardSyncRequested === "function"
                onChangeRequested: function(enabled) { center.session.clipboardSyncRequested(enabled) }
            }
            SafetyNote {
                objectName: "clipboardSyncNote"
                text: center.session.clipboardSyncMessage || ""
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

    Component {
        id: safetyPage
        Column {
            id: safety
            spacing: 5
            readonly property var snapshot: center.sessionSafety
            function settingFor(valueKey, capabilityKey, defaultValue) {
                const pending = snapshot && snapshot.requested ? snapshot.requested[valueKey] : undefined
                const value = snapshot ? snapshot[valueKey] : undefined
                return {
                    value: typeof pending === "boolean" ? pending : typeof value === "boolean" ? value : defaultValue,
                    writable: typeof pending !== "boolean" && center.safetyCapabilitiesKnown
                        && snapshot[capabilityKey] === true
                }
            }

            StreamToggle {
                width: parent.width
                objectName: "sessionSafetyLockOnEnd"
                text: qsTr("远程结束后自动锁屏")
                Accessible.description: lockNote.text
                setting: safety.settingFor("lockOnEnd", "lockAvailable", false)
                onChangeRequested: function(enabled) {
                    center.session.sessionSafetyRequested("lock-on-end", enabled)
                }
            }
            SafetyNote {
                id: lockNote
                text: center.safetyCapabilitiesKnown && safety.snapshot.lockAvailable !== true
                    ? qsTr("被控端暂不支持结束后锁屏。") : ""
            }
            StreamToggle {
                width: parent.width
                objectName: "sessionSafetyMute"
                text: qsTr("被控端静音")
                Accessible.description: muteNote.text
                setting: safety.settingFor("muted", "muteAvailable", false)
                onChangeRequested: function(enabled) {
                    center.session.sessionSafetyRequested("mute", enabled)
                }
            }
            SafetyNote {
                id: muteNote
                objectName: "sessionSafetyMuteNote"
                text: !center.safetyCapabilitiesKnown || center.canMuteHostLive ? ""
                    : center.offersNextConnectionMute ? qsTr("被控端暂不支持即时静音。可在「声音」中设置下次连接时静音。")
                    : qsTr("被控端暂不支持即时静音。")
            }
            StreamToggle {
                width: parent.width
                objectName: "sessionSafetyRestoreAudio"
                text: qsTr("结束后恢复被控端声音")
                Accessible.description: restoreNote.text
                setting: safety.settingFor("restoreAudio", "keepMutedAvailable", true)
                onChangeRequested: function(enabled) {
                    center.session.sessionSafetyRequested("restore-audio", enabled)
                }
            }
            SafetyNote {
                id: restoreNote
                objectName: "sessionSafetyRestoreNote"
                text: center.safetyCapabilitiesKnown && safety.snapshot.keepMutedAvailable !== true
                    ? qsTr("被控端暂不支持在远控结束后保持静音。") : ""
            }
            SafetyNote {
                objectName: "sessionSafetyMessage"
                text: (safety.snapshot && safety.snapshot.message) || ""
                color: Aurora.AuroraTheme.danger
            }
            SafetyNote {
                objectName: "sessionSafetyStatus"
                text: !safety.snapshot || center.safetyCapabilitiesKnown ? ""
                    : safety.snapshot.unsupported === true ? qsTr("当前会话不支持即时安全设置。")
                    : safety.snapshot.commandAvailable === true ? qsTr("安全设置状态暂未确认。") : ""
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
                visible: text.length > 0
                wrapMode: Text.Wrap
                color: Aurora.AuroraTheme.muted
                font.pixelSize: 11
            }
            Rectangle {
                width: parent.width
                height: 1
                color: Aurora.AuroraTheme.divider
            }
            StreamToggle {
                objectName: "autoUnlock"
                width: parent.width
                text: qsTr("锁屏时自动解锁")
                setting: center.session.preferences.autoUnlock || null
                enabled: setting !== null && setting.writable === true && typeof setting.value === "boolean"
                    && typeof center.session.autoUnlockRequested === "function"
                onChangeRequested: function(enabled) { center.session.autoUnlockRequested(enabled) }
            }
            StreamButton {
                objectName: "manageUnlockPassword"
                width: parent.width
                height: 32
                rowStyle: true
                text: center.session.hasUnlockPassword === true ? qsTr("更新解锁密码") : qsTr("设置解锁密码")
                enabled: typeof center.session.manageUnlockPasswordRequested === "function"
                icon.source: Aurora.AuroraTheme.icon("settings")
                trailingIcon: Aurora.AuroraTheme.icon("chevron-right")
                onClicked: center.session.manageUnlockPasswordRequested()
            }
            SafetyNote {
                objectName: "autoUnlockMessage"
                text: center.session.autoUnlockMessage || ""
            }
        }
    }
}
