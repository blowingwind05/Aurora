// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15

QtObject {
    property var values: ({})
    property bool writable: false
    property bool inputWritable: writable
    property bool qualityWritable: writable
    property bool bitrateWritable: qualityWritable
    property bool hdrWritable: false
    property bool chromaWritable: false
    property string currentChroma: String(values.chroma || "420")
    property int bitrateMaximum: 150000

    function desktopToggle(key, option, defaultValue) {
        const setting = values[key]
        const raw = values[option]
        return {
            value: raw === "on" || raw === "off" ? raw === "on"
                : setting && typeof setting.value === "boolean" ? setting.value : defaultValue,
            writable: writable && (!setting || setting.writable === true)
        }
    }

    function hostMute() {
        const preference = values.remoteAudioMuted
        const raw = values["audio-on-host"]
        const value = raw === "on" || raw === "off" ? raw === "off" : preference && preference.value
        return typeof value === "boolean"
            ? {value: value, writable: writable && (!preference || preference.writable === true)} : null
    }

    readonly property var settings: ({
        resolution: {value: values.resolution, writable: qualityWritable, options: [
            {value: "host", label: qsTr("跟随被控端")}, {value: "1280x720", label: "720p"},
            {value: "1920x1080", label: "1080p"}, {value: "2560x1440", label: "1440p"},
            {value: "3840x2160", label: "2160p"}
        ]},
        frameRate: {value: Number(values.fps), writable: qualityWritable, options: [
            {value: 30, label: "30 FPS"}, {value: 60, label: "60 FPS"},
            {value: 120, label: "120 FPS"}, {value: 144, label: "144 FPS"}
        ]},
        hdr: {value: values.hdr === "on" || values.hdr === true, writable: qualityWritable && hdrWritable},
        chroma: {value: currentChroma, writable: qualityWritable && chromaWritable, options: [
            {value: "420", label: "4:2:0"}, {value: "444", label: "4:4:4"}
        ]},
        bitrate: {value: Number(values.bitrate), writable: bitrateWritable,
            minimum: 500, maximum: bitrateMaximum, step: 500},
        remoteAudioMuted: hostMute(),
        swapMouseButtons: values["mouse-buttons-swap"] === undefined ? null : {value: values["mouse-buttons-swap"] === "on", writable: inputWritable},
        clipboardSync: desktopToggle("clipboardSync", "clipboard-sync", true),
        autoUnlock: desktopToggle("autoUnlock", "auto-unlock", false),
        reverseScroll: values["reverse-scroll-direction"] === undefined ? null : {value: values["reverse-scroll-direction"] === "on", writable: inputWritable}
    })
}
