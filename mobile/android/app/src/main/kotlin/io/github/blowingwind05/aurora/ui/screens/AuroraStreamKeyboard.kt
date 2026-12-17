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
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import androidx.compose.foundation.focusable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.input.key.*
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.input.ImeAction
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.ExtendedKeyboardLayout
import io.github.blowingwind05.aurora.model.ExtendedKeySpec

private val commonKeys = listOf(
    listOf(
        ExtendedKeySpec("Esc", 27), ExtendedKeySpec("Tab", 9),
        ExtendedKeySpec("Ctrl", 17, sticky = true, modBit = 2),
        ExtendedKeySpec("Alt", 18, sticky = true, modBit = 4),
        ExtendedKeySpec("Shift", 16, sticky = true, modBit = 1),
        ExtendedKeySpec("Win", 91, sticky = true, modBit = 8),
        ExtendedKeySpec("Del", 46), ExtendedKeySpec("←", 37), ExtendedKeySpec("↑", 38),
        ExtendedKeySpec("↓", 40), ExtendedKeySpec("→", 39),
    ),
    listOf(
        ExtendedKeySpec("复制", 67, 2), ExtendedKeySpec("粘贴", 86, 2), ExtendedKeySpec("撤销", 90, 2),
        ExtendedKeySpec("切换窗口", 9, 4, weight = 1.25f), ExtendedKeySpec("显示桌面", 68, 8, weight = 1.25f),
        ExtendedKeySpec("Ctrl+Alt+Del", 46, 6, weight = 1.5f),
    ),
)
private val functionKeys = listOf(
    (1..12).map { ExtendedKeySpec("F$it", 111 + it) },
    listOf(ExtendedKeySpec("Home", 36), ExtendedKeySpec("End", 35), ExtendedKeySpec("PgUp", 33),
        ExtendedKeySpec("PgDn", 34), ExtendedKeySpec("截屏", 44), ExtendedKeySpec("Enter", 13)),
)

