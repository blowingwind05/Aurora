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
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.rotate
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp

enum class AuroraIconKind {
    Monitor,
    Refresh,
    Gear,
    AppsDiamond,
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

            AuroraIconKind.Refresh -> {
                drawArc(
                    color = tint,
                    startAngle = 195f,
                    sweepAngle = 140f,
                    useCenter = false,
                    topLeft = Offset(sx(3f), sy(3f)),
                    size = Size(sx(18f), sy(18f)),
                    style = stroke,
                )
                val topArrow = Path().apply {
                    moveTo(sx(21f), sy(3f))
                    lineTo(sx(21f), sy(8f))
                    lineTo(sx(16f), sy(8f))
                }
                drawPath(topArrow, tint, style = stroke)
                drawArc(
                    color = tint,
                    startAngle = 15f,
                    sweepAngle = 140f,
                    useCenter = false,
                    topLeft = Offset(sx(3f), sy(3f)),
                    size = Size(sx(18f), sy(18f)),
                    style = stroke,
                )
                val botArrow = Path().apply {
                    moveTo(sx(8f), sy(16f))
                    lineTo(sx(3f), sy(16f))
                    lineTo(sx(3f), sy(21f))
                }
                drawPath(botArrow, tint, style = stroke)
            }

            AuroraIconKind.Gear -> {
                drawCircle(tint, radius = sx(3f), center = Offset(sx(12f), sy(12f)), style = stroke)
                drawCircle(tint, radius = sx(7.6f), center = Offset(sx(12f), sy(12f)), style = Stroke(width = sx(1.8f)))
                for (deg in 0 until 360 step 45) {
                    rotate(deg.toFloat(), Offset(sx(12f), sy(12f))) {
                        drawLine(tint, Offset(sx(12f), sy(2.2f)), Offset(sx(12f), sy(4.2f)), strokeWidth = sx(2.2f), cap = StrokeCap.Round)
                    }
                }
            }

            AuroraIconKind.AppsDiamond -> {
                // Fluent Apps 24 Regular: 3 rounded squares + rotated diamond at top-right
                val cellStroke = Stroke(width = sx(1.7f), join = StrokeJoin.Round)
                drawRoundRect(tint, Offset(sx(3.5f), sy(3.8f)), Size(sx(7.2f), sy(7.2f)), CornerRadius(sx(1.6f)), style = cellStroke)
                drawRoundRect(tint, Offset(sx(3.5f), sy(12.8f)), Size(sx(7.2f), sy(7.2f)), CornerRadius(sx(1.6f)), style = cellStroke)
                drawRoundRect(tint, Offset(sx(12.5f), sy(12.8f)), Size(sx(7.2f), sy(7.2f)), CornerRadius(sx(1.6f)), style = cellStroke)
                rotate(45f, Offset(sx(16.9f), sy(7.1f))) {
                    drawRoundRect(tint, Offset(sx(13.6f), sy(3.8f)), Size(sx(6.6f), sy(6.6f)), CornerRadius(sx(1.4f)), style = cellStroke)
                }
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

            AuroraIconKind.FolderSync -> {
                val folder = Path().apply {
                    moveTo(sx(9f), sy(19f))
                    lineTo(sx(3.5f), sy(19f))
                    lineTo(sx(3.5f), sy(5f))
                    lineTo(sx(9f), sy(5f))
                    lineTo(sx(11f), sy(7.5f))
                    lineTo(sx(20f), sy(7.5f))
                    lineTo(sx(20f), sy(10f))
                }
                drawPath(folder, tint, style = stroke)
                drawArc(tint, 200f, 135f, false, Offset(sx(12f), sy(11.5f)), Size(sx(9f), sy(9f)), style = stroke)
                drawArc(tint, 20f, 135f, false, Offset(sx(12f), sy(11.5f)), Size(sx(9f), sy(9f)), style = stroke)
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

            AuroraIconKind.GitHub -> {
                drawCircle(tint, radius = sx(9.2f), center = Offset(sx(12f), sy(12f)), style = stroke)
                val cat = Path().apply {
                    moveTo(sx(8.5f), sy(15.5f))
                    cubicTo(sx(8.5f), sy(12f), sx(15.5f), sy(12f), sx(15.5f), sy(15.5f))
                    moveTo(sx(9f), sy(9.2f))
                    lineTo(sx(10.5f), sy(10.5f))
                    moveTo(sx(15f), sy(9.2f))
                    lineTo(sx(13.5f), sy(10.5f))
                }
                drawPath(cat, tint, style = stroke)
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
        val dark = Color(0xFF141414)
        for (row in 0..2) {
            for (col in 0..2) {
                val active = row == 1 || (row == 2 && col == 1)
                drawCircle(
                    color = if (active) dark else dark.copy(alpha = 0.22f),
                    radius = r,
                    center = Offset(this.size.width * coords[col], this.size.height * coords[row]),
                )
            }
        }
    }
}
