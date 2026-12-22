// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15

QtObject {
    property var session
    readonly property QtObject owner: session ? session.qualitySession : null
    readonly property bool busy: !!session && (session.videoSettingsPending || session.bitratePending
        || Object.keys(session.pendingPreferences || {}).length > 0)
    property var queued: ({})
    property var current: null
    property string lastSetting: ""

    onOwnerChanged: {
        queued = ({})
        current = null
        lastSetting = ""
        adaptiveTimeout.stop()
    }
    // A terminal snapshot updates several bindings. Read them together on the next turn.
    onBusyChanged: if (!busy) Qt.callLater(settle)

    // The Mac companion echoes this preference separately from playback settings.
    property Timer adaptiveTimeout: Timer {
        interval: 3000
        onTriggered: Qt.callLater(settle)
    }
    readonly property bool adaptive: !!session && session.adaptiveBitrateEnabled !== false
    onAdaptiveChanged: if (current && current.key === "adaptive" && current.value === adaptive) {
        adaptiveTimeout.stop()
        Qt.callLater(settle)
    }

    function confirmed(key) {
        const prefs = session.preferences
        if (key === "adaptive")
            return {value: adaptive, writable: !!prefs.bitrate && prefs.bitrate.writable === true}
        return prefs[key === "fps" ? "frameRate" : key]
    }

    function setting(key) {
        const base = confirmed(key)
        if (!base) return null
        let value = queued[key]
        if (value === undefined && current && current.key === key) value = current.value
        if (value === undefined) value = (session.pendingPreferences || {})[key]
        if (value === undefined) value = base.value
        if (key === "hdr") value = value === true || value === "on"
        if (key === "fps" || key === "bitrate") value = Number(value)
        return Object.assign({}, base, {value: value})
    }

    function submit(key, value) {
        const base = owner && confirmed(key)
        if (!base || base.writable !== true) return
        const next = Object.assign({}, queued)
        // A repeated choice is the latest explicit action in the queue.
        delete next[key]
        next[key] = value
        queued = next
        drain()
    }

    function settle() {
        if (busy || adaptiveTimeout.running) return
        current = null
        drain()
    }

    function drain() {
        if (!owner || busy || current) return
        for (const key of Object.keys(queued)) {
            const value = queued[key]
            const base = confirmed(key)
            const next = Object.assign({}, queued)
            delete next[key]
            // Recheck against the new snapshot, including changes caused by the previous request.
            if (!base || base.writable !== true || base.value === value ||
                (base.options && !base.options.some(o => o.value === value && o.enabled !== false)) ||
                (key === "bitrate" && !(value >= base.minimum && value <= base.maximum))) {
                queued = next
                continue
            }
            current = {key: key, value: value}
            queued = next
            lastSetting = key
            switch (key) {
            case "resolution": session.resolutionRequested(value); break
            case "fps": session.frameRateRequested(value); break
            case "hdr": session.hdrRequested(value ? "on" : "off"); break
            case "chroma": session.chromaRequested(value); break
            case "bitrate": session.bitrateRequested(value); break
            case "adaptive":
                if (session.asyncAdaptive === true) adaptiveTimeout.restart()
                session.adaptiveBitrateEnabledRequested(value)
                break
            }
            if (!busy) Qt.callLater(settle)
            return
        }
    }
}
