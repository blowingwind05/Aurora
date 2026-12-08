// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Controls 2.15
import "../common" as Aurora

Column {
    id: center
    property var session
    property bool offerConnectionDetails: false
    property Item headerHost: null
    property string page: ""
    property string previousPage: ""
    readonly property var sessionSafety: session && session.sessionSafety ? session.sessionSafety : null
    readonly property bool safetyCapabilitiesKnown: sessionSafety !== null &&
        (sessionSafety.capabilitiesKnown === true || sessionSafety.confirmed === true)
    readonly property bool canMuteHostLive: sessionSafety !== null && sessionSafety.muteAvailable === true
    readonly property var nextConnectionMute: session && session.preferences
        ? session.preferences.remoteAudioMuted || null : null
    readonly property bool offersNextConnectionMute: !canMuteHostLive &&
        (safetyCapabilitiesKnown || (sessionSafety && sessionSafety.unsupported === true)) &&
        nextConnectionMute !== null && typeof nextConnectionMute.value === "boolean" && nextConnectionMute.writable === true
    readonly property var groups: [
        { id: "quality", label: qsTr("画质"), icon: Aurora.AuroraTheme.icon("monitor") },
        { id: "audio", label: qsTr("声音"), icon: Qt.resolvedUrl("icons/volume.svg") },
        { id: "input", label: qsTr("输入"), icon: Qt.resolvedUrl("icons/mouse.svg") },
        { id: "safety", label: qsTr("安全"), icon: Qt.resolvedUrl("icons/shield.svg") }
    ].concat(session && session.windowsOverlays === true ? [
        {id: "controls", label: qsTr("控件"), icon: Aurora.AuroraTheme.icon("sliders-vertical")}
    ] : [])
    readonly property bool adjustmentPending: !!session && (session.videoSettingsPending === true
        || session.bitratePending === true || Object.keys(session.pendingPreferences || {}).length > 0)
    property var submitted: null
    property string lastSetting: ""
    onSessionChanged: { submitted = null; lastSetting = "" }
    onAdjustmentPendingChanged: if (!adjustmentPending && submitted) settle(submitted)

    // A legacy publisher may signal busy without publishing the submitted value.
    // Hold the local choice until all bindings for its terminal snapshot have run.
    function settle(request) {
        Qt.callLater(function() {
            if (submitted === request && !adjustmentPending) submitted = null
        })
    }

    function submit(key, value, send) {
        if (adjustmentPending || submitted) return
        const request = {key: key, value: value}
        lastSetting = key
        submitted = request
        send(value)
        if (!adjustmentPending) settle(request)
    }

    function setting(key, base) {
        if (!base) return null
        const pending = session.pendingPreferences || {}
        let value = pending[key]
        if (value === undefined && submitted && submitted.key === key) value = submitted.value
        if (value === undefined) value = base.value
        if (key === "fps" || key === "bitrate") value = Number(value)
        else if (key === "hdr") value = value === true || value === "on"
        else if (key === "video-codec" || key === "audio-config") {
            const normalize = v => String(v).toLowerCase().replace("-surround", "").replace(".", "")
            const option = base.options.find(o => normalize(o.value) === normalize(value))
            if (option) value = option.value
        }
        return Object.assign({}, base, {value: value})
    }

    function errorFor(key) {
        if (adjustmentPending) return ""
        if (key === "bitrate" && session.bitrateError) return session.bitrateError
        const owner = session.videoSettingsErrorKey || lastSetting || (page === "audio" ? "audio-config" : "resolution")
        if (owner !== key) return ""
        const message = session.videoSettingsMessage || ""
        // Older native toolbars also used this field for encoder telemetry and progress.
        return /^(正在应用|正在查询实时码率|实时编码器 |已应用[。…]?$|编码器已确认新码率。$|已重新确认当前码率。$)/.test(message) ? "" : message
    }

    function labelFor(setting) {
        const option = setting && setting.options && setting.options.find(o => o.value === setting.value)
        return option ? option.label : ""
    }

    function summaryFor(category) {
        const prefs = session.preferences
        if (category === "quality")
            return [labelFor(setting("resolution", prefs.resolution)), labelFor(setting("fps", prefs.frameRate))]
                .filter(Boolean).join(" · ")
        if (category === "audio")
            return session.audioGain && session.audioGain.available === true && typeof session.audioGain.value === "number"
                ? session.audioGain.value + "%" : labelFor(setting("audio-config", prefs.audioConfiguration))
        if (category === "input") return labelFor(session.mouseMode)
        if (category === "controls") return ""
        const mode = session.privacyScreen && session.privacyScreen.mode
        return mode === "off" ? qsTr("隐私保护已关闭") : mode === "screensaver" ? qsTr("隐私屏保已开启")
            : mode === "display-off" ? qsTr("显示器已关闭") : ""
    }

    signal pageChangedByUser(int reason)
    signal connectionDetailsRequested(int reason)

    function layoutNativeHome() {
        home.forceLayout()
        center.forceLayout()
    }

    function focusInitial(reason) {
        if (page !== "") {
            const target = page === "safety" && pageBody.item && session.safetyEntryToFocus
                ? pageBody.item.entry(session.safetyEntryToFocus) : null
            if (target && target.enabled) target.forceActiveFocus(reason)
            else back.forceActiveFocus(reason)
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

    function focusDetails(reason) {
        detailsButton.forceActiveFocus(reason)
    }

    function settingNotice(message) {
        if (/^已保存[，,]下次连接生效[。]?$/.test(message)) return qsTr("下次连接生效")
        return /^(已保存(此设备的)?(解锁密码|剪贴板设置)?|(解锁密码|剪贴板设置)已保存)[。！!]?$/.test(message)
            ? "" : message || ""
    }

    function goBack(reason) {
        if (!page)
            return false
        if (session.safetyEntryToFocus) session.safetyEntryToFocus = ""
        previousPage = page
        page = ""
        pageChangedByUser(reason)
        return true
    }

    Item {
        parent: center.headerHost || center
        width: parent.width
        height: 43

        StreamButton {
            id: back
            visible: center.page !== ""
            objectName: "controlBack"
            x: 7
            anchors.verticalCenter: parent.verticalCenter
            width: 27
            height: 27
            cornerRadius: 6
            text: qsTr("返回控制中心")
            hint: text
            showLabel: false
            icon.source: Aurora.AuroraTheme.icon("chevron-right")
            icon.width: 18
            icon.height: 18
            contentItem.rotation: 180
            onClicked: center.goBack(visualFocus ? Qt.TabFocusReason : Qt.MouseFocusReason)
        }

        StreamText {
            x: center.page ? 39 : 13
            font.pixelSize: 14
            anchors.verticalCenter: parent.verticalCenter
            height: back.height
            font.weight: Aurora.AuroraTheme.headingWeight
            text: {
                for (var i = 0; i < center.groups.length; ++i) {
                    if (center.groups[i].id === center.page)
                        return center.groups[i].label
                }
                return qsTr("控制中心")
            }
        }
        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: Aurora.AuroraTheme.divider
        }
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
                height: 36
                cornerRadius: 6
                rowStyle: true
                trailingIcon: Aurora.AuroraTheme.icon("chevron-right")
                summary: center.summaryFor(modelData.id)
                Accessible.description: summary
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
            height: 10
        }
        StreamButton {
            id: detailsButton
            objectName: "controlConnectionDetails"
            width: parent.width
            height: 36
            cornerRadius: 6
            rowStyle: true
            visible: center.offerConnectionDetails
            text: qsTr("连接详情")
            icon.source: Qt.resolvedUrl("icons/signal.svg")
            trailingIcon: Aurora.AuroraTheme.icon("chevron-right")
            onClicked: center.connectionDetailsRequested(visualFocus ? Qt.TabFocusReason : Qt.MouseFocusReason)
        }

        StreamButton {
            id: fullScreenButton
            objectName: "fullScreen"
            width: parent.width
            height: 36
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
            height: 36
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

    Loader {
        id: pageBody
        x: 8
        width: parent.width - 16
        visible: center.page !== ""
        active: center.page !== ""
        sourceComponent: center.page === "quality" ? qualityPage
                       : center.page === "audio" ? audioPage
                       : center.page === "input" ? inputPage : center.page === "controls" ? controlsPage : safetyPage
    }

    component SettingError: SafetyNote {
        required property string key
        objectName: key + "Error"
        color: Aurora.AuroraTheme.danger
        text: center.errorFor(key)
    }

    Component {
        id: controlsPage
        Column {
            spacing: 5
            StreamToggle {
                width: parent.width
                objectName: "floatingBallSwitch"
                text: qsTr("显示悬浮球")
                setting: ({value: center.session.fullScreenFloatingBall, writable: true})
                onChangeRequested: checked => center.session.fullScreenFloatingBallRequested(checked)
            }
            SafetyNote { text: center.session.floatingBallFeedback; color: Aurora.AuroraTheme.danger }
            StreamToggle {
                width: parent.width
                objectName: "topBarRevealSwitch"
                text: qsTr("全屏时顶边呼出顶栏")
                setting: ({value: center.session.fullScreenTopBarReveal, writable: true})
                onChangeRequested: checked => center.session.fullScreenTopBarRevealRequested(checked)
            }
            SafetyNote { text: center.session.topBarRevealFeedback; color: Aurora.AuroraTheme.danger }
        }
    }

    Component {
        id: qualityPage
        Column {
            spacing: 12
            StreamChoices {
                width: parent.width
                objectName: "resolution"
                busy: center.adjustmentPending
                dropdown: true
                label: qsTr("分辨率")
                setting: center.setting("resolution", center.session.preferences.resolution)
                onRequested: value => center.submit("resolution", value, v => center.session.resolutionRequested(v))
            }
            SettingError { key: "resolution" }
            StreamChoices {
                width: parent.width
                objectName: "frameRate"
                busy: center.adjustmentPending
                label: qsTr("帧率")
                setting: center.setting("fps", center.session.preferences.frameRate)
                onRequested: value => center.submit("fps", value, v => center.session.frameRateRequested(v))
            }
            SettingError { key: "fps" }
            SafetyNote {
                objectName: "nextConnectionNote"
                text: !center.session.videoSettingsApplyDuringSession ? qsTr("下次连接生效") : ""
            }
            StreamBitrate {
                width: parent.width
                setting: center.setting("bitrate", center.session.preferences.bitrate)
                busy: center.adjustmentPending
                error: center.errorFor("bitrate")
                liveLimit: center.session.liveVideoBitrateLimit
                onRequested: kbps => center.submit("bitrate", kbps, v => center.session.bitrateRequested(v))
            }
            StreamChoices {
                width: parent.width
                objectName: "codec"
                busy: center.adjustmentPending
                dropdown: true
                label: qsTr("视频编码")
                setting: center.setting("video-codec", center.session.preferences.codec)
                onRequested: value => center.submit("video-codec", value, v => center.session.codecRequested(v))
            }
            SettingError { key: "video-codec" }
            StreamToggle {
                width: parent.width
                objectName: "hdr"
                text: qsTr("启用 HDR（实验）")
                setting: center.setting("hdr", center.session.preferences.hdr)
                enabled: !!setting && setting.writable && !center.adjustmentPending
                Accessible.description: center.adjustmentPending ? qsTr("等待确认") : ""
                onChangeRequested: enabled => center.submit("hdr", enabled, v => center.session.hdrRequested(v))
            }
            SettingError { key: "hdr" }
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
                busy: center.adjustmentPending
                dropdown: true
                label: qsTr("音频配置")
                setting: center.setting("audio-config", center.session.preferences.audioConfiguration)
                onRequested: value => center.submit("audio-config", value, v => center.session.audioConfigurationRequested(v))
            }
            SettingError { key: "audio-config" }
            StreamText {
                objectName: "nextConnectionNote"
                visible: !center.session.audioSettingsApplyDuringSession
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
            SafetyNote { text: center.offersNextConnectionMute ? qsTr("下次连接生效") : "" }
        }
    }

    Component {
        id: inputPage
        Column {
            spacing: 10
            StreamChoices {
                width: parent.width
                objectName: "mouseMode"
                dropdown: true
                label: qsTr("鼠标模式")
                setting: center.session.mouseMode
                onRequested: function(value) { center.session.mouseModeRequested(value) }
            }
            StreamText {
                width: parent.width
                visible: center.session.mouseCaptured === true && !!center.session.releaseMouseShortcut
                text: qsTr("释放鼠标 %1").arg(center.session.releaseMouseShortcut || "")
                wrapMode: Text.Wrap
                font.pixelSize: 11
                color: Aurora.AuroraTheme.muted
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
            StreamToggle {
                width: parent.width
                objectName: "clipboardSync"
                text: qsTr("同步剪贴板")
                setting: center.session.clipboardSync || center.session.preferences.clipboardSync || null
                visible: setting !== null
                enabled: setting !== null && setting.writable === true && typeof setting.value === "boolean"
                    && typeof center.session.clipboardSyncRequested === "function"
                onChangeRequested: function(enabled) { center.session.clipboardSyncRequested(enabled) }
            }
            SafetyNote {
                objectName: "clipboardSyncNote"
                text: center.settingNotice(center.session.clipboardSyncMessage)
            }
            StreamToggle {
                width: parent.width
                objectName: "swapMouseButtons"
                text: qsTr("交换鼠标左右键")
                visible: setting !== null
                setting: center.session.preferences.swapMouseButtons || null
                onChangeRequested: function(enabled) { center.session.swapMouseButtonsRequested(enabled) }
            }
            StreamToggle {
                width: parent.width
                objectName: "reverseScroll"
                text: qsTr("反转滚轮方向")
                visible: setting !== null
                setting: center.session.preferences.reverseScroll || null
                onChangeRequested: function(enabled) { center.session.reverseScrollRequested(enabled) }
            }
            SafetyNote { text: (center.session.preferences.swapMouseButtons || center.session.preferences.reverseScroll) && !center.session.inputSettingsApplyDuringSession ? qsTr("下次连接生效") : "" }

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
            function entry(name) {
                return name === "privacyAppearance" ? appearanceButton : name === "autoUnlock" ? unlockToggle : passwordButton
            }
            readonly property int iconGutter: 21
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
                text: center.safetyCapabilitiesKnown ? ""
                    : safety.snapshot && safety.snapshot.unsupported === true ? qsTr("当前会话不支持即时安全设置。")
                    : qsTr("安全设置状态暂未确认。")
            }
            Item { width: 1; height: 7 }
            StreamChoices {
                readonly property var privacy: center.session.privacyScreen
                readonly property bool displayOffSupported: !privacy || privacy.displayOffSupported !== false
                readonly property var modeOptions: [
                    {value: "off", label: qsTr("关闭")},
                    {value: "display-off", label: qsTr("关闭显示器")},
                    {value: "screensaver", label: qsTr("隐私屏保")}
                ].filter(mode => mode.value !== "display-off" || displayOffSupported)

                width: parent.width
                heading: true
                objectName: "privacyScreen"
                label: qsTr("隐私保护")
                setting: ({
                    value: privacy ? privacy.mode : undefined,
                    writable: privacy ? privacy.writable : false,
                    options: modeOptions
                })
                onRequested: function(mode) { center.session.privacyModeRequested(mode) }
            }
            SafetyNote {
                text: center.session.privacyScreenMessage || ""
            }
            StreamButton {
                id: appearanceButton
                objectName: "privacyAppearance"
                width: parent.width
                height: 32
                rowStyle: true
                flushRow: true
                spacing: safety.iconGutter - icon.width
                text: qsTr("设置隐私屏保")
                enabled: center.session.privacyAppearanceAvailable
                icon.source: Aurora.AuroraTheme.icon("image")
                trailingIcon: Aurora.AuroraTheme.icon("chevron-right")
                onClicked: center.session.privacyAppearanceRequested()
            }
            Item { width: 1; height: 7 }
            StreamToggle {
                id: unlockToggle
                objectName: "autoUnlock"
                width: parent.width
                text: qsTr("锁屏时自动解锁")
                setting: center.session.preferences.autoUnlock || null
                enabled: setting !== null && setting.writable === true && typeof setting.value === "boolean"
                    && typeof center.session.autoUnlockRequested === "function"
                onChangeRequested: function(enabled) {
                    if (enabled && !center.session.hasUnlockPassword)
                        center.session.manageUnlockPasswordRequested(true)
                    else
                        center.session.autoUnlockRequested(enabled)
                }
            }
            StreamButton {
                id: passwordButton
                objectName: "manageUnlockPassword"
                width: parent.width
                height: 32
                rowStyle: true
                flushRow: true
                spacing: safety.iconGutter - icon.width
                text: center.session.hasUnlockPassword === true ? qsTr("更新解锁密码") : qsTr("设置解锁密码")
                enabled: typeof center.session.manageUnlockPasswordRequested === "function"
                icon.source: Aurora.AuroraTheme.icon("key-round")
                trailingIcon: Aurora.AuroraTheme.icon("chevron-right")
                onClicked: center.session.manageUnlockPasswordRequested(false)
            }
            SafetyNote {
                objectName: "autoUnlockMessage"
                text: center.settingNotice(center.session.autoUnlockMessage)
            }
        }
    }
}
