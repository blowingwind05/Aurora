// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.scrollBy
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.grid.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.TextAutoSize
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalWindowInfo
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import kotlin.math.roundToInt

private val capShape = RoundedCornerShape(7.dp)
private val capHeight = 44.dp
private val gap = 6.dp

private fun LazyGridState.at(point: Offset, pad: Int) = layoutInfo.visibleItemsInfo.firstOrNull {
    val x = point.x - pad - it.offset.x
    val y = point.y - it.offset.y
    x >= 0 && x < it.size.width && y >= 0 && y < it.size.height
}

@Composable
internal fun ShortcutGrid(
    layout: ShortcutDraft, grid: LazyGridState, editing: Boolean, moving: Int?,
    onManage: () -> Unit, onTap: (Int) -> Unit, onDragChange: (Boolean) -> Unit, onDrop: (ShortcutDraft) -> Unit,
) {
    val scrollable = layout.slots.size > 15
    val showBin = editing && moving == null
    val focused = LocalWindowInfo.current.isWindowFocused
    var drag by remember { mutableStateOf<ShortcutDrag?>(null) }
    val updateDrag by rememberUpdatedState(onDragChange)
    val applyDrop by rememberUpdatedState(onDrop)

    BoxWithConstraints(Modifier.fillMaxWidth().padding(top = 8.dp)) {
        val compact = maxWidth <= 720.dp
        val margin = if (maxWidth <= 640.dp) 6.dp else 10.dp
        val viewport = if (scrollable) 124.dp else 95.dp
        val bottom = if (scrollable) 0.dp else 8.dp
        val binWidth = maxOf(276.dp, maxWidth * .39f).coerceAtMost((maxWidth - 20.dp).coerceAtLeast(0.dp))
        val density = LocalDensity.current
        val area = with(density) {
            ShortcutGeometry(
                constraints.maxWidth.toFloat(), viewport.roundToPx().toFloat(), capHeight.roundToPx().toFloat(),
                (viewport.roundToPx() + bottom.roundToPx()).toFloat(), 40.dp.roundToPx().toFloat(),
                binWidth.roundToPx().toFloat(), margin.roundToPx().toFloat(), density.density,
            )
        }
        val pad = area.padding.toInt()
        val lifted = drag
        val slots = if (lifted == null) layout.slots else layout.swap(lifted.from, lifted.to).slots

        // Capture before the scrollable child only after a drag wins. A quick
        // vertical swipe stays with LazyVerticalGrid and its normal fling.
        val gestures = if (!showBin || !focused) Modifier else Modifier.pointerInput(layout, area, grid) {
            awaitEachGesture {
                val down = awaitFirstDown(requireUnconsumed = false, pass = PointerEventPass.Initial)
                val source = grid.at(down.position, pad) ?: return@awaitEachGesture
                val from = source.index - 1
                if (from !in layout.slots.indices) return@awaitEachGesture
                val grabX = down.position.x - pad - source.offset.x
                val grabY = down.position.y - source.offset.y
                var active = false
                try {
                    while (true) {
                        val event = awaitPointerEvent(PointerEventPass.Initial)
                        val pointer = event.changes.firstOrNull { it.id == down.id } ?: break
                        if (event.changes.any { it.id != down.id && it.pressed }) {
                            event.changes.forEach { it.consume() }
                            break
                        }
                        // Compose dispatches a consumed synthetic up on ACTION_CANCEL.
                        // Never treat that as a drop, even if the bin was armed.
                        if (pointer.isConsumed) break
                        val point = pointer.position
                        if (!active) {
                            if (!pointer.pressed) break
                            val delta = point - down.position
                            when (shortcutGesture(delta.x, delta.y, pointer.uptimeMillis - down.uptimeMillis,
                                scrollable, area.density)) {
                                ShortcutGesture.Tap -> continue
                                ShortcutGesture.Scroll -> break
                                ShortcutGesture.Drag -> {
                                    active = true
                                    updateDrag(true)
                                }
                            }
                        }
                        pointer.consume()
                        val target = grid.at(point, pad)?.index?.minus(1)?.takeIf { it in layout.slots.indices }
                        val next = area.position(from, target ?: drag?.to, point.x, point.y, grabX, grabY, source.size.width)
                        drag = next
                        if (!pointer.pressed) {
                            applyDrop(next.drop(layout))
                            break
                        }
                    }
                } finally {
                    if (active) {
                        drag = null
                        updateDrag(false)
                    }
                }
            }
        }

        // While holding a lifted key, scroll near either edge to reach distant rows.
        LaunchedEffect(lifted?.from, area) {
            if (!scrollable || lifted == null) return@LaunchedEffect
            val edge = 14f * area.density
            while (true) {
                withFrameNanos { }
                val current = drag ?: break
                val dy = when {
                    !current.inside || current.armed -> 0f
                    current.pointerY < edge -> -1f
                    current.pointerY > area.height - edge -> 1f
                    else -> 0f
                }
                if (dy != 0f) grid.scrollBy(dy * 3f * area.density)
            }
        }
        Column(Modifier.fillMaxWidth()) {
            Box(Modifier.fillMaxWidth().height(viewport).then(gestures)) {
                LazyVerticalGrid(
                    columns = GridCells.Fixed(8), state = grid,
                    modifier = Modifier.fillMaxSize().padding(horizontal = margin),
                    contentPadding = PaddingValues(bottom = if (scrollable) 9.dp else 1.dp),
                    horizontalArrangement = Arrangement.spacedBy(gap),
                    verticalArrangement = Arrangement.spacedBy(gap),
                ) {
                    item(key = -1) {
                        ManageKey(editing, moving == null && lifted == null, compact, onManage)
                    }
                    itemsIndexed(slots, key = { _, slot -> slot.id }) { index, slot ->
                        val hidden = lifted?.from?.let { layout.slots[it].id == slot.id } == true
                        val interaction = remember { MutableInteractionSource() }
                        val pressed by interaction.collectIsPressedAsState()
                        val selectedSlot = moving == index
                        ShortcutCap(
                            slot = slot, compact = compact, editing = editing, selectedSlot = selectedSlot,
                            pressed = pressed && lifted == null,
                            modifier = Modifier.animateItem(fadeInSpec = null, placementSpec = tween(125), fadeOutSpec = null)
                                .graphicsLayer { alpha = if (hidden) 0f else 1f }
                                .semantics { selected = selectedSlot }
                                .clickable(
                                    interactionSource = interaction, indication = null, role = Role.Button,
                                    enabled = focused && lifted == null,
                                ) { onTap(index) },
                        )
                    }
                }
            }
            Spacer(Modifier.height(bottom))
            if (showBin) {
                val armed = lifted?.armed == true
                val tint = if (armed) AuroraColors.DangerText else AuroraColors.Muted
                Row(
                    Modifier.align(Alignment.CenterHorizontally).width(binWidth).height(40.dp)
                        .background(if (armed) AuroraColors.DangerFill else AuroraColors.Paper, RoundedCornerShape(8.dp)),
                    horizontalArrangement = Arrangement.Center, verticalAlignment = Alignment.CenterVertically,
                ) {
                    AuroraIcon(AuroraIconKind.Trash, tint, size = 17.dp)
                    Spacer(Modifier.width(gap))
                    Text(if (armed) "松手移除" else "拖到此处移除", fontSize = 13.sp, color = tint,
                        fontWeight = if (armed) FontWeight.SemiBold else FontWeight.Normal)
                }
                Spacer(Modifier.height(8.dp))
            }
        }
        if (lifted != null) {
            ShortcutCap(
                layout.slots[lifted.from], compact, editing = true, floating = true, armed = lifted.armed,
                modifier = Modifier.offset { IntOffset(lifted.left.roundToInt(), lifted.top.roundToInt()) }
                    .width(with(density) { lifted.width.toDp() }).clearAndSetSemantics { }
                    .shadow(8.dp, capShape, ambientColor = AuroraColors.KeyboardShadow, spotColor = AuroraColors.KeyboardShadow),
            )
        }
    }
}

