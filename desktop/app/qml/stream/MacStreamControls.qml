// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import "../common"

StreamPanel {
    id: menu

    nativePopup: true
    property bool fullScreen: false
    property var controlState: ({})
    property var connectionMetrics: ({})
    property bool networkPoor: false
    property string safetyEntryToFocus: ""
    onConnectionDetailsRequested: function(reason) {
        detailsReturnToControls = true
        focusInitial(reason)
    }
    onBackToControls: function(reason) {
        detailsReturnToControls = false
        focusDetailsEntry(reason)
    }
    offerConnectionDetails: fullScreen
    heightLimit: 520

    signal toggleFullscreenRequested()
    signal disconnectRequested()
    signal closeRequested()
    signal manageUnlockPasswordRequested(bool enableAfterSave)
    signal restorePasswordOpener()
    property int passwordOpenRevision: -1
    readonly property int passwordRevision: (controlState.companion || {}).unlockDialogRevision || 0
    onPasswordRevisionChanged: {
        if (passwordOpenRevision < 0 || passwordOpenRevision === passwordRevision) return
        passwordOpenRevision = -1
        restorePasswordOpener()
        showControlPage("safety")
        controlPageOpened("safety")
        focusInitial(Qt.MouseFocusReason)
    }
    signal settingRequested(string name, string value)
    signal bitrateRequested(int kbps)
    signal audioGainRequested(int gain)
    signal safetyRequested(string name, bool enabled)
    signal privacyRequested(string mode)
    signal privacyAppearanceRequested()
    // The native toolbar connects to this signal when loading the panel.
    signal releaseMouseRequested()

    // The native toolbar masks all three writable flags while applying a setting.
    // Only retain previously advertised capabilities for an active, editable session.
    property var qualityAccess: ({})
    onControlStateChanged: {
        const state = controlState
        if (state.canReleaseMouse === false || state.inputWritable === false) {
            qualityAccess = ({})
            return
        }
        const editable = state.canReleaseMouse === true && state.inputWritable === true
        if (editable && state.videoSettingsPending) return
        // With a live limit and editable preferences the native toolbar masks
        // bitrateWritable during status reads and automatic encoder writes.
        const encoderBusy = editable && state.settingsWritable === true
            && state.bitrateWritable === false && state.liveVideoBitrateLimit > 0
            && qualityAccess.bitrateWritable === true
        qualityAccess = {settingsWritable: state.settingsWritable, canConfigureChroma: state.canConfigureChroma,
            canConfigureHdr: state.canConfigureHdr,
            bitrateWritable: state.bitrateWritable || encoderBusy, encoderBusy: encoderBusy}
    }
    StreamControlPreferences {
        id: controlPreferences
        hdrWritable: menu.qualityAccess.canConfigureHdr === true
        chromaWritable: menu.qualityAccess.canConfigureChroma === true
        values: Object.assign({}, menu.controlState.preferences || {}, menu.controlState.companion ? {
            "auto-unlock": menu.controlState.companion.autoUnlockEnabled ? "on" : "off",
            "clipboard-sync": menu.controlState.companion.clipboardEnabled ? "on" : "off"
        } : {})
        writable: menu.controlState.settingsWritable === true
        inputWritable: menu.controlState.inputWritable === true
        qualityWritable: menu.qualityAccess.settingsWritable === true
        bitrateWritable: qualityWritable && menu.qualityAccess.bitrateWritable === true
        bitrateMaximum: menu.controlState.bitrateMaximum || 150000
    }

    session: QtObject {
        readonly property string panelKind: menu.detailsReturnToControls ? "connection" : "controls"
        readonly property var displays: []
        readonly property bool compact: false
        readonly property bool windowsOverlays: false
        readonly property var connectionMetrics: Object.assign({}, menu.connectionMetrics, {
            networkPath: companion.networkPath, adaptiveKbps: menu.controlState.adaptiveKbps || 0
        })
        readonly property string statusText: menu.networkPoor ? qsTr("网络较差") : qsTr("良好")
        readonly property color statusColor: menu.networkPoor ? AuroraTheme.warning : AuroraTheme.statusBlue
        property alias safetyEntryToFocus: menu.safetyEntryToFocus
        readonly property bool floatingPanel: false
        readonly property bool tight: false
        readonly property int barHeight: 0
        readonly property int width: menu.width
        readonly property Item panelAnchor: null
        readonly property int panelFocusReason: Qt.MouseFocusReason
        readonly property bool fullScreen: menu.fullScreen
        readonly property bool canSetFullScreen: true
        readonly property bool canDisconnect: true
        readonly property QtObject qualitySession: menu.controlState.preferences && menu.controlState.canReleaseMouse !== false ? menu : null
        readonly property bool asyncAdaptive: true
        readonly property var preferences: controlPreferences.settings
        readonly property bool videoSettingsApplyDuringSession: menu.controlState.canReconfigure === true
        readonly property bool inputSettingsApplyDuringSession: menu.controlState.inputSettingsApplyDuringSession !== false
        readonly property var pendingPreferences: menu.controlState.pendingPreferences || ({})
        readonly property bool videoSettingsPending: menu.controlState.videoSettingsPending === true
        readonly property bool bitratePending: menu.controlState.bitratePending === true || menu.qualityAccess.encoderBusy === true
        readonly property string bitrateError: menu.controlState.bitrateError || ""
        readonly property string videoSettingsErrorKey: menu.controlState.videoSettingsErrorKey || ""
        readonly property int liveVideoBitrateLimit: menu.controlState.liveVideoBitrateLimit || 0
        readonly property string videoSettingsMessage: menu.controlState.videoSettingsMessage || ""
        readonly property var audioGain: menu.controlState.audioGain || ({})
        readonly property var sessionSafety: menu.controlState.sessionSafety || ({})
        readonly property var privacyScreen: menu.controlState.privacyScreen || null
        readonly property string privacyScreenMessage: menu.controlState.privacyScreenMessage || ""
        readonly property bool privacyAppearanceAvailable: menu.controlState.privacyAppearanceAvailable === true

        function closePanel(restoreFocus) { menu.closeRequested() }
        function fullScreenRequested(enabled) { menu.toggleFullscreenRequested() }
        function disconnectRequested() { menu.disconnectRequested() }
        function resolutionRequested(value) { menu.settingRequested("resolution", value) }
        function hdrRequested(value) { menu.settingRequested("hdr", value) }
        function chromaRequested(value) { menu.settingRequested("chroma", value) }
        function frameRateRequested(value) { menu.settingRequested("fps", String(value)) }
        function bitrateRequested(value) { menu.bitrateRequested(value) }
        readonly property bool adaptiveBitrateEnabled: companion.adaptiveBitrateEnabled !== false
        function adaptiveBitrateEnabledRequested(enabled) { menu.settingRequested("adaptive-bitrate", enabled ? "on" : "off") }
        function audioGainRequested(gain) { menu.audioGainRequested(gain) }
        function remoteAudioMutedRequested(muted) { menu.settingRequested("audio-on-host", muted ? "off" : "on") }
        function swapMouseButtonsRequested(enabled) { menu.settingRequested("mouse-buttons-swap", enabled ? "on" : "off") }
        function reverseScrollRequested(enabled) { menu.settingRequested("reverse-scroll-direction", enabled ? "on" : "off") }
        readonly property var companion: menu.controlState.companion || ({})
        readonly property bool hasFloatingBallControl: true
        readonly property bool fullScreenFloatingBall: companion.fullScreenFloatingBall !== false
        readonly property bool fullScreenTopBarReveal: companion.fullScreenTopBarReveal !== false
        readonly property string topBarRevealFeedback: companion.topBarRevealFeedback || ""
        readonly property string floatingBallFeedback: companion.floatingBallFeedback || ""
        readonly property bool hasUnlockPassword: companion.hasUnlockPassword === true
        readonly property string clipboardSyncMessage: companion.clipboardSyncMessage || ""
        readonly property string autoUnlockMessage: companion.autoUnlockMessage || ""
        function fullScreenFloatingBallRequested(enabled) { menu.settingRequested("fullscreen-floating-ball", enabled ? "on" : "off") }
        function fullScreenTopBarRevealRequested(enabled) { menu.settingRequested("fullscreen-top-bar-reveal", enabled ? "on" : "off") }
        function clipboardSyncRequested(enabled) { menu.settingRequested("clipboard-sync", enabled ? "on" : "off") }
        function autoUnlockRequested(enabled) { menu.settingRequested("auto-unlock", enabled ? "on" : "off") }
        function manageUnlockPasswordRequested(enableAfterSave) {
            menu.safetyEntryToFocus = enableAfterSave ? "autoUnlock" : "manageUnlockPassword"
            menu.passwordOpenRevision = menu.passwordRevision
            menu.manageUnlockPasswordRequested(enableAfterSave)
        }
        function sessionSafetyRequested(option, enabled) { menu.safetyRequested(option, enabled) }
        function privacyModeRequested(mode) { menu.privacyRequested(mode) }
        function privacyAppearanceRequested() { menu.privacyAppearanceRequested() }
    }
}
