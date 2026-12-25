// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Window 2.15
import "common"
import "shell"
import "pages" as Pages
import "pages/tailscale" as Tailscale

AuroraMainWindow {
    id: shell
    visible: snapshot.windowVisible !== false
    nativeWindowsFrame: typeof auroraNativeWindowsFrame !== "undefined" && auroraNativeWindowsFrame
    deviceModel: devices
    deviceEpoch: Number.isInteger(snapshot.deviceEpoch) ? snapshot.deviceEpoch : -1
    hostState: snapshot.host || ({})
    deviceAccess: snapshot.deviceAccess || "loading"
    accountName: snapshot.accountName || ""
    accountSubtitle: {
        const loginName = snapshot.accountSubtitle || ""
        if (!loginName)
            return tailscaleAccount.status || ""
        return /^[^@]+@github$/i.test(loginName) ? "GitHub" : "Tailscale"
    }
    accountAvatar: snapshot.accountAvatar || ""
    refreshAvailable: snapshot.refreshAvailable === true
    refreshing: snapshot.refreshing === true
    refreshFeedback: snapshot.refreshFeedback || ""
    refreshFailed: snapshot.refreshFailed === true
    refreshRevision: snapshot.refreshRevision || 0
    deviceRefreshResult: snapshot.deviceRefreshResult === true
    connectionPending: snapshot.connectionPending === true
    reduceMotion: snapshot.reduceMotion === true
    moreVersion: auroraMore.versionLabel
    moreFeedbackAddress: auroraMore.feedbackAddress
    checkingUpdates: auroraMore.checking
    updateAvailable: auroraMore.updateAvailable
    updateVersion: auroraMore.updateVersion
    updateNotes: auroraMore.updateNotes
    updateProgress: auroraMore.updateProgress
    updateBusy: auroraMore.updateBusy
    canInstallUpdate: auroraMore.canInstallUpdate !== false
    onOpenUpdateRequested: auroraMore.request("openUpdate")
    onInstallUpdateRequested: auroraMore.request("installUpdate")

    readonly property var snapshot: auroraBridge ? auroraBridge.state : ({})

    readonly property var generalSettings: snapshot.generalSettings || null
    property int nextPreferenceRequestId: 0
    property int pendingPreferenceRequestId: 0

    property int lastWindowActivation: 0
    readonly property bool avatarVisible: snapshot.managedWindow === true && visible && visibility !== Window.Minimized
    onAvatarVisibleChanged: {
        if (snapshot.managedWindow)
            auroraBridge.send(avatarVisible ? "avatar-visible" : "avatar-hidden", "", 0)
    }

    readonly property bool devicesForeground: snapshot.managedWindow === true && visible && active && visibility !== Window.Minimized && currentPage === "devices"

    destinationPage: currentPage === "settings" ? generalPage : currentPage === "account" ? tailscalePage : null

    readonly property var tailscaleAccount: snapshot.tailscaleAccount || ({})
    property Item tailscaleActionFocus: null
    readonly property int tailscaleNoticeVersion: tailscaleAccount.noticeVersion || 0

    onTailscaleNoticeVersionChanged: {
        if (tailscaleNoticeVersion && tailscaleAccount.notice)
            shell.showMoreNotice(tailscaleAccount.notice, true)
    }

    Tailscale.TailscaleConfirmation {
        confirmation: shell.tailscaleAccount.confirmation || null
        returnFocusItem: shell.tailscaleActionFocus
        hostBusy: shell.tailscaleAccount.busy === true
        onDecision: function(id, approved) {
            auroraBridge.sendTailscale(approved ? "tailscale.confirm" : "tailscale.cancel", String(id), 0)
        }
    }

    Component {
        id: tailscalePage
        Tailscale.TailscaleAccountPage {
            account: shell.tailscaleAccount
            avatarPhoto: shell.accountAvatar
            compact: shell.compact
            narrow: shell.narrow
            reduceMotion: shell.reduceMotion
            onActionRequested: function(action, target, source) {
                shell.tailscaleActionFocus = source
                auroraBridge.sendTailscale(action, target, shell.tailscaleAccount.revision || 0)
            }
        }
    }

    onDevicesForegroundChanged: {
        if (snapshot.managedWindow)
            auroraBridge.send(devicesForeground ? "devices-foreground" : "devices-background", "", 0)
    }

    managedClose: snapshot.managedWindow === true
    onManagedCloseRequested: auroraBridge.send("window-close", "", 0)

    Component {
        id: generalPage

        Pages.GeneralSettingsPage {
            objectName: "liveGeneralSettings"
            compact: shell.compact
            narrow: shell.narrow
            preferences: shell.generalSettings
            updating: shell.pendingPreferenceRequestId !== 0
            closeFeedback: preferences ? preferences.closeFeedback : ""
            startupFeedback: preferences ? preferences.startupFeedback : ""
            sleepFeedback: preferences ? preferences.sleepFeedback : ""
            captureSystemKeysFeedback: preferences ? (preferences.captureSystemKeysFeedback || "") : ""
            floatingBallFeedback: preferences ? (preferences.floatingBallFeedback || "") : ""
            fullScreenTopBarRevealFeedback: preferences ? (preferences.fullScreenTopBarRevealFeedback || "") : ""

            onCloseToTrayRequested: function(enabled) { shell.requestPreference("set-close-to-tray", enabled) }
            onStartupEnabledRequested: function(enabled) { shell.requestPreference("set-startup-enabled", enabled) }
            onSleepModeRequested: function(mode) { shell.requestPreference("set-sleep-mode", mode) }
            onCaptureSystemKeysRequested: function(mode) { shell.requestPreference("set-capture-system-keys", mode) }
            onFullScreenFloatingBallRequested: function(enabled) { shell.requestPreference("set-fullscreen-floating-ball", enabled) }
            onFullScreenTopBarRevealRequested: function(enabled) { shell.requestPreference("set-fullscreen-top-bar-reveal", enabled) }
        }
    }

    function requestPreference(action, value) {
        if (pendingPreferenceRequestId !== 0)
            return
        nextPreferenceRequestId = Math.max(nextPreferenceRequestId, generalSettings ? generalSettings.acknowledgedRequestId || 0 : 0) + 1
        pendingPreferenceRequestId = nextPreferenceRequestId
        auroraBridge.sendPreference(action, pendingPreferenceRequestId, value)
    }
    ListModel { id: devices }

    // Keep matching delegates alive through automatic discovery and status changes.
    function syncDevices() {
        const rows = snapshot.devices || []
        for (let i = 0; i < rows.length; ++i) {
            // Write the role every time. ListModel.set retains roles omitted by a row.
            const row = Object.assign({}, rows[i], {
                supportsPower: rows[i].supportsPower === true,
                canQueryPower: rows[i].canQueryPower === true,
                ipv6Address: rows[i].ipv6Address || ""
            })
            let existing = i
            while (existing < devices.count && devices.get(existing).deviceId !== row.deviceId)
                ++existing
            if (existing === devices.count) {
                devices.insert(i, row)
            } else {
                if (existing !== i)
                    devices.move(existing, i, 1)
                devices.set(i, row)
            }
        }
        if (devices.count > rows.length)
            devices.remove(rows.length, devices.count - rows.length)
    }

    onSnapshotChanged: {
        if (!auroraBridge)
            return
        syncDevices()
        const activation = snapshot.windowActivation || 0
        if (activation === lastWindowActivation)
            return
        lastWindowActivation = activation
        if (snapshot.windowPage)
            navigateFromSidebar(snapshot.windowPage)
        Qt.callLater(activateWindow)
    }

    function activateWindow() {
        if (!visible)
            return
        if (visibility === Window.Minimized)
            showNormal()
        raise()
        requestActivate()
    }

    onGeneralSettingsChanged: {
        if (generalSettings && generalSettings.acknowledgedRequestId === pendingPreferenceRequestId)
            pendingPreferenceRequestId = 0
    }

    onActiveChanged: {
        if (active && currentPage === "settings")
            requestPreference("read-general-settings", null)
    }

    Connections {
        target: auroraMore
        function onShowUpdateDetails() { shell.showUpdateDetails() }
        function onNotice(message) { shell.showMoreNotice(message) }
    }

    onMoreRequested: function(action) { auroraMore.request(action) }

    onHostActionRequested: function(action) { auroraBridge.send(action, "", 0) }
    onHostSettingsRequested: function(action, data) { auroraBridge.sendHostSettings(action, data) }
    onRefreshRequested: auroraBridge.send("refresh", "", 0)
    onSaveAutoUnlockRequested: function(deviceId, enabled, password) {
        auroraBridge.saveAutoUnlock(deviceId, deviceEpoch, enabled, password)
    }
    onClearUnlockPasswordRequested: function(deviceId) { auroraBridge.clearUnlockPassword(deviceId, deviceEpoch) }
    onConnectRequested: function(deviceId) { auroraBridge.send("connect", deviceId, snapshot.deviceEpoch) }
    onDevicePowerRequested: function(deviceId, action, epoch) {
        if (snapshot.deviceAccess !== "ready" || snapshot.deviceEpoch !== epoch || !deviceId)
            return
        const matching = (snapshot.devices || []).filter(function(row) { return row.deviceId === deviceId })
        if (matching.length === 1 && matching[0].online === true &&
                (matching[0].supportsPower === true || matching[0].canQueryPower === true))
            auroraBridge.send("device-power-" + action, deviceId, epoch)
    }
    onNavigationRequested: function(destination) {
        if (destination === "host" || destination === "devices" ||
            destination === "feedback" || destination === "about") {
            currentPage = destination
        } else if (destination === "settings") {
            currentPage = destination
            requestPreference("read-general-settings", null)
        } else if (destination === "account") {
            currentPage = destination
            if (snapshot.tailscaleAccount)
                auroraBridge.sendTailscale("tailscale.enter", "", 0)
            else
                auroraBridge.send("account", "", 0)
        }
    }
}
