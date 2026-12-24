// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Window 2.15
import "../common" as Aurora

Window {
    id: window

    property var session
    property var desktopControls
    readonly property var companion: desktopControls ? desktopControls.companionState : ({})
    property string deviceName
    property bool finished: false
    property bool startingUp: false
    property string startupDetail: qsTr("正在选择线路…")
    function stopConnection() {
        if (finished) return
        if (startingUp && desktopControls) desktopControls.cancelStartup()
        else if (session) session.requestStop()
    }
    readonly property var controlState: !finished && session ? session.controlState || ({
        preferences: session.videoSettings || ({}),
        liveVideoBitrateLimit: (session.videoSettings || {}).liveBitrateMaximum || 0,
        videoSettingsPending: session.videoSettingsPending,
        videoSettingsMessage: session.videoSettingsMessage
    }) : ({})
    readonly property bool pictureReady: !finished && !!session && session.videoReady === true
    readonly property bool switchingPicture: controlState.videoSettingsPending === true
    property bool nativeWindowsFrame: false
    readonly property int videoTop: chrome.contentTop
    readonly property bool windowsChrome: Aurora.AuroraTheme.windows
    // Native resize borders are outside the client area. Reserve space only
    // when using the frameless fallback.
    readonly property int resizeInset: windowsChrome && !nativeWindowsFrame && !chrome.fullScreen && visibility !== Window.Maximized ? 5 : 0
    readonly property rect videoViewport: Qt.rect(resizeInset, videoTop,
        Math.max(0, width - resizeInset * 2), Math.max(0, height - videoTop - resizeInset))

    width: 1040
    height: 640
    minimumWidth: 400
    minimumHeight: 280
    title: deviceName
    flags: windowsChrome && !nativeWindowsFrame ? Qt.Window | Qt.FramelessWindowHint : Qt.Window
    color: chrome.connected ? Aurora.AuroraTheme.streamSurface : Aurora.AuroraTheme.surface

    function toggleMaximized() {
        if (visibility === Window.Maximized)
            showNormal()
        else if (visibility !== Window.FullScreen)
            showMaximized()
    }

    readonly property var bridge: typeof auroraBridge !== "undefined" ? auroraBridge : null
    readonly property var generalSettings: bridge ? bridge.state.generalSettings || ({}) : ({})

    Shortcut {
        sequence: "Ctrl+Alt+Shift+Z"
        enabled: window.windowsChrome && chrome.fullScreen && chrome.connected
        onActivated: chrome.revealTopBarFromShortcut()
    }
    // The video HWND receives its own mouse events. Observe motion only while the shortcut owns the bar.
    Timer {
        interval: 50
        repeat: true
        running: chrome.keyboardReveal && !!window.desktopControls
        property point previous
        onRunningChanged: if (running) previous = window.desktopControls.cursorPosition()
        onTriggered: {
            const pos = window.desktopControls.cursorPosition()
            if ((pos.x !== previous.x || pos.y !== previous.y) && pos.y >= chrome.barHeight)
                chrome.dismissKeyboardReveal()
            previous = pos
        }
    }
    Connections {
        target: window.session
        ignoreUnknownSignals: true
        function onTopBarRevealRequested() { chrome.revealTopBarFromShortcut() }
    }
    property bool hdrAvailable: false
    property bool chromaAvailable: false
    onControlStateChanged: {
        if (!controlState.videoSettingsPending && !controlState.bitratePending) {
            chromaAvailable = controlState.canConfigureChroma === true
            hdrAvailable = controlState.canConfigureHdr === true
        }
    }
    StreamControlPreferences {
        id: controlPreferences
        hdrWritable: window.hdrAvailable
        chromaWritable: window.chromaAvailable
        values: Object.assign({}, window.controlState.preferences || {}, window.desktopControls ? {
            "auto-unlock": window.companion.autoUnlockEnabled ? "on" : "off",
            "clipboard-sync": window.companion.clipboardEnabled ? "on" : "off"
        } : {})
        bitrateMaximum: window.controlState.bitrateMaximum || 150000
        writable: chrome.connected && !switchingPicture && !window.finished
        qualityWritable: chrome.connected && !window.finished && window.controlState.qualityWritable === true
    }

    function openPrivacyAppearance() {
        if (finished || !session)
            return
        chrome.closePanel(false)
        artwork.openEditor()
    }

    function restoreSafetyEntry(entry) {
        if (visible && !finished && pictureReady)
            chrome.restoreSafetyEntry(entry)
    }

    function requestPictureSetting(option, value) {
        if (!window.finished && session && !switchingPicture)
            session.requestVideoSetting(option, String(value))
    }

    function updateViewport() {
        if (!finished && visible && session)
            session.setViewport(videoViewport, false)
    }

    onVideoViewportChanged: updateViewport()
    onVisibleChanged: updateViewport()
    onClosing: function(event) {
        if (!finished && session) {
            event.accepted = false
            window.stopConnection()
        }
    }

    ConnectionStage {
        y: window.videoTop
        width: parent.width
        height: Math.max(0, parent.height - y)
        visible: !window.pictureReady
        reduceMotion: chrome.reduceMotion
        heading: window.switchingPicture ? qsTr("正在切换画质…") : window.startupDetail
    }

    Window {
        id: artwork

        transientParent: window
        modality: Qt.WindowModal
        flags: Qt.Dialog | Qt.FramelessWindowHint
        color: Aurora.AuroraTheme.clear
        title: qsTr("设置隐私屏保")
        width: Math.min(686, window.width - 24)
        height: Math.min(editor.implicitHeight, window.height - 24)
        x: window.x + (window.width - width) / 2
        y: window.y + (window.height - height) / 2

        property int pendingSave: 0
        property var submittedStyle: null
        property bool ready: false
        property string reason
        readonly property var defaultStyle: ({id: "default", kind: "default"})

        function openEditor() {
            ready = false
            reason = qsTr("读取被控设备的已保存样式…")
            editor.beginEdit(window.deviceName, defaultStyle, defaultStyle)
            show()
            if (!window.session.requestPrivacyAppearance("read"))
                reason = qsTr("当前无法读取被控设备的屏保设置。")
            editor.focusEditor()
        }

        onClosing: {
            pendingSave = 0
            submittedStyle = null
            editor.endEdit()
            Qt.callLater(window.restoreSafetyEntry, "privacyAppearance")
        }

        Connections {
            target: window.session
            function onPrivacyAppearanceChanged() {
                if (!artwork.visible)
                    return
                const reply = window.session.privacyAppearance
                if (reply.state === "ready") {
                    artwork.ready = true
                    artwork.reason = ""
                    const confirmed = reply.image ? {id: "remote", kind: "custom",
                        previewUrl: reply.image, name: qsTr("已保存样式")} : artwork.defaultStyle
                    if (artwork.pendingSave && editor.saveState === PrivacyScreensaverEditor.Unconfirmed) {
                        editor.reconcileSaved(artwork.pendingSave, confirmed)
                        artwork.pendingSave = 0
                        artwork.submittedStyle = null
                    } else {
                        editor.beginEdit(window.deviceName, confirmed, artwork.defaultStyle)
                        editor.focusEditor()
                    }
                } else if (reply.state === "saved" && artwork.pendingSave) {
                    editor.completeSave(artwork.pendingSave, PrivacyScreensaverEditor.Succeeded,
                        reply.message, artwork.submittedStyle)
                    artwork.pendingSave = 0
                    artwork.submittedStyle = null
                } else if (reply.state === "unconfirmed" && artwork.pendingSave) {
                    editor.completeSave(artwork.pendingSave, PrivacyScreensaverEditor.Unconfirmed, reply.message)
                } else if (reply.state === "failed" || reply.state === "unsupported" || reply.state === "unconfirmed") {
                    if (artwork.pendingSave) {
                        editor.completeSave(artwork.pendingSave, PrivacyScreensaverEditor.Failed, reply.message)
                        artwork.pendingSave = 0
                        artwork.submittedStyle = null
                    } else if (!artwork.ready && reply.message) {
                        artwork.reason = reply.message
                    }
                }
            }
        }

        PrivacyScreensaverEditor {
            id: editor
            anchors.fill: parent
            available: artwork.ready
            disabledReason: artwork.reason
            screensaverActive: !!chrome.privacyScreen && chrome.privacyScreen.mode === "screensaver"
            importHint: qsTr("JPG 或 PNG")
            reduceMotion: chrome.reduceMotion
            onCloseRequested: artwork.close()
            onImportRequested: function(id) {
                const source = auroraBridge.choosePrivacyAppearanceImage()
                const path = String(source)
                if (!path) {
                    editor.finishImport(id, "")
                    return
                }
                editor.provideImport(id, {id: "local-" + id, kind: "custom",
                    name: decodeURIComponent(path.slice(path.lastIndexOf("/") + 1)), previewUrl: path})
            }
            onSaveRequested: function(id, style) {
                artwork.pendingSave = id
                artwork.submittedStyle = style
                const accepted = style.kind === "default" ? window.session.requestPrivacyAppearance("reset")
                    : window.session.requestPrivacyAppearance("save", style.previewUrl)
                if (!accepted) {
                    editor.completeSave(id, PrivacyScreensaverEditor.Failed, qsTr("当前无法同步屏保样式。"))
                    artwork.pendingSave = 0
                    artwork.submittedStyle = null
                }
            }
        }
    }

    StreamSessionChrome {
        id: chrome
        anchors.fill: parent
        deviceName: window.deviceName
        phase: window.pictureReady || window.switchingPicture ? StreamSessionChrome.Connected : StreamSessionChrome.Connecting
        fullScreen: !!session && session.fullScreen
        reduceMotion: !!window.bridge && window.bridge.state.reduceMotion === true
        fullScreenFloatingBall: window.generalSettings.fullScreenFloatingBall !== false
        fullScreenTopBarReveal: window.generalSettings.fullScreenTopBarReveal !== false
        onFullScreenFloatingBallRequested: enabled => window.bridge.setFullScreenFloatingBall(enabled)
        onFullScreenTopBarRevealRequested: enabled => window.bridge.setFullScreenTopBarReveal(enabled)
        floatingBallFeedback: window.generalSettings.floatingBallFeedback || ""
        topBarRevealFeedback: window.generalSettings.fullScreenTopBarRevealFeedback || ""
        windowsOverlays: window.windowsChrome
        nativeWindowCorners: window.nativeWindowsFrame
        windowControls: window.windowsChrome ? window : null
        trailingWindowInset: window.windowsChrome ? (compact ? 96 : 114) : 0
        maximized: window.visibility === Window.Maximized
        canSetFullScreen: connected
        canCancel: !connected
        canDisconnect: connected
        readonly property var displayState: session && !window.finished ? session.displayState : ({})
        displays: (displayState.displays || []).map(function(entry) {
            return { id: entry.id, name: entry.name, ready: entry.selectable && displayState.canSelect === true
                        && (!displayState.busy || displayState.cadenceOnly === true),
                aspectBlocked: entry.aspectBlocked,
                kind: entry.kind === "virtual" ? qsTr("虚拟显示器") : qsTr("系统显示器"),
                resolution: entry.resolution, refreshRate: entry.refreshRate,
                removable: entry.removable, removalPending: displayState.busy }
        })
        activeDisplayId: displayState.activeDisplayId || ""
        switchingDisplayId: displayState.switchTarget || ""
        displayControls: displays.length > 0
        canCreateDisplay: displayState.canCreate === true && !displayState.busy
        creatingDisplay: displayState.creating === true
        displayActionError: displayState.message || ""
        onPanelKindChanged: {
            if (Qt.platform.os === "windows" && session && !window.finished && !displayState.busy
                    && (panelKind === "displays" || panelKind === "controls"))
                session.requestDisplay("list")
        }
        onDisplayRequested: function(id) { if (session) session.requestDisplay("select", id) }
        onCreateDisplayRequested: if (session) session.requestDisplay("create")
        onRemoveDisplayRequested: function(id) { if (session) session.requestDisplay("remove", id) }
        connectionMetrics: Object.assign({}, session ? session.connectionMetrics : {}, {
            networkPath: window.companion.networkPath,
            adaptiveKbps: window.controlState.adaptiveBitrate ? window.controlState.effectiveBitrateKbps : 0
        })
        preferences: controlPreferences.values.resolution ? controlPreferences.settings : ({})
        inputSettingsApplyDuringSession: window.controlState.inputSettingsApplyDuringSession === true
        videoSettingsApplyDuringSession: !!preferences.resolution
        pendingPreferences: window.controlState.pendingPreferences || ({})
        qualitySession: connected && !window.finished ? window.session : null
        videoSettingsPending: window.switchingPicture
        bitratePending: window.controlState.bitratePending === true
        videoSettingsErrorKey: window.controlState.videoSettingsErrorKey || ""
        bitrateError: window.controlState.bitrateError || ""
        liveVideoBitrateLimit: window.controlState.liveVideoBitrateLimit || 0
        videoSettingsMessage: window.controlState.videoSettingsMessage || ""
        networkQuality: session && session.networkPoor ? StreamSessionChrome.Poor : StreamSessionChrome.Normal
        privacyScreen: session && !window.finished ? (session.privacyScreen || null) : null
        privacyScreenMessage: connected && session && !window.finished ? session.privacyScreenMessage : ""
        sessionSafety: session && !window.finished ? session.sessionSafety : ({})
        audioGain: session && !window.finished ? session.audioGain : ({})
        onAudioGainRequested: function(gain) {
            if (session && !window.finished)
                session.requestAudioGain(gain)
        }
        hasUnlockPassword: window.companion.hasUnlockPassword === true
        autoUnlockMessage: window.companion.autoUnlockMessage || ""
        clipboardSyncMessage: window.companion.clipboardSyncMessage || ""
        onClipboardSyncRequested: function(enabled) {
            if (!window.finished && window.desktopControls) window.desktopControls.clipboardSyncRequested(enabled)
        }
        onAutoUnlockRequested: function(enabled) {
            if (!window.finished && window.desktopControls) window.desktopControls.autoUnlockRequested(enabled)
        }
        onManageUnlockPasswordRequested: function(enableAfterSave) {
            if (window.finished || !window.desktopControls) return
            chrome.safetyAnchor = chrome.panelAnchor
            chrome.closePanel(false)
            window.desktopControls.manageUnlockPasswordRequested(enableAfterSave)
        }
        onSessionSafetyRequested: function(option, enabled) {
            if (session && !window.finished)
                session.requestSessionSafety(option, enabled)
        }
        privacyAppearanceAvailable: connected && !!privacyScreen && typeof privacyScreen.mode === "string"
            && privacyScreen.writable === true && !privacyScreen.requestedMode
        onPrivacyAppearanceRequested: window.openPrivacyAppearance()

        onCancelRequested: window.stopConnection()
        onDisconnectRequested: session.requestStop()
        onFullScreenRequested: function(enabled) { session.setFullScreen(enabled) }
        onResolutionRequested: function(value) { window.requestPictureSetting("resolution", value) }
        onHdrRequested: function(value) { window.requestPictureSetting("hdr", value) }
        onChromaRequested: function(value) { window.requestPictureSetting("chroma", value) }
        onFrameRateRequested: function(value) { window.requestPictureSetting("fps", value) }
        onBitrateRequested: function(value) { window.requestPictureSetting("bitrate", value) }
        adaptiveBitrateEnabled: window.generalSettings.adaptiveBitrateEnabled !== false
        onAdaptiveBitrateEnabledRequested: enabled => window.bridge.setAdaptiveBitrateEnabled(enabled)
        onRemoteAudioMutedRequested: function(muted) { if (session && !window.finished) session.rememberHostAudio(muted) }
        onSwapMouseButtonsRequested: function(enabled) { session.rememberInputPreference("mouse-buttons-swap", enabled) }
        onReverseScrollRequested: function(enabled) { session.rememberInputPreference("reverse-scroll-direction", enabled) }
        onPrivacyModeRequested: function(mode) {
            if (!window.finished && session)
                session.setPrivacyMode(mode)
        }
    }
    Repeater {
        model: window.resizeInset > 0 ? [
            Qt.LeftEdge, Qt.RightEdge, Qt.TopEdge, Qt.BottomEdge,
            Qt.LeftEdge | Qt.TopEdge, Qt.RightEdge | Qt.TopEdge,
            Qt.LeftEdge | Qt.BottomEdge, Qt.RightEdge | Qt.BottomEdge
        ] : []

        MouseArea {
            required property int modelData
            objectName: "streamResizeHandle-" + modelData
            readonly property bool resizeLeft: (modelData & Qt.LeftEdge) !== 0
            readonly property bool resizeRight: (modelData & Qt.RightEdge) !== 0
            readonly property bool resizeTop: (modelData & Qt.TopEdge) !== 0
            readonly property bool resizeBottom: (modelData & Qt.BottomEdge) !== 0
            readonly property bool resizeHorizontal: resizeLeft || resizeRight
            readonly property bool resizeVertical: resizeTop || resizeBottom

            width: resizeHorizontal ? (resizeVertical ? 10 : window.resizeInset) : window.width - 20
            height: resizeVertical ? (resizeHorizontal ? 10 : window.resizeInset) : window.height - 20
            x: resizeLeft ? 0 : resizeRight ? window.width - width : 10
            y: resizeTop ? 0 : resizeBottom ? window.height - height : 10
            hoverEnabled: true
            cursorShape: resizeHorizontal && resizeVertical ? (resizeLeft === resizeTop ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor)
                : resizeHorizontal ? Qt.SizeHorCursor : Qt.SizeVerCursor
            onPressed: window.startSystemResize(modelData)
        }
    }

}