private fun Modifier.capBase() = height(capHeight).drawBehind {
    drawRoundRect(AuroraColors.KeyOutline, topLeft = Offset(0f, 1.dp.toPx()), cornerRadius = CornerRadius(7.dp.toPx()))
}

@Composable
private fun ManageKey(adding: Boolean, enabled: Boolean, compact: Boolean, onClick: () -> Unit) {
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val ink = if (!enabled) AuroraColors.DisabledText else if (adding) AuroraColors.StrongBlue else AuroraColors.Ink
    val outline = if (adding) Modifier.height(capHeight).drawBehind {
        val line = 1.dp.toPx()
        drawRoundRect(AuroraColors.KeyHint, topLeft = Offset(line / 2, line / 2),
            size = Size(size.width - line, size.height - line), cornerRadius = CornerRadius(7.dp.toPx()),
            style = Stroke(line, pathEffect = PathEffect.dashPathEffect(floatArrayOf(3 * line, 3 * line))))
    } else Modifier.capBase()
    Row(
        Modifier.fillMaxWidth().then(outline)
            .background(when {
                pressed -> AuroraColors.KeyDown
                adding -> AuroraColors.Clear
                else -> AuroraColors.KeyAuxiliary
            }, capShape)
            .clickable(interactionSource = interaction, indication = null, enabled = enabled, role = Role.Button, onClick = onClick),
        horizontalArrangement = Arrangement.Center, verticalAlignment = Alignment.CenterVertically,
    ) {
        AuroraIcon(if (adding) AuroraIconKind.Plus else AuroraIconKind.Pencil, ink, size = 16.dp)
        Spacer(Modifier.width(4.dp))
        Text(if (adding) "添加" else "编辑", color = ink, fontWeight = FontWeight.SemiBold,
            fontSize = if (compact) 12.sp else 13.sp, maxLines = 1)
    }
}

