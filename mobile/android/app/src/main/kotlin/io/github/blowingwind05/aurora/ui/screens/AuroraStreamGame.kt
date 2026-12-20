// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.IntOffset
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.VkPlanPreset
import kotlin.math.roundToInt

private val glass = AuroraColors.GameGlass
private val outline = AuroraColors.GameOutline

@Composable
private fun GameButton(
    label: String, modifier: Modifier, primary: Boolean = false, shape: Shape = CircleShape,
    editing: Boolean = false, change: (Boolean) -> Unit,
) {
    var pressed by remember { mutableStateOf(false) }
    val latest by rememberUpdatedState(change)
    val input = if (editing) Modifier else Modifier
        .semantics {
            role = Role.Button
            onClick {
                latest(true)
                latest(false)
                true
            }
        }
        .pointerInput(label) {
            awaitEachGesture {
                val down = awaitFirstDown()
                down.consume()
                pressed = true
                try {
                    latest(true)
                    do {
                        val pointer = awaitPointerEvent().changes.firstOrNull { it.id == down.id } ?: break
                        pointer.consume()
                    } while (pointer.pressed)
                } finally {
                    pressed = false
                    latest(false)
                }
            }
        }
    val fill = when {
        pressed -> AuroraColors.GamePressed
        primary -> AuroraColors.GamePrimary
        else -> glass
    }
    Box(modifier.clip(shape).background(fill)
        .border(1.5.dp, if (primary) AuroraColors.GamePrimaryOutline else outline, shape).then(input),
        contentAlignment = Alignment.Center) {
        Text(label, fontSize = 11.sp, color = AuroraColors.White, maxLines = 1, fontWeight = FontWeight.Bold)
    }
}

@Composable
private fun Stick(
    label: String, modifier: Modifier, wasd: Boolean = false, editing: Boolean = false,
    mask: Int = 0, onVector: (Offset) -> Unit,
) {
    var knob by remember { mutableStateOf(Offset.Zero) }
    val latest by rememberUpdatedState(onVector)
    val input = if (editing) Modifier else Modifier.pointerInput(label) {
        awaitEachGesture {
            val down = awaitFirstDown()
            val center = Offset(size.width / 2f, size.height / 2f)
            val radius = center.x.coerceAtLeast(1f)
            var pointer = down
            try {
                while (pointer.pressed) {
                    pointer.consume()
                    val raw = (pointer.position - center) / radius
                    val vector = raw / maxOf(1f, raw.getDistance())
                    knob = vector * (radius * .6f)
                    latest(if (wasd) raw else vector)
                    pointer = awaitPointerEvent().changes.firstOrNull { it.id == down.id } ?: break
                }
            } finally {
                knob = Offset.Zero
                latest(Offset.Zero)
            }
        }
    }
    Box(modifier.clip(CircleShape).background(glass).border(1.5.dp, outline, CircleShape)
        .clearAndSetSemantics { contentDescription = label }.then(input), contentAlignment = Alignment.Center) {
        if (wasd) {
            for ((key, align) in listOf("W" to Alignment.TopCenter, "A" to Alignment.CenterStart,
                "S" to Alignment.BottomCenter, "D" to Alignment.CenterEnd)) {
                val bit = when (key) {
                    "W" -> AuroraNative.VK_WHEEL_W
                    "A" -> AuroraNative.VK_WHEEL_A
                    "S" -> AuroraNative.VK_WHEEL_S
                    else -> AuroraNative.VK_WHEEL_D
                }
                val lit = mask and bit != 0
                Text(key, Modifier.align(align).padding(horizontal = 10.dp, vertical = 6.dp),
                    color = if (lit) AuroraColors.StreamHighlight else AuroraColors.White, fontWeight = FontWeight.Bold,
                    fontSize = if (lit) 13.sp else 11.sp)
            }
        }
        Box(Modifier.offset { IntOffset(knob.x.roundToInt(), knob.y.roundToInt()) }
            .fillMaxSize(.36f).background(
                if (mask and AuroraNative.VK_WHEEL_SPRINT != 0) AuroraColors.Blue else AuroraColors.GameWheelThumb, CircleShape))
    }
}

