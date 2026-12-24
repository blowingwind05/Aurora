// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI
#if os(iOS)
import UIKit
#endif

public enum AuroraPalette {
    public static let removeImage = Color(red: 1, green: 0x3B / 255.0, blue: 0x30 / 255.0).opacity(0.85)
    public static let presetScrollThumb = Color(red: 0xCB / 255.0, green: 0xD5 / 255.0, blue: 0xE1 / 255.0)
    public static let screensaverBackground = Color(red: 0x0B / 255.0, green: 0x16 / 255.0, blue: 0x2A / 255.0)
    public static let screensaverMatte = Color.black
    public static let frame = Color(red: 0xED / 255.0, green: 0xF1 / 255.0, blue: 0xF8 / 255.0)
    public static let paper = Color(red: 0xF9 / 255.0, green: 0xFA / 255.0, blue: 0xFC / 255.0)
    public static let white = Color.white
    public static let ink = Color(red: 0x19 / 255.0, green: 0x28 / 255.0, blue: 0x3F / 255.0)
    public static let muted = Color(red: 0x52 / 255.0, green: 0x61 / 255.0, blue: 0x76 / 255.0)
    public static let line = Color(red: 0xDB / 255.0, green: 0xE2 / 255.0, blue: 0xED / 255.0)
    public static let selected = Color(red: 0xE2 / 255.0, green: 0xE7 / 255.0, blue: 0xEF / 255.0)
    public static let presetFill = Color(red: 0xEA / 255.0, green: 0xF2 / 255.0, blue: 0xFC / 255.0)
    public static let blue = Color(red: 0x08 / 255.0, green: 0x7C / 255.0, blue: 0xF5 / 255.0)
    public static let primarySolid = Color(red: 0x07 / 255.0, green: 0x6B / 255.0, blue: 0xD3 / 255.0)
    public static let strongBlue = Color(red: 0x23 / 255.0, green: 0x50 / 255.0, blue: 0xB4 / 255.0)
    public static let signalWarning = Color(red: 0xA5 / 255.0, green: 0x68 / 255.0, blue: 0x14 / 255.0)
    public static let latencyFill = blue.opacity(0.18)
    public static let latencyHalo = blue.opacity(0.12)
    public static let statusOnline = Color(red: 0x24 / 255.0, green: 0x4F / 255.0, blue: 0xC5 / 255.0)
    public static let avatarBg = Color(red: 0xDC / 255.0, green: 0xE8 / 255.0, blue: 0xFA / 255.0)
    public static let disabledText = Color(red: 0x83 / 255.0, green: 0x90 / 255.0, blue: 0xA1 / 255.0)
    public static let onlineBadgeBg = Color(red: 0xF5 / 255.0, green: 0xF7 / 255.0, blue: 0xFA / 255.0)
    public static let destructiveText = Color(red: 0xA4 / 255.0, green: 0x3B / 255.0, blue: 0x47 / 255.0)
    public static let dangerFill = Color(red: 0xFB / 255.0, green: 0xE7 / 255.0, blue: 0xE7 / 255.0)
    public static let dangerText = Color(red: 0x9C / 255.0, green: 0x2B / 255.0, blue: 0x2B / 255.0)
    public static let sheetBackdrop = Color(red: 0x19 / 255.0, green: 0x28 / 255.0, blue: 0x3F / 255.0).opacity(0.35)
    public static let sheetHandle = Color(red: 0xD7 / 255.0, green: 0xDE / 255.0, blue: 0xEA / 255.0)
    public static let toastBg = Color(red: 0x20 / 255.0, green: 0x26 / 255.0, blue: 0x31 / 255.0)
    public static let streamStageBg = Color(red: 0x09 / 255.0, green: 0x0D / 255.0, blue: 0x14 / 255.0)
    public static let connectionBackground = Color(red: 0x11 / 255.0, green: 0x1A / 255.0, blue: 0x26 / 255.0)
    public static let connectionSpinner = white.opacity(0.85)
    public static let connectionTitle = white.opacity(0.92)
    public static let connectionDetail = white.opacity(0.52)
    public static let connectionCancelFill = white.opacity(0.10)
    public static let connectionCancelText = white.opacity(0.82)
    public static let streamHudBg = Color(red: 0x0F / 255.0, green: 0x17 / 255.0, blue: 0x2A / 255.0).opacity(0.78)

    public static let dialogShadow = AuroraPalette.ink.opacity(0.2)
    public static let wallpaperOffline = Color.white.opacity(0.30)
    public static let wallpaperGradientEnd = Color(red: 0.043, green: 0.067, blue: 0.133).opacity(0.84)
    public static let wallpaperAppBadge = Color.black.opacity(0.56)
    public static let terminalSurface = Color(red: 0.05, green: 0.08, blue: 0.12)
    public static let drawerShadow = AuroraPalette.ink.opacity(0.15)
    public static let exitFill = Color(red: 0.988, green: 0.945, blue: 0.949)
    public static let controlShadow = AuroraPalette.ink.opacity(0.22)
    public static let gameGlass = AuroraPalette.ink.opacity(0.45)
    public static let gameOutline = Color.white.opacity(0.5)
    public static let wheelGlass = AuroraPalette.ink.opacity(0.36)
    public static let wheelOutline = Color.white.opacity(0.47)
    public static let wheelShadow = Color.black.opacity(0.25)
    public static let gameLabel = Color.white.opacity(0.8)
    public static let keyboardSurface = AuroraPalette.paper.opacity(0.95)
    public static let keyboardShadow = connectionBackground.opacity(0.267)
    public static let keySurface = paper
    public static let keyOutline = Color(red: 0xC6 / 255.0, green: 0xD1 / 255.0, blue: 0xE0 / 255.0)
    public static let keyDown = keyOutline
    public static let keySelected = presetFill
    public static let keyAuxiliary = line
    public static let keyDanger = destructiveText
    public static let keyHint = Color(red: 0x8C / 255.0, green: 0x99 / 255.0, blue: 0xAC / 255.0)
    public static let cursorShadow = Color.black.opacity(0.45)
    public static let drawerScrim = AuroraPalette.ink.opacity(0.24)
    public static let floatingSurface = Color(red: 0.969, green: 0.976, blue: 0.992)
    public static let clear = Color.clear
    #if os(iOS)
    public static let uiClear = UIColor(clear)
    public static let uiKeyboardSurface = UIColor(keyboardSurface)
    #endif
    public static let loginFill = blue
    public static let loginDisabled = loginFill.opacity(0.5)
    public static let primaryDisabled = primarySolid.opacity(0.5)
    public static let primaryInactive = primarySolid.opacity(0.45)
    public static let gamePressed = blue.opacity(0.8)
    public static let gamePrimary = blue.opacity(0.66)
    public static let wheelThumb = white.opacity(0.88)
    public static let gameHighlight = Color.cyan
    public static let terminalSystem = Color.cyan
    public static let terminalCommand = Color.green
    public static let terminalOutput = white
    public static let wallpaperGradientStart = clear
    public static let wallpaperFallback = [strongBlue, blue]
    public static let inactiveDotOpacity = 0.2
    public static let disabledControlOpacity = 0.55
}
