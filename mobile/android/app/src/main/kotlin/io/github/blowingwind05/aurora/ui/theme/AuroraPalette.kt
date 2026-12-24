// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.theme

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color

/**
 * Exact light-theme design tokens from `docs/visual-design/source/aurora-mobile.css`
 * and `docs/visual-design/visual-guidelines.md`.
 */
object AuroraColors {
    val Frame = Color(0xFFEDF1F8)
    val Paper = Color(0xFFF9FAFC)
    val White = Color(0xFFFFFFFF)
    val Ink = Color(0xFF19283F)
    val Muted = Color(0xFF526176)
    val Line = Color(0xFFDBE2ED)
    val SubtleDivider = Color(0xFFE7EBF3)

    val Selected = Color(0xFFE2E7EF)
    val Hover = Color(0xFFE8EDF4)
    val PresetSelectedFill = Color(0xFFEAF2FC)

    val Blue = Color(0xFF087CF5)
    val PrimarySolid = Color(0xFF076BD3)
    val StrongBlue = Color(0xFF2350B4)
    val SignalWarning = Color(0xFFA56814)
    val LatencyFill = Blue.copy(alpha = 0.18f)
    val LatencyHalo = Blue.copy(alpha = 0.12f)
    val StatusOnline = Color(0xFF244FC5)
    val AvatarBg = Color(0xFFDCE8FA)

    val DisabledText = Color(0xFF8390A1)
    val OnlineBadgeBg = Color(0xFFF5F7FA)
    val WallpaperGradientBottom = Color(0xD60B1122)
    val OfflineMist = Color(0x4DFBFBFB)

    val SwitchOffTrack = Color(0xFFCBD3DE)
    val InputBorder = Color(0xFFCDD7E6)

    val DestructiveRowText = Color(0xFFA43B47)
    val PictureMatte = Color(0xFF000000)
    val RemovePicture = Color(0xFFFF3B30).copy(alpha = .85f)
    val PictureOutline = Color(0xFFC6D1E0)
    val PresetScrollThumb = Color(0xFFCBD5E1)
    val DangerFill = Color(0xFFFBE7E7)
    val DangerText = Color(0xFF9C2B2B)

    val SheetBackdrop = Color(0x5919283F)
    val SheetHandle = Color(0xFFD7DEEA)
    val ToastBg = Color(0xFF202631)
    val ToastFg = Color(0xFFF8FAFC)

    val StreamStageBg = Color(0xFF111A26)
    val StreamRailBg = Color(0xFF1D293A)
    val StreamText = Color(0xFFF8FAFC)
    val StreamHudBg = Color(0xC9101823)

    val WallpaperAppBadge = Color(0xB80F172A)
    val StreamHighlight = Color(0xFF38BDF8)
    val StreamSecondaryText = Color(0xFFE2E8F0)
    val StreamChevron = Color(0xFF8C99AC)
    val StreamExitFill = Color(0xFFFCF1F2)
    val SelectedChoiceInk = Color(0xFF173D83)
    val FloatingControlSurface = Color(0xFFF7F9FD)
    val DrawerScrim = Color(0x3D19283F)
    val GameGlass = Color(0x7319283F)
    val GameOutline = Color(0x80FFFFFF)
    val GamePressed = Color(0xCC087CF5)
    val GamePrimary = Color(0xA8087CF5)
    val GamePrimaryOutline = Color(0xCCBFDBFE)
    val GameWheelThumb = Color(0xE6FFFFFF)
    val ComboKeyFill = Color(0xFFF2F6FC)
    val ComboKeyLine = Color(0xFFC8DDFB)
    val CursorOutline = Color(0xFF0F172A)
    val StreamStatsText = Color(0xFFF1F5F9)
    val TerminalSurface = Color(0xFF0D131D)
    val TerminalLine = Color(0xFF233044)
    val TerminalSystem = Color(0xFF60A5FA)
    val TerminalCommand = Color(0xFF34D399)
    val TransferLine = Color(0xFFC7DDFB)
    val ForwardingActive = Color(0xFF10B981)

    val Clear = Color.Transparent
    val LoginFill = Blue
    val LoginDisabled = LoginFill.copy(alpha = .5f)
    val OnPrimary = White
    val PrimaryDisabled = PrimarySolid.copy(alpha = .5f)
    val OnPrimaryDisabled = White.copy(alpha = .9f)
    val NavigationBarDark = Color(0xFFCCCCCC)
    val TailscaleDot = Color(0xFF141414)
    val TailscaleDotMuted = TailscaleDot.copy(alpha = .22f)
    val WallpaperTitle = White
    val WallpaperGradientStart = Clear

    val ConnectionSpinner = White.copy(alpha = .85f)
    val ConnectionTitle = White.copy(alpha = .92f)
    val ConnectionDetail = White.copy(alpha = .52f)
    val ConnectionCancelFill = White.copy(alpha = .10f)
    val ConnectionCancelText = White.copy(alpha = .82f)
    val KeyboardSurface = Paper.copy(alpha = .96f)
    val KeyboardShadow = StreamStageBg.copy(alpha = 0.267f)
    val KeySurface = Paper
    val KeyOutline = Color(0xFFC6D1E0)
    val KeyDown = KeyOutline
    val KeySelected = PresetSelectedFill
    val KeyAuxiliary = Line
    val KeyDanger = DestructiveRowText
    val KeyHint = StreamChevron
    val TerminalOutput = StreamSecondaryText
    val TerminalInput = StreamRailBg
    val TerminalInputText = StreamText
    const val DisabledActionOpacity = .45f
    fun choiceForeground(color: Color, enabled: Boolean) =
        if (enabled) color else color.copy(alpha = .48f)
    const val DisabledControlOpacity = .50f
    const val DisabledSliderOpacity = .55f
}

private val AuroraLightColorScheme = lightColorScheme(
    primary = AuroraColors.Blue,
    onPrimary = AuroraColors.White,
    background = AuroraColors.Paper,
    onBackground = AuroraColors.Ink,
    surface = AuroraColors.White,
    onSurface = AuroraColors.Ink,
    surfaceVariant = AuroraColors.Frame,
    onSurfaceVariant = AuroraColors.Muted,
    outline = AuroraColors.Line,
    error = AuroraColors.DangerText,
)

@Composable
fun AuroraMobileTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = AuroraLightColorScheme,
        content = content,
    )
}
