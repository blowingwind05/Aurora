// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15

StreamPanel {
    id: menu

    nativePopup: true
    property bool fullScreen: false
    property var controlState: ({})
    offerConnectionDetails: fullScreen
    heightLimit: 430

    signal toggleFullscreenRequested()
    signal disconnectRequested()
    signal closeRequested()
    signal manageUnlockPasswordRequested()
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
        readonly property string panelKind: "controls"
        readonly property bool floatingPanel: false
        readonly property bool tight: false
        readonly property int barHeight: 0
        readonly property int width: menu.width
        readonly property Item panelAnchor: null
        readonly property int panelFocusReason: Qt.MouseFocusReason
        readonly property bool fullScreen: menu.fullScreen
        readonly property bool immersiveFullscreenLabels: true
        readonly property bool canSetFullScreen: true
        readonly property bool canDisconnect: true
        readonly property var preferences: controlPreferences.settings
        readonly property var mouseMode: controlPreferences.mouseMode
        readonly property bool videoSettingsApplyDuringSession: menu.controlState.canReconfigure === true
        readonly property bool audioSettingsApplyDuringSession: videoSettingsApplyDuringSession
        readonly property bool inputSettingsApplyDuringSession: true
        readonly property int liveVideoBitrateLimit: menu.controlState.liveVideoBitrateLimit || 0
        readonly property string videoSettingsMessage: menu.controlState.videoSettingsMessage || ""
        readonly property var audioGain: menu.controlState.audioGain || ({})
        readonly property var sessionSafety: menu.controlState.sessionSafety || ({})
        readonly property var privacyScreen: menu.controlState.privacyScreen || null
        readonly property string privacyScreenMessage: menu.controlState.privacyScreenMessage || ""
        readonly property bool privacyAppearanceAvailable: menu.controlState.privacyAppearanceAvailable === true
        readonly property bool mouseCaptured: false
        readonly property bool canReleaseMouse: true
        readonly property string releaseMouseShortcut: ""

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
        readonly property bool hasUnlockPassword: companion.hasUnlockPassword === true
        readonly property string clipboardSyncMessage: companion.clipboardSyncMessage || ""
        readonly property string autoUnlockMessage: companion.autoUnlockMessage || ""
        function clipboardSyncRequested(enabled) { menu.settingRequested("clipboard-sync", enabled ? "on" : "off") }
        function autoUnlockRequested(enabled) { menu.settingRequested("auto-unlock", enabled ? "on" : "off") }
        function manageUnlockPasswordRequested() { menu.manageUnlockPasswordRequested() }
        function releaseMouseRequested() { menu.releaseMouseRequested() }
        function sessionSafetyRequested(option, enabled) { menu.safetyRequested(option, enabled) }
        function privacyModeRequested(mode) { menu.privacyRequested(mode) }
        function privacyAppearanceRequested() { menu.privacyAppearanceRequested() }
    }
}
