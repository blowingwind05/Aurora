// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.icons

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.rotate
import androidx.compose.ui.graphics.drawscope.scale
import androidx.compose.ui.graphics.vector.PathParser
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp

// Paths from docs/visual-design/assets/icons. See About for the license notices.
private fun svgPath(data: String) = PathParser().parsePathString(data).toPath()
private val vectorStroke = Stroke(width = 2f, cap = StrokeCap.Round, join = StrokeJoin.Round)

private val appsDiamondPath = svgPath(
    "M18.4923 2.33088L21.671 5.50966C22.5497 6.38834 22.5497 7.81296 21.671 8.69164L19.0866 11.2756C20.1696 11.438 21 12.3723 21 13.5006V18.7506C21 19.9932 19.9926 21.0006 18.75 21.0006H5.25C4.00736 21.0006 3 19.9932 3 18.7506V5.25055C3 4.00791 4.00736 3.00055 5.25 3.00055H10.5C11.6289 3.00055 12.5637 3.83201 12.7253 4.91596L15.3103 2.33088C16.189 1.45221 17.6136 1.45221 18.4923 2.33088ZM4.5 18.7506C4.5 19.1648 4.83579 19.5006 5.25 19.5006L11.249 19.4999L11.25 12.7506L4.5 12.7499V18.7506ZM12.749 19.4999L18.75 19.5006C19.1642 19.5006 19.5 19.1648 19.5 18.7506V13.5006C19.5 13.0863 19.1642 12.7506 18.75 12.7506L12.749 12.7499V19.4999ZM10.5 4.50055H5.25C4.83579 4.50055 4.5 4.83634 4.5 5.25055V11.2499H11.25V5.25055C11.25 4.83634 10.9142 4.50055 10.5 4.50055ZM12.75 9.30988V11.2506L14.69 11.2499L12.75 9.30988ZM16.3709 3.39154L13.1922 6.57032C12.8993 6.86321 12.8993 7.33808 13.1922 7.63098L16.3709 10.8097C16.6638 11.1026 17.1387 11.1026 17.4316 10.8097L20.6104 7.63098C20.9033 7.33808 20.9033 6.86321 20.6104 6.57032L17.4316 3.39154C17.1387 3.09865 16.6638 3.09865 16.3709 3.39154Z",
)

private val gitHubPath = svgPath(
    "M6.766 11.328c-2.063-.25-3.516-1.734-3.516-3.656 0-.781.281-1.625.75-2.188-.203-.515-.172-1.609.063-2.062.625-.078 1.468.25 1.968.703.594-.187 1.219-.281 1.985-.281.765 0 1.39.094 1.953.265.484-.437 1.344-.765 1.969-.687.218.422.25 1.515.046 2.047.5.593.766 1.39.766 2.203 0 1.922-1.453 3.375-3.547 3.64.531.344.89 1.094.89 1.954v1.625c0 .468.391.734.86.547C13.781 14.359 16 11.53 16 8.03 16 3.61 12.406 0 7.984 0 3.563 0 0 3.61 0 8.031a7.88 7.88 0 0 0 5.172 7.422c.422.156.828-.125.828-.547v-1.25c-.219.094-.5.156-.75.156-1.031 0-1.64-.562-2.078-1.609-.172-.422-.36-.672-.719-.719-.187-.015-.25-.093-.25-.187 0-.188.313-.328.625-.328.453 0 .844.281 1.25.86.313.452.64.655 1.031.655s.641-.14 1-.5c.266-.265.47-.5.657-.656",
)

private val keyRoundPath = svgPath(
    "M2.586 17.414A2 2 0 0 0 2 18.828V21a1 1 0 0 0 1 1h3a1 1 0 0 0 1-1v-1a1 1 0 0 1 1-1h1a1 1 0 0 0 1-1v-1a1 1 0 0 1 1-1h.172a2 2 0 0 0 1.414-.586l.814-.814a6.5 6.5 0 1 0-4-4z",
)

private val folderSyncPath = svgPath(
    "M9 20H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h3.9a2 2 0 0 1 1.69.9l.81 1.2a2 2 0 0 0 1.67.9H20a2 2 0 0 1 2 2v.5" +
        "M12 10v4h4" +
        "M12 14l1.535-1.605a5 5 0 0 1 8 1.5" +
        "M22 22v-4h-4" +
        "M22 18l-1.535 1.605a5 5 0 0 1-8-1.5",
)

