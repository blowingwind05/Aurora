// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import android.content.Context
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.focusable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.input.key.*
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.platform.LocalWindowInfo
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.blowingwind05.aurora.ui.theme.AuroraColors

@Composable
internal fun ShortcutPanel(
    mac: Boolean,
    windows: Boolean,
    onShortcut: (List<String>) -> Unit,
    onEditing: (Boolean) -> Unit,
) {
    val host = when {
        mac -> ShortcutHost.Mac
        windows -> ShortcutHost.Windows
        else -> ShortcutHost.Other
    }
    key(host) { ShortcutBoard(host, onShortcut, onEditing) }
}

@Composable
private fun ShortcutBoard(host: ShortcutHost, onShortcut: (List<String>) -> Unit, onEditing: (Boolean) -> Unit) {
    val context = LocalContext.current
    val store = remember { context.applicationContext.getSharedPreferences("keyboard_shortcuts_v1", Context.MODE_PRIVATE) }
    var saved by remember { mutableStateOf(ShortcutDraft(host.decode(store.getString(host.storageKey, null)))) }
    var draft by remember { mutableStateOf<ShortcutDraft?>(null) }
    var editing by remember { mutableStateOf<ShortcutEdit?>(null) }
    var moving by remember { mutableStateOf<Int?>(null) }
    var dragging by remember { mutableStateOf(false) }
    val focus = remember { FocusRequester() }
    val focusManager = LocalFocusManager.current
    val grid = rememberLazyGridState()
    val window = LocalWindowInfo.current
    val editingCallback by rememberUpdatedState(onEditing)
    val current = draft
    val field = editing

    fun leave(save: Boolean) {
        if (save && current != null) {
            store.edit().putString(host.storageKey, host.encode(current.slots)).apply()
            saved = current
        }
        draft = null
        moving = null
        editing = null
        grid.requestScrollToItem(0)
    }

    fun cancel() {
        when {
            editing != null -> {
                focusManager.clearFocus()
                editing = null
            }
            moving != null -> moving = null
            else -> leave(false)
        }
    }

    if (current != null) {
        DisposableEffect(Unit) {
            editingCallback(true)
            onDispose { editingCallback(false) }
        }
        BackHandler { cancel() }
        LaunchedEffect(field == null) { focus.requestFocus() }
    }

    Column(
        Modifier.fillMaxWidth().background(AuroraColors.Frame)
            .onPreviewKeyEvent {
                if (current == null || it.key != Key.Escape) false
                else {
                    if (it.type == KeyEventType.KeyUp) cancel()
                    true
                }
            }
            .focusRequester(focus).focusable(current != null),
    ) {
        if (current != null && field != null) {
            val existing = field.index < current.slots.size
            fun finishItem(move: Boolean) {
                if (!host.accepts(field.keys)) return
                focusManager.clearFocus()
                draft = current.accept(field, host)
                editing = null
                moving = field.index.takeIf { move }
                // Slot zero always belongs to the editor. Show the newly added row at the bottom.
                if (!existing) grid.requestScrollToItem(((field.index + 1) / 8 - 1).coerceAtLeast(0) * 8)
            }
            ShortcutEditorBar(
                field, host.ordered(field.keys), existing, host.accepts(field.keys),
                onName = { editing = editing?.copy(name = shortcutName(it)) },
                onCancel = ::cancel,
                onConfirm = { finishItem(false) },
                onMove = { finishItem(true) },
                onRemove = {
                    focusManager.clearFocus()
                    draft = current.remove(field.index)
                    editing = null
                },
            )
            // No remote input callback exists in the editor.
            ComputerKeyboardEditor(
                mac = host == ShortcutHost.Mac,
                selected = field.keys.toSet(),
                onToggle = { code ->
                    val key = if (host == ShortcutHost.Mac && code == "Enter") "Return" else code
                    if (host.accepts(listOf(key))) editing = editing?.toggle(key)
                },
                onClear = { editing = editing?.clear() },
            )
        } else {
            if (current != null) {
                ShortcutBar {
                    BarButton("取消", enabled = !dragging, action = ::cancel)
                    if (moving == null) {
                        Spacer(Modifier.weight(1f))
                        BarButton("恢复默认", enabled = !dragging) {
                            draft = ShortcutDraft(host.defaults())
                            grid.requestScrollToItem(0)
                        }
                        BarButton("完成", primary = true, enabled = !dragging) { leave(true) }
                    } else {
                        Spacer(Modifier.weight(1f))
                        Text("点按目标位置交换", color = AuroraColors.Ink, fontSize = 14.sp)
                        Spacer(Modifier.weight(1f))
                        BarButton("返回", primary = true) { moving = null }
                    }
                }
            }
            ShortcutGrid(
                layout = current ?: saved, grid = grid, editing = current != null, moving = moving,
                onManage = {
                    if (draft == null) {
                        draft = saved
                        grid.requestScrollToItem(0)
                    } else editing = draft?.let { it.edit(it.slots.size) }
                },
                onTap = { index ->
                    val active = draft
                    val source = moving
                    when {
                        dragging || !window.isWindowFocused -> Unit
                        active == null -> saved.slots.getOrNull(index)?.let { onShortcut(it.keys) }
                        source != null -> {
                            draft = active.swap(source, index)
                            moving = null
                        }
                        else -> editing = active.edit(index)
                    }
                },
                onDragChange = { dragging = it },
                onDrop = { if (draft != null) draft = it },
            )
        }
    }
}