@Composable
internal fun StreamKeyboard(
    modifier: Modifier,
    layouts: Map<String, ExtendedKeyboardLayout>,
    session: ActiveStreamSession,
    onLayout: (String) -> Unit,
    onModifier: (Int) -> Unit,
    onKey: (Int, Int, Boolean) -> Unit,
    onCtrlAltDel: () -> Unit,
    onSendText: (String) -> Unit,
    onCollapse: () -> Unit,
) {
    var tab by rememberSaveable { mutableStateOf("common") }
    val focus = remember { FocusRequester() }
    LaunchedEffect(Unit) { focus.requestFocus() }
    val shape = RoundedCornerShape(12.dp)
    BoxWithConstraints(modifier.fillMaxWidth().padding(8.dp)) {
        val maxDock = (maxHeight - 60.dp).coerceAtLeast(50.dp)
        Column(
            Modifier.fillMaxWidth().heightIn(max = maxDock)
                .shadow(8.dp, shape).background(AuroraColors.Paper.copy(alpha = .96f))
                .border(1.dp, AuroraColors.InputBorder, shape)
                .onPreviewKeyEvent {
                    if (it.key != Key.Escape) false else {
                        if (it.type == KeyEventType.KeyUp) onCollapse()
                        true
                    }
                }.focusRequester(focus).focusable().padding(horizontal = 8.dp, vertical = 5.dp),
            verticalArrangement = Arrangement.spacedBy(4.dp),
        ) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Row(Modifier.weight(1f).horizontalScroll(rememberScrollState()),
                    horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    val tabs = listOf("common" to "常用键", "function" to "功能 / 方向",
                        "ime" to "系统输入法", "layouts" to "完整键盘")
                    for ((id, title) in tabs) {
                        KeyboardTab(title, tab == id, id == "ime") { tab = id }
                    }
                }
                Box(Modifier.size(44.dp, 36.dp).semantics { contentDescription = "收起扩展键盘" }
                    .clickable(role = Role.Button, onClick = onCollapse), contentAlignment = Alignment.Center) {
                    AuroraIcon(AuroraIconKind.Close, AuroraColors.Muted, size = 15.dp)
                }
            }
            key(tab) {
                Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                    if (tab == "ime") {
                        StreamTextEntry(true, onSendText)
                    } else {
                        if (tab == "layouts") {
                            Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                                layouts.forEach { (id, layout) ->
                                    KeyboardTab(layout.title, session.activeKeyboardKey == id) { onLayout(id) }
                                }
                            }
                        }
                        val rows = when (tab) {
                            "common" -> commonKeys
                            "function" -> functionKeys
                            else -> layouts[session.activeKeyboardKey]?.rows ?: layouts.values.firstOrNull()?.rows.orEmpty()
                        }
                        rows.forEachIndexed { index, keys ->
                            KeyRow(keys, session.stickyModifiers, tab == "common" && index == 1) { spec ->
                                when {
                                    spec.sticky && spec.modBit != 0 -> onModifier(spec.modBit)
                                    !spec.text.isNullOrEmpty() -> onSendText(spec.text)
                                    spec.vk == 46 && spec.mod == 6 -> onCtrlAltDel()
                                    spec.vk != 0 -> {
                                        onKey(spec.vk, spec.mod, true)
                                        onKey(spec.vk, spec.mod, false)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun KeyboardTab(title: String, active: Boolean, ime: Boolean = false, click: () -> Unit) {
    val tint = if (active) AuroraColors.Blue else AuroraColors.Muted
    Row(Modifier.heightIn(min = 36.dp).clip(RoundedCornerShape(6.dp))
        .background(if (active) Color.White else AuroraColors.Frame).semantics { selected = active }
        .clickable(role = Role.Tab, onClick = click).padding(horizontal = 8.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
        if (ime) AuroraIcon(AuroraIconKind.Keyboard, tint, size = 14.dp)
        Text(title, fontSize = 12.sp, color = tint, fontWeight = if (active) FontWeight.SemiBold else FontWeight.Normal)
    }
}

@Composable
private fun KeyRow(keys: List<ExtendedKeySpec>, sticky: Int, combos: Boolean, press: (ExtendedKeySpec) -> Unit) {
    if (keys.isEmpty()) return
    BoxWithConstraints(Modifier.fillMaxWidth()) {
        val total = keys.sumOf { it.weight.toDouble() }.toFloat().coerceAtLeast(1f)
        val unit = ((maxWidth - 4.dp * (keys.size - 1)) / total).coerceAtLeast(if (combos) 74.dp else 44.dp)
        Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
            keys.forEach { spec ->
                val active = spec.sticky && sticky and spec.modBit != 0
                val shape = RoundedCornerShape(7.dp)
                Box(
                    Modifier.size(unit * spec.weight, 42.dp).clip(shape)
                        .background(when {
                            active -> AuroraColors.Blue
                            combos -> Color(0xFFF2F6FC)
                            else -> Color.White
                        }).border(1.dp, if (combos) Color(0xFFC8DDFB) else AuroraColors.Line, shape)
                        .semantics { if (spec.sticky) selected = active }
                        .clickable(role = Role.Button) { press(spec) },
                    contentAlignment = Alignment.Center,
                ) {
                    Text(spec.label, fontSize = 11.5.sp, fontWeight = FontWeight.SemiBold, maxLines = 1,
                        color = if (active) Color.White else if (combos) AuroraColors.StrongBlue else AuroraColors.Ink)
                }
            }
        }
    }
}

@Composable
internal fun StreamClipboard(pull: () -> Unit, push: () -> Unit, send: (String) -> Unit) {
    Column {
        listOf("拉取电脑剪贴板" to pull, "粘贴手机剪贴板" to push).forEach { (label, action) ->
            Row(Modifier.fillMaxWidth().heightIn(min = 48.dp).clickable(role = Role.Button, onClick = action),
                verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                AuroraIcon(AuroraIconKind.Copy, AuroraColors.Muted, size = 17.dp)
                Text(label, color = AuroraColors.Ink, fontSize = 13.sp)
            }
        }
    }
    StreamTextEntry(false, send)
}

@Composable
private fun StreamTextEntry(ime: Boolean, send: (String) -> Unit) {
    var text by remember { mutableStateOf("") }
    fun submit() {
        if (text.isNotEmpty()) {
            send(text)
            text = ""
        }
    }
    val focus = remember { FocusRequester() }
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        BasicTextField(
            value = text, onValueChange = { text = it },
            modifier = Modifier.weight(1f).focusRequester(focus).semantics { contentDescription = "发送文字到电脑" }
                .background(Color.White, RoundedCornerShape(7.dp)).border(1.dp, AuroraColors.Line, RoundedCornerShape(7.dp))
                .heightIn(min = 44.dp).padding(10.dp),
            textStyle = TextStyle(color = AuroraColors.Ink, fontSize = 14.sp),
            singleLine = ime, maxLines = if (ime) 1 else 5,
            keyboardOptions = KeyboardOptions(imeAction = if (ime) ImeAction.Send else ImeAction.Default),
            keyboardActions = KeyboardActions(onSend = { submit() }),
            decorationBox = { field ->
                if (text.isEmpty()) Text("输入文字", color = AuroraColors.Muted, fontSize = 14.sp)
                field()
            },
        )
        Box(Modifier.heightIn(min = 44.dp).clip(RoundedCornerShape(8.dp)).alpha(if (text.isEmpty()) .45f else 1f)
            .background(AuroraColors.PrimarySolid).clickable(text.isNotEmpty(), role = Role.Button, onClick = ::submit)
            .padding(horizontal = 14.dp), contentAlignment = Alignment.Center) {
            Text("发送", color = Color.White, fontSize = 13.sp)
        }
    }
    LaunchedEffect(ime) { if (ime) focus.requestFocus() }
}
