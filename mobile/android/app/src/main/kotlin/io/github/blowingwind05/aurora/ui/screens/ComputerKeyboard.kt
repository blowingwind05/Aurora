// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import android.os.SystemClock
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.TextAutoSize
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.semantics.*
import androidx.compose.ui.state.ToggleableState
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.foundation.shape.RoundedCornerShape
import io.github.blowingwind05.aurora.media.*
import io.github.blowingwind05.aurora.model.HostPlatform
import io.github.blowingwind05.aurora.ui.theme.AuroraColors

internal val LocalKeyboardHost = staticCompositionLocalOf { HostPlatform.Windows }

private data class Faces(
    val held: Set<String> = emptySet(), val selected: Set<String> = emptySet(),
    val caps: Boolean = false, val combine: Boolean = false,
) {
    val fn get() = "Fn" in held || "Fn" in selected
    val shift get() = "Shift" in held || "Shift" in selected
}

private val shifted = ("`1234567890-=[]\\;',./").zip("~!@#$%^&*()_+{}|\"<>?").toMap()
private fun Faces.label(code: String, mac: Boolean): String {
    val value = if (mac && fn) fnCode(code) else code
    if (mac && value == "Backspace") return "Delete"
    if (value.length != 1) return value
    val ch = value.single()
    if (ch in 'A'..'Z') return if (caps xor shift) value else value.lowercase()
    return if (shift) shifted[ch]?.toString() ?: value else value
}

// Selection only. In particular, no reference to a stream or a transport is
// passed to this composable. Fn changes the displayed navigation layer.
@Composable
internal fun ComputerKeyboardEditor(
    mac: Boolean, selected: Set<String>, onToggle: (String) -> Unit, onClear: () -> Unit,
) {
    var fn by remember(mac) { mutableStateOf(false) }
    val host = if (mac) HostPlatform.Mac else LocalKeyboardHost.current
    ComputerLayout(host, Faces(selected = if (fn) selected + "Fn" else selected), editing = true,
        down = { code ->
            when (code) {
                "清空" -> { fn = false; onClear() }
                "Fn" -> fn = !fn
                else -> onToggle(if (mac && fn) fnCode(code) else code)
            }
        }, up = { _, _ -> })
}

@Composable
internal fun ComputerKeyboard(
    host: HostPlatform, enabled: Boolean, send: (DockKey) -> Boolean, release: () -> Unit,
) {
    val latestSend by rememberUpdatedState(send)
    val latestRelease by rememberUpdatedState(release)
    val input = remember(host, enabled) {
        ComputerKeyState(host == HostPlatform.Mac, { latestSend(it) }, { latestRelease() })
    }
    var faces by remember(input) { mutableStateOf(Faces()) }
    fun refresh() { faces = Faces(input.held, input.selected, input.caps, input.combining) }
    DisposableEffect(input) { onDispose { input.reset() } }
    key(input) {
        ComputerLayout(host, faces, editing = false, enabled = enabled,
            down = { code ->
                if (code == "组合") input.switchCombine() else input.down(code, SystemClock.uptimeMillis())
                refresh()
            },
            up = { code, cancelled ->
                if (code != "组合") input.up(code, SystemClock.uptimeMillis(), cancelled)
                refresh()
            })
    }
}

