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
    val StatusOnline = Color(0xFF244FC5)
    val AvatarBg = Color(0xFFDCE8FA)

    val DisabledText = Color(0xFF8390A1)
    val OnlineBadgeBg = Color(0xFFF5F7FA)
    val WallpaperGradientBottom = Color(0xD60B1122)
    val OfflineMist = Color(0x4DFBFBFB)

    val SwitchOffTrack = Color(0xFFCBD3DE)
    val InputBorder = Color(0xFFCDD7E6)

    val DestructiveRowText = Color(0xFFA43B47)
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
