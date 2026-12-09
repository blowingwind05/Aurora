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
    signal releaseMouseRequested()

    StreamControlPreferences {
        id: controlPreferences
        values: Object.assign({}, menu.controlState.preferences || {}, menu.controlState.companion ? {
            "auto-unlock": menu.controlState.companion.autoUnlockEnabled ? "on" : "off",
            "clipboard-sync": menu.controlState.companion.clipboardEnabled ? "on" : "off"
        } : {})
        writable: menu.controlState.settingsWritable === true
        inputWritable: menu.controlState.inputWritable === true
        bitrateWritable: menu.controlState.bitrateWritable === true
        bitrateMaximum: menu.controlState.bitrateMaximum || 150000
    }

    session: QtObject {
        readonly property string panelKind: menu.detailsReturnToControls ? "connection" : "controls"
        readonly property var displays: []
        readonly property bool compact: false
        readonly property bool windowsOverlays: false
        readonly property var connectionMetrics: menu.connectionMetrics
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
        readonly property var preferences: controlPreferences.settings
        readonly property var mouseMode: controlPreferences.mouseMode
        readonly property bool videoSettingsApplyDuringSession: menu.controlState.canReconfigure === true
        readonly property bool audioSettingsApplyDuringSession: videoSettingsApplyDuringSession
        readonly property bool inputSettingsApplyDuringSession: menu.controlState.inputSettingsApplyDuringSession !== false
        readonly property var pendingPreferences: menu.controlState.pendingPreferences || ({})
        readonly property bool videoSettingsPending: menu.controlState.videoSettingsPending === true
        readonly property bool bitratePending: menu.controlState.bitratePending === true
        readonly property string bitrateError: menu.controlState.bitrateError || ""
        readonly property string videoSettingsErrorKey: menu.controlState.videoSettingsErrorKey || ""
        readonly property int liveVideoBitrateLimit: menu.controlState.liveVideoBitrateLimit || 0
        readonly property string videoSettingsMessage: menu.controlState.videoSettingsMessage || ""
        readonly property var audioGain: menu.controlState.audioGain || ({})
        readonly property var sessionSafety: menu.controlState.sessionSafety || ({})
        readonly property var privacyScreen: menu.controlState.privacyScreen || null
        readonly property string privacyScreenMessage: menu.controlState.privacyScreenMessage || ""
        readonly property bool privacyAppearanceAvailable: menu.controlState.privacyAppearanceAvailable === true
        readonly property bool mouseCaptured: menu.controlState.mouseCaptured === true
        readonly property bool canReleaseMouse: menu.controlState.canReleaseMouse !== false
        readonly property string releaseMouseShortcut: menu.controlState.releaseMouseShortcut || ""

        function closePanel(restoreFocus) { menu.closeRequested() }
        function fullScreenRequested(enabled) { menu.toggleFullscreenRequested() }
        function disconnectRequested() { menu.disconnectRequested() }
        function resolutionRequested(value) { menu.settingRequested("resolution", value) }
        function frameRateRequested(value) { menu.settingRequested("fps", String(value)) }
        function bitrateRequested(value) { menu.bitrateRequested(value) }
        function codecRequested(value) { menu.settingRequested("video-codec", value) }
        function hdrRequested(enabled) { menu.settingRequested("hdr", enabled ? "on" : "off") }
        function audioConfigurationRequested(value) { menu.settingRequested("audio-config", value) }
        function audioGainRequested(gain) { menu.audioGainRequested(gain) }
        function remoteAudioMutedRequested(muted) { menu.settingRequested("audio-on-host", muted ? "off" : "on") }
        function mouseModeRequested(mode) { menu.settingRequested("absolute-mouse", mode === "desktop" ? "on" : "off") }
        function swapMouseButtonsRequested(enabled) { menu.settingRequested("mouse-buttons-swap", enabled ? "on" : "off") }
        function reverseScrollRequested(enabled) { menu.settingRequested("reverse-scroll-direction", enabled ? "on" : "off") }
        readonly property var companion: menu.controlState.companion || ({})
        readonly property bool hasFloatingBallControl: true
        readonly property bool fullScreenFloatingBall: companion.fullScreenFloatingBall !== false
        readonly property string floatingBallFeedback: companion.floatingBallFeedback || ""
        readonly property bool hasUnlockPassword: companion.hasUnlockPassword === true
        readonly property string clipboardSyncMessage: companion.clipboardSyncMessage || ""
        readonly property string autoUnlockMessage: companion.autoUnlockMessage || ""
        function fullScreenFloatingBallRequested(enabled) { menu.settingRequested("fullscreen-floating-ball", enabled ? "on" : "off") }
        function clipboardSyncRequested(enabled) { menu.settingRequested("clipboard-sync", enabled ? "on" : "off") }
        function autoUnlockRequested(enabled) { menu.settingRequested("auto-unlock", enabled ? "on" : "off") }
        function manageUnlockPasswordRequested(enableAfterSave) {
            menu.safetyEntryToFocus = enableAfterSave ? "autoUnlock" : "manageUnlockPassword"
            menu.passwordOpenRevision = menu.passwordRevision
            menu.manageUnlockPasswordRequested(enableAfterSave)
        }
        function releaseMouseRequested() { menu.releaseMouseRequested() }
        function sessionSafetyRequested(option, enabled) { menu.safetyRequested(option, enabled) }
        function privacyModeRequested(mode) { menu.privacyRequested(mode) }
        function privacyAppearanceRequested() { menu.privacyAppearanceRequested() }
    }
}