@Composable
private fun ShortcutCap(
    slot: ShortcutSlot, compact: Boolean, editing: Boolean, modifier: Modifier,
    pressed: Boolean = false, selectedSlot: Boolean = false, floating: Boolean = false, armed: Boolean = false,
) {
    val fill = when {
        floating -> AuroraColors.White
        pressed -> AuroraColors.KeyDown
        selectedSlot -> AuroraColors.KeySelected
        else -> AuroraColors.KeySurface
    }
    val stroke = when {
        armed -> AuroraColors.KeyDanger
        selectedSlot -> AuroraColors.Blue
        else -> AuroraColors.KeyOutline
    }
    val named = slot.name.isNotEmpty()
    Column(
        modifier.fillMaxWidth().then(if (editing || pressed) Modifier.height(capHeight) else Modifier.capBase())
            .background(fill, capShape)
            .then(if (editing) Modifier.border(1.dp, stroke, capShape) else Modifier).padding(horizontal = 2.dp),
        verticalArrangement = Arrangement.Center, horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        BasicText(
            slot.title, maxLines = 1, softWrap = false, overflow = TextOverflow.Ellipsis,
            style = TextStyle(
                color = if (selectedSlot) AuroraColors.StrongBlue else AuroraColors.Ink,
                fontWeight = if (named || selectedSlot) FontWeight.SemiBold else FontWeight.Normal,
                lineHeight = 16.sp,
            ),
            autoSize = TextAutoSize.StepBased(minFontSize = 9.sp,
                maxFontSize = if (compact) 12.sp else 13.sp, stepSize = .5.sp),
        )
        if (named) {
            Spacer(Modifier.height(2.dp))
            Text(slot.chord, color = AuroraColors.Muted, fontSize = if (compact) 10.sp else 11.sp,
                lineHeight = 14.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
    }
}