@Composable
private fun ShortcutBar(content: @Composable RowScope.() -> Unit) {
    val config = LocalConfiguration.current
    Row(
        Modifier.fillMaxWidth().height(if (config.screenHeightDp <= 330) 36.dp else 42.dp)
            .background(AuroraColors.White).padding(horizontal = if (config.screenWidthDp <= 640) 4.dp else 8.dp),
        verticalAlignment = Alignment.CenterVertically, content = content,
    )
}

@Composable
private fun BarButton(
    title: String,
    primary: Boolean = false,
    danger: Boolean = false,
    enabled: Boolean = true,
    action: () -> Unit,
) {
    val small = LocalConfiguration.current.screenWidthDp <= 640
    Box(
        Modifier.fillMaxHeight().clickable(enabled = enabled, role = Role.Button, onClick = action)
            .padding(horizontal = if (small) 7.dp else 12.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            title, maxLines = 1, fontSize = if (small) 12.sp else 14.sp,
            fontWeight = if (primary) FontWeight.SemiBold else FontWeight.Normal,
            color = when {
                !enabled -> AuroraColors.DisabledText
                primary -> AuroraColors.StrongBlue
                danger -> AuroraColors.KeyDanger
                else -> AuroraColors.Muted
            },
        )
    }
}

@Composable
private fun ShortcutEditorBar(
    item: ShortcutEdit, ordered: List<String>, existing: Boolean, valid: Boolean,
    onName: (String) -> Unit, onCancel: () -> Unit, onConfirm: () -> Unit,
    onMove: () -> Unit, onRemove: () -> Unit,
) {
    val focusManager = LocalFocusManager.current
    val small = LocalConfiguration.current.screenWidthDp <= 640
    val textSize = if (small) 12.sp else 13.sp
    val scroll = rememberScrollState()
    LaunchedEffect(ordered) { scroll.scrollTo(scroll.maxValue) }
    ShortcutBar {
        BarButton("取消", action = onCancel)
        val shape = RoundedCornerShape(7.dp)
        BasicTextField(
            value = item.name, onValueChange = onName, singleLine = true,
            modifier = Modifier.fillMaxWidth(.22f).height(32.dp)
                .background(AuroraColors.KeySurface, shape).border(1.dp, AuroraColors.KeyOutline, shape)
                .semantics { contentDescription = "快捷键名称" }.padding(horizontal = 10.dp),
            textStyle = TextStyle(color = AuroraColors.Ink, fontSize = textSize),
            cursorBrush = SolidColor(AuroraColors.Blue),
            keyboardOptions = KeyboardOptions(imeAction = ImeAction.Done),
            keyboardActions = KeyboardActions(onDone = { focusManager.clearFocus() }),
            decorationBox = { input ->
                Box(contentAlignment = Alignment.CenterStart) {
                    if (item.name.isEmpty()) Text("名称（可选）", fontSize = textSize, color = AuroraColors.Muted, maxLines = 1)
                    input()
                }
            },
        )
        Box(Modifier.weight(1f).padding(horizontal = if (small) 2.dp else 6.dp), contentAlignment = Alignment.Center) {
            Text(
                ordered.joinToString("+").ifEmpty { "点按键位组合" },
                modifier = Modifier.horizontalScroll(scroll), maxLines = 1, overflow = TextOverflow.Clip,
                color = AuroraColors.StrongBlue, fontWeight = FontWeight.SemiBold,
                fontSize = if (small) 12.sp else 14.sp,
            )
        }
        if (existing) {
            BarButton("移动", enabled = valid, action = onMove)
            BarButton("移除", danger = true, action = onRemove)
        }
        BarButton("确定", primary = true, enabled = valid, action = onConfirm)
    }
}
