// SPDX-License-Identifier: GPL-3.0-only
pragma Singleton
import QtQuick 2.15

QtObject {
    readonly property bool windows: Qt.platform.os === "windows"
    readonly property bool mac: Qt.platform.os === "osx"
    readonly property string font: windows ? "Microsoft YaHei UI" : mac ? "PingFang SC" : Qt.application.font.family
    readonly property int emphasisWeight: windows ? Font.Bold : Font.DemiBold
    readonly property int headingWeight: emphasisWeight
    readonly property color frame: "#EDF1F8"
    readonly property color workspace: "#F9FAFC"
    readonly property color ink: "#19283F"
    readonly property color muted: "#526176"
    readonly property color frameLine: "#C6D1E0"
    readonly property color panelLine: "#DBE2ED"
    readonly property color divider: "#E7EBF3"
    readonly property color blue: "#087CF5"
    readonly property color statusBlue: "#244FC5"
    readonly property color selected: "#E2E7EF"
    readonly property color hover: "#E8EDF4"
    readonly property color hoverInk: "#252A31"
    readonly property color disabled: "#7A8494"

    // Common surfaces and foregrounds.
    readonly property color clear: "transparent"
    readonly property real disabledPrimaryOpacity: 0.45
    readonly property real disabledControlOpacity: 0.55
    readonly property real disabledStreamToggleOpacity: 0.6
    readonly property color surface: "#FFFFFF"
    readonly property color onAccent: "#FFFFFF"

    // Interaction and feedback.
    readonly property color blueHover: "#076DDA"
    readonly property color bluePressed: "#175CB7"
    readonly property color actionBlue: "#2350B4"
    readonly property color danger: "#A82539"
    readonly property color dangerFill: "#FCEAEA"
    readonly property color dangerHover: "#F6E4E7"
    readonly property color warning: "#A56814"
    readonly property color subtleSurface: "#F3F5F8"
    readonly property color scrim: "#5919283F"

    // Desktop update affordance and modal.
    readonly property color updateHover: Qt.rgba(blue.r, blue.g, blue.b, 0.09)
    readonly property color updatePressed: Qt.rgba(blue.r, blue.g, blue.b, 0.15)
    readonly property color updateTrack: Qt.rgba(blue.r, blue.g, blue.b, 0.16)
    readonly property color updateBackdrop: Qt.rgba(ink.r, ink.g, ink.b, 0.22)
    readonly property color updateShadow: Qt.rgba(ink.r, ink.g, ink.b, 0.018)

    // Component-specific colors.
    readonly property color avatarBackground: "#DEECFA"
    readonly property color closeButtonHover: "#C42B1C"
    readonly property color selectedChoiceInk: "#173D83"
    readonly property color progressTrack: "#D6E4FA"
    readonly property color connectionProgressTrack: "#D4E0F2"
    readonly property color fieldLine: "#CDD7E6"
    readonly property color fieldHoverLine: "#A8B8CE"
    readonly property color scrollThumb: "#A1AEC2"
    readonly property color switchOffLine: "#8E9BB0"
    readonly property color switchOffThumb: "#6D7C92"
    readonly property color streamSwitchOffTrack: "#C6CFDC"
    readonly property color offlineIndicator: "#68788D"
    readonly property color floatingControlSurface: "#F7F9FD"
    readonly property color streamDetailsHeader: "#F3F6FB"
    readonly property color streamSurface: "#151D2A"
    readonly property color tooltipSurface: "#202631"
    readonly property color tooltipInk: "#F8FAFC"
    readonly property color tooltipShadow: Qt.rgba(0, 0, 0, 0.027)
    readonly property color permissionActionHover: "#EDF2FC"
    readonly property color permissionActionBorder: "#BBD3F8"
    readonly property color permissionGrantedSurface: "#EAF1FD"
    readonly property color permissionDropSurface: "#F6F8FC"
    readonly property color permissionDropLine: "#B9C7DC"

    // Wallpaper and privacy previews.
    readonly property color privacyRemove: Qt.rgba(1, 59 / 255, 48 / 255, 0.85)
    readonly property color privacyFrame: "#1219283F"
    readonly property color privacySelectedText: "#173D83"
    readonly property color wallpaperSelection: "#EDF4FD"
    readonly property color wallpaperPlaceholder: "#446D66"
    readonly property color wallpaperOfflineVeil: Qt.rgba(251 / 255, 251 / 255, 251 / 255, 0.3)
    readonly property color wallpaperGradientStart: "#000B1122"
    readonly property color wallpaperGradientMiddle: "#700B1122"
    readonly property color wallpaperGradientEnd: "#DB0B1122"
    readonly property color wallpaperTitle: "#FFFFFF"
    readonly property color wallpaperAddress: "#F3F6FF"
    readonly property color wallpaperDivider: "#70F3F6FF"

    // Align the page columns in window coordinates at fractional display scales.
    function panelEdge(page, offset, scale) {
        if (scale <= 0 || scale === Math.floor(scale))
            return offset
        let origin = 0
        for (let item = page; item; item = item.parent)
            origin += item.x
        return Math.round((origin + offset) * scale) / scale - origin
    }

    function icon(name) {
        return iconAsset("lucide/" + name + ".svg")
    }

    function desktopAsset(path) {
        return Qt.resolvedUrl("../../../Assets/" + path)
    }

    function iconAsset(path) {
        return desktopAsset("icons/" + path)
    }

    readonly property url tailscale: desktopAsset("tailscale-dot.svg")
    readonly property url github: iconAsset("primer/mark-github-16.svg")
}
