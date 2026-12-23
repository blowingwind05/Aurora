// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import kotlin.math.abs
import kotlin.math.hypot

internal enum class ShortcutGesture { Tap, Scroll, Drag }

internal fun shortcutGesture(dx: Float, dy: Float, elapsedMs: Long, scrollable: Boolean, density: Float) = when {
    hypot(dx, dy) < 7f * density -> ShortcutGesture.Tap
    scrollable && elapsedMs < 180L && abs(dy) > abs(dx) -> ShortcutGesture.Scroll
    else -> ShortcutGesture.Drag
}

// All coordinates are local to the grid viewport, in physical pixels.
internal data class ShortcutDrag(
    val from: Int, val to: Int, val left: Float, val top: Float, val width: Int,
    val pointerY: Float, val armed: Boolean, val inside: Boolean,
) {
    fun drop(original: ShortcutDraft): ShortcutDraft = when {
        armed -> original.remove(from)
        inside -> original.swap(from, to)
        else -> original
    }
}

internal data class ShortcutGeometry(
    val width: Float, val height: Float, val keyHeight: Float,
    val binTop: Float, val binHeight: Float, val binWidth: Float,
    val padding: Float, val density: Float,
) {
    fun position(
        from: Int, target: Int?, pointerX: Float, pointerY: Float, grabX: Float, grabY: Float, capWidth: Int,
    ): ShortcutDrag {
        val bottom = binTop + binHeight
        val left = (pointerX - grabX).coerceIn(padding, (width - padding - capWidth).coerceAtLeast(padding))
        val maxY = (bottom - keyHeight).coerceAtLeast(0f)
        val y = pointerY - grabY
        val lift = ((maxY - y) * .2f).coerceIn(0f, 6f * density)
        val top = (y - lift).coerceIn(0f, maxY)
        val inside = pointerX in 0f..width && pointerY in 0f..height
        val binLeft = (width - binWidth) / 2
        fun inBin(x: Float) = x in binLeft..(binLeft + binWidth)
        val armed = pointerX in 0f..width && pointerY in 0f..bottom && (
            (pointerY >= binTop && inBin(pointerX)) ||
                (inBin(left + capWidth / 2f) && top + keyHeight >= binTop + keyHeight / 4)
            )
        return ShortcutDrag(from, if (inside && !armed) target ?: from else from,
            left, top, capWidth, pointerY, armed, inside)
    }
}