@Composable
private fun ComputerLayout(
    host: HostPlatform, faces: Faces, editing: Boolean, enabled: Boolean = true,
    down: (String) -> Unit, up: (String, Boolean) -> Unit,
) {
    val mac = host == HostPlatform.Mac
    val screenHeight = LocalConfiguration.current.screenHeightDp
    BoxWithConstraints(Modifier.fillMaxWidth()) {
        val narrow = maxWidth <= 640.dp
        val edge = if (narrow) 6.dp else 10.dp
        val gap = if (screenHeight <= 330) 3.dp else (maxWidth * .0065f).coerceIn(3.dp, 6.dp)
        val rowHeight = when {
            screenHeight <= 345 -> 28.dp
            screenHeight >= 450 -> 40.dp
            else -> 32.dp
        }.coerceAtMost(((maxHeight - 38.dp) / 6).coerceAtLeast(14.dp))
        val auxWidth = if (mac) 0.dp else (maxWidth - edge * 2 - gap - 4.dp) / 15
        val mainWidth = maxWidth - edge * 2 - if (mac) 0.dp else auxWidth + gap + 4.dp
        val unit = (mainWidth - gap * 13) / 14
        val rows = remember(host) {
            val extras = if (mac) emptyList() else listOf("PrtSc", "ScrLk", "Pause")
            listOf(
                listOf("Esc") + (1..12).map { "F$it" } + extras,
                "`1234567890-=".map(Char::toString) + "Backspace",
                listOf("Tab") + "QWERTYUIOP[]\\".map(Char::toString),
                listOf("Caps") + "ASDFGHJKL;'".map(Char::toString) + if (mac) "Return" else "Enter",
                listOf("Shift") + "ZXCVBNM,./".map(Char::toString),
                when (host) {
                    HostPlatform.Mac -> listOf("Fn", "Ctrl", "Opt", "Cmd", "Space")
                    HostPlatform.Windows -> listOf("Ctrl", "Win", "Alt", "Space")
                    HostPlatform.Other -> listOf("Ctrl", "Meta", "Alt", "Space")
                },
            )
        }
        val auxiliary = listOf("Ins", "Del", "Home", "End", "PgUp", "PgDn")
        @Composable fun cap(code: String, modifier: Modifier, small: Boolean = false) {
            val effective = if (mac && faces.fn) fnCode(code) else code
            val selected = when (code) {
                "组合" -> faces.combine
                "Caps" -> faces.caps || code in faces.selected
                else -> effective in faces.selected
            }
            val special = code.length > 1 && code != "Space" || code in listOf("↑", "↓", "←", "→")
            val font = when {
                small -> if (maxWidth <= 640.dp) 10 else 12
                special -> if (maxWidth <= 510.dp) 10 else if (narrow) 11 else 13
                else -> 14
            }
            KeyboardCap(modifier, code, faces.label(code, mac), selected, code in faces.held, special, font,
                editing, enabled, down, up)
        }
        Column(Modifier.fillMaxWidth().padding(horizontal = edge, vertical = if (narrow) 6.dp else 8.dp),
            verticalArrangement = Arrangement.spacedBy(4.dp)) {
            rows.forEachIndexed { row, codes ->
                Row(Modifier.fillMaxWidth().height(rowHeight)) {
                    val spacing = if (row == 0) (mainWidth * .005f).coerceIn(2.dp, 5.dp) else gap
                    Row(Modifier.weight(1f), horizontalArrangement = Arrangement.spacedBy(spacing)) {
                        for (code in codes) key(code) {
                            val size = when {
                                row == 0 && code in listOf("PrtSc", "ScrLk", "Pause") -> Modifier.weight(1.15f)
                                code == "Tab" -> Modifier.weight(1.4f)
                                code == "Backspace" -> Modifier.width(maxOf(if (narrow) 56.dp else 73.dp,
                                    unit * if (mac) 1.7f else 2.25f))
                                code == "Caps" || code == "Enter" || code == "Return" -> Modifier.weight(1.55f)
                                code == "Shift" -> Modifier.width(unit * 2 + gap)
                                code == "Space" -> Modifier.weight(5f)
                                else -> Modifier.weight(1f)
                            }
                            cap(code, size, row == 0)
                        }
                        if (row == 4) {
                            Spacer(Modifier.width(unit))
                            cap("↑", Modifier.width(unit))
                            Spacer(Modifier.width(unit))
                        }
                        if (row == 5) {
                            cap(if (editing) "清空" else "组合", Modifier.weight(1f))
                            for (code in listOf("←", "↓", "→")) cap(code, Modifier.width(unit))
                        }
                    }
                    if (!mac) {
                        Spacer(Modifier.width(gap + 4.dp))
                        cap(auxiliary[row], Modifier.width(auxWidth), true)
                    }
                }
            }
        }
    }
}

@Composable
private fun KeyboardCap(
    modifier: Modifier, code: String, label: String, selected: Boolean, held: Boolean, auxiliary: Boolean,
    font: Int, editing: Boolean, enabled: Boolean, down: (String) -> Unit, up: (String, Boolean) -> Unit,
) {
    val shape = RoundedCornerShape(7.dp)
    val latestDown by rememberUpdatedState(down)
    val latestUp by rememberUpdatedState(up)
    val control = code == "组合" || code == "清空"
    val touch = when {
        !enabled -> Modifier.semantics { disabled() }
        editing || control -> Modifier.clickable { down(code) }
        else -> Modifier.pointerInput(code) {
            // Each key owns its own pointer. Changing a Shift/Fn label must not
            // cancel another finger's press or change its eventual key-up.
            awaitEachGesture {
                val first = awaitFirstDown(requireUnconsumed = false)
                first.consume()
                var cancelled = true
                try {
                    latestDown(code)
                    while (true) {
                        val change = awaitPointerEvent().changes.firstOrNull { it.id == first.id } ?: break
                        if (!change.pressed) {
                            cancelled = change.isConsumed
                            change.consume()
                            break
                        }
                        change.consume()
                    }
                } finally {
                    latestUp(code, cancelled)
                }
            }
        }.semantics {
            onClick {
                down(code)
                up(code, false)
                true
            }
        }
    }
    val fill = when {
        held -> AuroraColors.KeyDown
        selected -> AuroraColors.KeySelected
        auxiliary -> AuroraColors.KeyAuxiliary
        else -> AuroraColors.KeySurface
    }
    Box(modifier.fillMaxHeight().semantics {
        contentDescription = label
        if (code == "组合") {
            role = Role.Switch
            toggleableState = ToggleableState(selected)
        } else {
            role = Role.Button
            this.selected = selected || held
        }
    }.then(touch), contentAlignment = Alignment.Center) {
        if (!held && !selected) Box(Modifier.matchParentSize().offset(y = 1.dp).background(AuroraColors.KeyOutline, shape))
        Box(Modifier.matchParentSize().background(fill, shape)
            .then(if (selected && !held) Modifier.border(1.dp, AuroraColors.Blue, shape) else Modifier))
        BasicText(label, Modifier.padding(horizontal = 1.dp), maxLines = 1, softWrap = false,
            style = TextStyle(color = if (selected && !held) AuroraColors.StrongBlue else AuroraColors.Ink,
                fontWeight = if (selected || auxiliary) FontWeight.Medium else FontWeight.Normal),
            autoSize = TextAutoSize.StepBased(minFontSize = 7.sp, maxFontSize = font.sp, stepSize = .5.sp))
    }
}
