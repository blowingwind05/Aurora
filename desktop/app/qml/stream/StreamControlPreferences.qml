// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15

QtObject {
    property var values: ({})
    property bool writable: false
    property bool inputWritable: writable
    property bool bitrateWritable: writable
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
        resolution: {value: values.resolution, writable: writable, options: [
            {value: "host", label: qsTr("跟随被控端")}, {value: "1280x720", label: "720p"},
            {value: "1920x1080", label: "1080p"}, {value: "2560x1440", label: "1440p"},
            {value: "3840x2160", label: "2160p"}
        ]},
        frameRate: {value: Number(values.fps), writable: writable, options: [
            {value: 30, label: "30 FPS"}, {value: 60, label: "60 FPS"},
            {value: 120, label: "120 FPS"}, {value: 144, label: "144 FPS"}
        ]},
        bitrate: {value: Number(values.bitrate), writable: bitrateWritable,
            minimum: 500, maximum: bitrateMaximum, step: 500},
        codec: {value: values["video-codec"], writable: writable, options: [
            {value: "auto", label: qsTr("自动")}, {value: "H.264", label: "H.264"},
            {value: "HEVC", label: "HEVC"}, {value: "AV1", label: "AV1"}
        ]},
        hdr: {value: values.hdr === "on", writable: writable},
        audioConfiguration: {value: values["audio-config"], writable: writable, options: [
            {value: "stereo", label: qsTr("立体声")}, {value: "5.1-surround", label: qsTr("5.1 环绕声")},
            {value: "7.1-surround", label: qsTr("7.1 环绕声")}
        ]},
        remoteAudioMuted: hostMute(),
        swapMouseButtons: values["mouse-buttons-swap"] === undefined ? null : {value: values["mouse-buttons-swap"] === "on", writable: inputWritable},
        clipboardSync: desktopToggle("clipboardSync", "clipboard-sync", true),
        autoUnlock: desktopToggle("autoUnlock", "auto-unlock", false),
        reverseScroll: values["reverse-scroll-direction"] === undefined ? null : {value: values["reverse-scroll-direction"] === "on", writable: inputWritable}
    })
    readonly property var mouseMode: ({
        value: values["absolute-mouse"] === "off" ? "relative" : "desktop",
        writable: inputWritable,
        options: [{value: "desktop", label: qsTr("桌面指针")}, {value: "relative", label: qsTr("锁定鼠标（相对）")}]
    })
}