@Composable
internal fun StreamGamepad(
    dualStick: Boolean,
    send: (Int, Int, Int, Int, Int, Int, Int) -> Unit,
) {
    var buttons by remember { mutableIntStateOf(0) }
    var left by remember { mutableStateOf(Offset.Zero) }
    var right by remember { mutableStateOf(Offset.Zero) }
    fun axis(f: Float) = (f * 32767).roundToInt().coerceIn(-32768, 32767)
    fun push() {
        // Trigger bits are local only. The controller protocol has separate analog fields.
        send(buttons and 0xffff, if (buttons and 0x10000 != 0) 255 else 0,
            if (buttons and 0x20000 != 0) 255 else 0, axis(left.x), axis(-left.y), axis(right.x), axis(-right.y))
    }
    fun button(bit: Int, down: Boolean) {
        buttons = if (down) buttons or bit else buttons and bit.inv()
        push()
    }
    BoxWithConstraints(Modifier.fillMaxSize()) {
        val side = if (maxWidth < 500.dp) 12.dp else 32.dp
        val top = if (maxHeight < 290.dp) 8.dp else 36.dp
        val bottom = if (maxHeight < 290.dp) 8.dp else 26.dp
        for (isLeft in listOf(true, false)) {
            val keys = if (isLeft) listOf("L2" to 0x10000, "L1" to 0x100)
                else listOf("R1" to 0x200, "R2" to 0x20000)
            Row(Modifier.align(if (isLeft) Alignment.TopStart else Alignment.TopEnd)
                .padding(start = side, end = side, top = top), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                for ((label, bit) in keys) {
                    GameButton(label, Modifier.size(56.dp, 44.dp), shape = RoundedCornerShape(16.dp)) {
                        button(bit, it)
                    }
                }
            }
        }
        Stick("左摇杆", Modifier.align(Alignment.BottomStart).padding(start = side, bottom = bottom).size(116.dp)) {
            left = it
            push()
        }
        if (dualStick) {
            val diameter = (maxWidth - side * 2 - 264.dp).coerceIn(64.dp, 116.dp)
            Stick("右摇杆", Modifier.align(Alignment.BottomEnd)
                .padding(end = side + 140.dp, bottom = bottom).size(diameter)) {
                right = it
                push()
            }
        }
        Box(Modifier.align(Alignment.BottomEnd).padding(end = side, bottom = bottom).size(124.dp)) {
            GameButton("Y", Modifier.align(Alignment.TopCenter).size(42.dp)) { button(0x8000, it) }
            GameButton("X", Modifier.align(Alignment.CenterStart).size(42.dp)) { button(0x4000, it) }
            GameButton("B", Modifier.align(Alignment.CenterEnd).size(42.dp)) { button(0x2000, it) }
            GameButton("A", Modifier.align(Alignment.BottomCenter).size(42.dp), primary = true) { button(0x1000, it) }
        }
    }
}

@Composable
internal fun StreamGameKeys(
    plan: VkPlanPreset?, session: ActiveStreamSession, onMove: (String, Float, Float) -> Unit,
    onFinish: () -> Unit, onWheel: (Float, Float) -> Unit, onKey: (Int, Int, Boolean) -> Unit,
    onMouse: (Int, Boolean) -> Unit, onScroll: (Int) -> Unit,
) {
    BoxWithConstraints(Modifier.fillMaxSize()) {
        if (plan == null) {
            val side = if (maxWidth < 480.dp) 12.dp else 32.dp
            Stick("WASD 方向轮盘", Modifier.align(Alignment.BottomStart)
                .padding(start = side, bottom = 26.dp).size(116.dp), wasd = true, mask = session.activeWheelMask) {
                onWheel(it.x, it.y)
            }
            Column(Modifier.align(Alignment.BottomEnd).padding(end = side, bottom = 26.dp),
                verticalArrangement = Arrangement.spacedBy(9.dp)) {
                Row(horizontalArrangement = Arrangement.spacedBy(9.dp)) {
                    for ((label, vk) in listOf("Q" to 81, "E" to 69, "R" to 82)) {
                        GameButton(label, Modifier.size(46.dp)) { onKey(vk, 0, it) }
                    }
                }
                Row(horizontalArrangement = Arrangement.spacedBy(9.dp)) {
                    GameButton("Shift", Modifier.size(46.dp)) { onKey(16, 1, it) }
                    GameButton("左键", Modifier.size(46.dp), primary = true) { onMouse(1, it) }
                    GameButton("Space", Modifier.size(46.dp)) { onKey(32, 0, it) }
                }
            }
            return@BoxWithConstraints
        }

        val w = constraints.maxWidth.toFloat().coerceAtLeast(1f)
        val h = constraints.maxHeight.toFloat().coerceAtLeast(1f)
        val editing = session.editingVkLayout
        for (control in plan.controls) {
            key(plan.id, control.id) {
                val diameter = (control.radiusDp * 2).coerceIn(40, 220).dp
                val radius = with(LocalDensity.current) { diameter.toPx() / 2 }
                fun pixel(f: Float, extent: Float) =
                    (f * extent / 100 - radius).coerceIn(0f, maxOf(0f, extent - 2 * radius))
                val x = pixel(control.relX, w)
                val y = pixel(control.relY, h)
                val center by rememberUpdatedState(Offset(x + radius, y + radius))
                val move = if (!editing) Modifier else Modifier.pointerInput(w, h, control.id) {
                    var cursor = Offset.Zero
                    detectDragGestures(onDragStart = { cursor = center }) { change, delta ->
                        change.consume()
                        cursor += delta
                        onMove(control.id, (cursor.x * 100 / w).coerceIn(0f, 100f),
                            (cursor.y * 100 / h).coerceIn(0f, 100f))
                    }
                }
                val modifier = Modifier.offset { IntOffset(x.roundToInt(), y.roundToInt()) }
                    .size(diameter).alpha(session.vkOpacity).then(move)
                if (control.type == "direction_wheel" || control.type == "direction_swipehold") {
                    Stick(control.label, modifier, wasd = true, editing = editing, mask = session.activeWheelMask) {
                        onWheel(it.x, it.y)
                    }
                } else {
                    GameButton(control.label, modifier, editing = editing) { down ->
                        when (control.type) {
                            "mouse_button" -> onMouse(control.mouseButton, down)
                            "scroll_strip", "directional_mouse_scroll" -> if (down) onScroll(120)
                            else -> if (control.vkCode > 0) onKey(control.vkCode, control.modifiers, down)
                        }
                    }
                }
            }
        }
        if (editing) {
            Text("拖动调整按键 · 完成", Modifier.align(Alignment.TopCenter).padding(top = 8.dp)
                .clip(RoundedCornerShape(8.dp)).background(AuroraColors.StreamHudBg)
                .clickable(role = Role.Button, onClick = onFinish).padding(12.dp),
                color = AuroraColors.White, fontSize = 13.sp)
        }
    }
}