private val fileDownPath = svgPath("M6 22a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h8a2.4 2.4 0 0 1 1.704.706l3.588 3.588A2.4 2.4 0 0 1 20 8v12a2 2 0 0 1-2 2z M14 2v5a1 1 0 0 0 1 1h5 M12 18v-6 M9 15l3 3 3-3")
private val updateArrow = svgPath("M12 6.8v9.7m-4-4 4 4 4-4")
private val refreshPath = svgPath(
    "M3 12a9 9 0 0 1 9-9 9.75 9.75 0 0 1 6.74 2.74L21 8" +
        "M21 3v5h-5" +
        "M21 12a9 9 0 0 1-9 9 9.75 9.75 0 0 1-6.74-2.74L3 16" +
        "M8 16H3v5",
)

private val gearPath = svgPath(
    "M9.671 4.136a2.34 2.34 0 0 1 4.659 0 2.34 2.34 0 0 0 3.319 1.915 2.34 2.34 0 0 1 2.33 4.033 2.34 2.34 0 0 0 0 3.831 2.34 2.34 0 0 1-2.33 4.033 2.34 2.34 0 0 0-3.319 1.915 2.34 2.34 0 0 1-4.659 0 2.34 2.34 0 0 0-3.32-1.915 2.34 2.34 0 0 1-2.33-4.033 2.34 2.34 0 0 0 0-3.831A2.34 2.34 0 0 1 6.35 6.051a2.34 2.34 0 0 0 3.319-1.915",
)

// Lucide keyboard actions, matching the preview SVGs.
private val keyboardPencilPath = svgPath("M21.174 6.812a1 1 0 0 0-3.986-3.987L3.842 16.174a2 2 0 0 0-.5.83l-1.321 4.352a.5.5 0 0 0 .623.622l4.353-1.32a2 2 0 0 0 .83-.497z M15 5 L19 9")
private val keyboardTrashPath = svgPath("M10 11v6 M14 11v6 M19 6v14a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2V6 M3 6h18 M8 6V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2")
private val keyboardChevronDownPath = svgPath("m6 9 6 6 6-6")

enum class AuroraIconKind {
    Pencil, Trash, ChevronDown,
    Monitor,
    Refresh, FileDown, Update,
    Gear,
    AppsDiamond,
    KeyRound,
    Eye,
    EyeOff,
    Sliders,
    ChevronRight,
    ChevronLeft,
    ExternalLink,
    Close,
    Copy,
    Logout,
    Keyboard,
    Pointer,
    FolderSync,
    SquarePlay,
    SquareTerminal,
    PanelsTopLeft,
    Menu,
    QuestionCircle,
    MessageSquare,
    Info,
    Lock,
    RotateCcw,
    Power,
    Mail,
    GitHub,
    Check,
    Plus,
}

/**
 * Crisp vector icon renderer matching Lucide 1.77 / Fluent / Aurora custom SVGs in `aurora-mobile.css`.
 */
@Composable
fun AuroraIcon(
    kind: AuroraIconKind,
    tint: Color,
    modifier: Modifier = Modifier,
    size: Dp = 20.dp,
) {
    Canvas(modifier = modifier.size(size)) {
        val w = this.size.width
        val h = this.size.height
        fun sx(v: Float) = v / 24f * w
        fun sy(v: Float) = v / 24f * h
        val stroke = Stroke(width = sx(2f), cap = StrokeCap.Round, join = StrokeJoin.Round)
        val thinStroke = Stroke(width = sx(1.75f), cap = StrokeCap.Round, join = StrokeJoin.Round)

        when (kind) {
            AuroraIconKind.Monitor -> {
                drawRoundRect(
                    color = tint,
                    topLeft = Offset(sx(2f), sy(3f)),
                    size = Size(sx(20f), sy(14f)),
                    cornerRadius = CornerRadius(sx(2f), sy(2f)),
                    style = stroke,
                )
                drawLine(tint, Offset(sx(8f), sy(21f)), Offset(sx(16f), sy(21f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
                drawLine(tint, Offset(sx(12f), sy(17f)), Offset(sx(12f), sy(21f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
            }

            AuroraIconKind.Menu -> {
                drawLine(tint, Offset(sx(4f), sy(5f)), Offset(sx(20f), sy(5f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
                drawLine(tint, Offset(sx(4f), sy(12f)), Offset(sx(20f), sy(12f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
                drawLine(tint, Offset(sx(4f), sy(19f)), Offset(sx(20f), sy(19f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
            }

            AuroraIconKind.Pencil -> scale(w / 24f, h / 24f, pivot = Offset.Zero) {
                drawPath(keyboardPencilPath, tint, style = vectorStroke)
            }
            AuroraIconKind.Trash -> scale(w / 24f, h / 24f, pivot = Offset.Zero) {
                drawPath(keyboardTrashPath, tint, style = vectorStroke)
            }
            AuroraIconKind.ChevronDown -> scale(w / 24f, h / 24f, pivot = Offset.Zero) {
                drawPath(keyboardChevronDownPath, tint, style = vectorStroke)
            }
            AuroraIconKind.FileDown -> scale(w / 24f, h / 24f, pivot = Offset.Zero) {
                drawPath(fileDownPath, tint, style = vectorStroke)
            }
            AuroraIconKind.Update -> scale(w / 24f, h / 24f, pivot = Offset.Zero) {
                drawCircle(tint, 10f, Offset(12f, 12f))
                drawPath(updateArrow, AuroraColors.OnPrimary, style = vectorStroke)
            }
            AuroraIconKind.Refresh -> scale(w / 24f, h / 24f, pivot = Offset.Zero) {
                drawPath(refreshPath, tint, style = vectorStroke)
            }

            AuroraIconKind.Gear -> scale(w / 24f, h / 24f, pivot = Offset.Zero) {
                drawPath(gearPath, tint, style = vectorStroke)
                drawCircle(tint, 3f, Offset(12f, 12f), style = vectorStroke)
            }

            AuroraIconKind.AppsDiamond -> scale(w / 24f, h / 24f, pivot = Offset.Zero) {
                drawPath(appsDiamondPath, tint)
            }

            AuroraIconKind.KeyRound -> scale(w / 24f, h / 24f, pivot = Offset.Zero) {
                drawPath(keyRoundPath, tint, style = vectorStroke)
                drawCircle(tint, 1.5f, Offset(16.5f, 7.5f))
            }

            AuroraIconKind.Eye, AuroraIconKind.EyeOff -> {
                val outline = Path().apply {
                    moveTo(sx(2f), sy(12f))
                    cubicTo(sx(8f), sy(3f), sx(16f), sy(3f), sx(22f), sy(12f))
                    cubicTo(sx(16f), sy(21f), sx(8f), sy(21f), sx(2f), sy(12f))
                    close()
                }
                drawPath(outline, tint, style = stroke)
                drawCircle(tint, sx(3f), Offset(sx(12f), sy(12f)), style = stroke)
                if (kind == AuroraIconKind.EyeOff)
                    drawLine(tint, Offset(sx(3f), sy(3f)), Offset(sx(21f), sy(21f)),
                        strokeWidth = stroke.width, cap = StrokeCap.Round)
            }

            AuroraIconKind.Sliders -> {
                drawLine(tint, Offset(sx(3f), sy(7f)), Offset(sx(5.5f), sy(7f)), strokeWidth = thinStroke.width, cap = StrokeCap.Round)
                drawLine(tint, Offset(sx(10.5f), sy(7f)), Offset(sx(21f), sy(7f)), strokeWidth = thinStroke.width, cap = StrokeCap.Round)
                drawCircle(tint, radius = sx(2.5f), center = Offset(sx(8f), sy(7f)), style = thinStroke)

                drawLine(tint, Offset(sx(3f), sy(17f)), Offset(sx(13.5f), sy(17f)), strokeWidth = thinStroke.width, cap = StrokeCap.Round)
                drawLine(tint, Offset(sx(18.5f), sy(17f)), Offset(sx(21f), sy(17f)), strokeWidth = thinStroke.width, cap = StrokeCap.Round)
                drawCircle(tint, radius = sx(2.5f), center = Offset(sx(16f), sy(17f)), style = thinStroke)
            }

            AuroraIconKind.ChevronRight -> {
                val p = Path().apply {
                    moveTo(sx(9f), sy(6f))
                    lineTo(sx(15f), sy(12f))
                    lineTo(sx(9f), sy(18f))
                }
                drawPath(p, tint, style = stroke)
            }

            AuroraIconKind.ChevronLeft -> {
                val p = Path().apply {
                    moveTo(sx(15f), sy(6f))
                    lineTo(sx(9f), sy(12f))
                    lineTo(sx(15f), sy(18f))
                }
                drawPath(p, tint, style = stroke)
            }

            AuroraIconKind.ExternalLink -> {
                rotate(-45f, Offset(w * 0.5f, h * 0.5f)) {
                    drawLine(tint, Offset(sx(5f), sy(12f)), Offset(sx(19f), sy(12f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
                    val p = Path().apply {
                        moveTo(sx(12f), sy(5f))
                        lineTo(sx(19f), sy(12f))
                        lineTo(sx(12f), sy(19f))
                    }
                    drawPath(p, tint, style = stroke)
                }
            }

            AuroraIconKind.Close -> {
                drawLine(tint, Offset(sx(18f), sy(6f)), Offset(sx(6f), sy(18f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
                drawLine(tint, Offset(sx(6f), sy(6f)), Offset(sx(18f), sy(18f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
            }

            AuroraIconKind.Copy -> {
                drawRoundRect(tint, Offset(sx(8f), sy(8f)), Size(sx(14f), sy(14f)), CornerRadius(sx(2f)), style = stroke)
                val p = Path().apply {
                    moveTo(sx(4f), sy(16f))
                    lineTo(sx(3f), sy(16f))
                    lineTo(sx(3f), sy(3f))
                    lineTo(sx(15f), sy(3f))
                    lineTo(sx(15f), sy(4f))
                }
                drawPath(p, tint, style = stroke)
            }

            AuroraIconKind.Logout -> {
                val arrow = Path().apply {
                    moveTo(sx(16f), sy(17f))
                    lineTo(sx(21f), sy(12f))
                    lineTo(sx(16f), sy(7f))
                }
                drawPath(arrow, tint, style = stroke)
                drawLine(tint, Offset(sx(21f), sy(12f)), Offset(sx(9f), sy(12f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
                val door = Path().apply {
                    moveTo(sx(9f), sy(21f))
                    lineTo(sx(4f), sy(21f))
                    lineTo(sx(4f), sy(3f))
                    lineTo(sx(9f), sy(3f))
                }
                drawPath(door, tint, style = stroke)
            }

            AuroraIconKind.Keyboard -> {
                drawRoundRect(tint, Offset(sx(2f), sy(5f)), Size(sx(20f), sy(14f)), CornerRadius(sx(2f)), style = stroke)
                for (kx in listOf(6f, 10f, 14f, 18f)) {
                    drawCircle(tint, radius = sx(1.05f), center = Offset(sx(kx), sy(9.2f)))
                    drawCircle(tint, radius = sx(1.05f), center = Offset(sx(kx), sy(12.8f)))
                }
                drawLine(tint, Offset(sx(8f), sy(16f)), Offset(sx(16f), sy(16f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
            }

            AuroraIconKind.Pointer -> {
                drawRoundRect(tint, Offset(sx(3f), sy(4f)), Size(sx(18f), sy(16f)), CornerRadius(sx(4f)), style = stroke)
                drawLine(tint, Offset(sx(3f), sy(15f)), Offset(sx(21f), sy(15f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
                drawLine(tint, Offset(sx(12f), sy(15f)), Offset(sx(12f), sy(20f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
            }

            AuroraIconKind.FolderSync -> scale(w / 24f, h / 24f, pivot = Offset.Zero) {
                drawPath(folderSyncPath, tint, style = vectorStroke)
            }

            AuroraIconKind.SquarePlay -> {
                drawRoundRect(tint, Offset(sx(3f), sy(3f)), Size(sx(18f), sy(18f)), CornerRadius(sx(2f)), style = stroke)
                val tri = Path().apply {
                    moveTo(sx(9.5f), sy(8.5f))
                    lineTo(sx(15.5f), sy(12f))
                    lineTo(sx(9.5f), sy(15.5f))
                    close()
                }
                drawPath(tri, tint, style = stroke)
            }

            AuroraIconKind.SquareTerminal -> {
                drawRoundRect(tint, Offset(sx(3f), sy(3f)), Size(sx(18f), sy(18f)), CornerRadius(sx(2f)), style = stroke)
                val prompt = Path().apply {
                    moveTo(sx(7f), sy(9f))
                    lineTo(sx(9.5f), sy(11.5f))
                    lineTo(sx(7f), sy(14f))
                }
                drawPath(prompt, tint, style = stroke)
                drawLine(tint, Offset(sx(11.5f), sy(14f)), Offset(sx(16f), sy(14f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
            }

            AuroraIconKind.PanelsTopLeft -> {
                drawRoundRect(tint, Offset(sx(3f), sy(3f)), Size(sx(18f), sy(18f)), CornerRadius(sx(2f)), style = stroke)
                drawLine(tint, Offset(sx(3f), sy(9f)), Offset(sx(21f), sy(9f)), strokeWidth = stroke.width)
                drawLine(tint, Offset(sx(9f), sy(9f)), Offset(sx(9f), sy(21f)), strokeWidth = stroke.width)
            }

            AuroraIconKind.QuestionCircle -> {
                drawCircle(tint, radius = sx(9.5f), center = Offset(sx(12f), sy(12f)), style = stroke)
                val q = Path().apply {
                    moveTo(sx(9.5f), sy(9.2f))
                    cubicTo(sx(9.5f), sy(6.8f), sx(14.8f), sy(6.8f), sx(14.8f), sy(9.6f))
                    cubicTo(sx(14.8f), sy(11.4f), sx(12f), sy(11.8f), sx(12f), sy(13.5f))
                }
                drawPath(q, tint, style = stroke)
                drawCircle(tint, radius = sx(1.1f), center = Offset(sx(12f), sy(17f)))
            }

            AuroraIconKind.MessageSquare -> {
                val msg = Path().apply {
                    moveTo(sx(4f), sy(4f))
                    lineTo(sx(20f), sy(4f))
                    lineTo(sx(20f), sy(16.5f))
                    lineTo(sx(8f), sy(16.5f))
                    lineTo(sx(4f), sy(20.5f))
                    close()
                }
                drawPath(msg, tint, style = stroke)
            }

            AuroraIconKind.Info -> {
                drawCircle(tint, radius = sx(9.5f), center = Offset(sx(12f), sy(12f)), style = stroke)
                drawLine(tint, Offset(sx(12f), sy(16f)), Offset(sx(12f), sy(11.5f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
                drawCircle(tint, radius = sx(1.1f), center = Offset(sx(12f), sy(8f)))
            }

            AuroraIconKind.Lock -> {
                drawRoundRect(tint, Offset(sx(3f), sy(10f)), Size(sx(18f), sy(12f)), CornerRadius(sx(2f)), style = stroke)
                drawArc(tint, 180f, 180f, false, Offset(sx(7f), sy(2f)), Size(sx(10f), sy(10f)), style = stroke)
                for (x in listOf(7f, 17f)) drawLine(tint, Offset(sx(x), sy(7f)), Offset(sx(x), sy(10f)), strokeWidth = stroke.width)
            }

            AuroraIconKind.RotateCcw -> {
                drawArc(tint, -145f, 295f, false, Offset(sx(3f), sy(3f)), Size(sx(18f), sy(18f)), style = stroke)
                val arr = Path().apply {
                    moveTo(sx(3f), sy(3.5f))
                    lineTo(sx(3f), sy(8.5f))
                    lineTo(sx(8f), sy(8.5f))
                }
                drawPath(arr, tint, style = stroke)
            }

            AuroraIconKind.Power -> {
                drawLine(tint, Offset(sx(12f), sy(2.5f)), Offset(sx(12f), sy(12f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
                drawArc(tint, -50f, 280f, false, Offset(sx(3.5f), sy(4f)), Size(sx(17f), sy(17f)), style = stroke)
            }

            AuroraIconKind.Mail -> {
                drawRoundRect(tint, Offset(sx(2.5f), sy(4.5f)), Size(sx(19f), sy(15f)), CornerRadius(sx(2f)), style = stroke)
                val flap = Path().apply {
                    moveTo(sx(3f), sy(6.5f))
                    lineTo(sx(12f), sy(12.5f))
                    lineTo(sx(21f), sy(6.5f))
                }
                drawPath(flap, tint, style = stroke)
            }

            AuroraIconKind.GitHub -> scale(w / 16f, h / 16f, pivot = Offset.Zero) {
                drawPath(gitHubPath, tint)
            }

            AuroraIconKind.Check -> {
                val p = Path().apply {
                    moveTo(sx(4.5f), sy(12.5f))
                    lineTo(sx(9.5f), sy(17.5f))
                    lineTo(sx(19.5f), sy(6.5f))
                }
                drawPath(p, tint, style = Stroke(width = sx(2.5f), cap = StrokeCap.Round, join = StrokeJoin.Round))
            }

            AuroraIconKind.Plus -> {
                drawLine(tint, Offset(sx(12f), sy(5f)), Offset(sx(12f), sy(19f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
                drawLine(tint, Offset(sx(5f), sy(12f)), Offset(sx(19f), sy(12f)), strokeWidth = stroke.width, cap = StrokeCap.Round)
            }
        }
    }
}

/**
 * Tailscale 3x3 nine-dot mark matching `desktop/Assets/tailscale-dot.svg`.
 */
@Composable
fun TailscaleDotMark(
    modifier: Modifier = Modifier,
    size: Dp = 20.dp,
) {
    Canvas(modifier = modifier.size(size)) {
        val r = this.size.minDimension * 0.115f
        val coords = listOf(0.2f, 0.5f, 0.8f)
        for (row in 0..2) {
            for (col in 0..2) {
                val active = row == 1 || (row == 2 && col == 1)
                drawCircle(
                    color = if (active) AuroraColors.TailscaleDot else AuroraColors.TailscaleDotMuted,
                    radius = r,
                    center = Offset(this.size.width * coords[col], this.size.height * coords[row]),
                )
            }
        }
    }
}
