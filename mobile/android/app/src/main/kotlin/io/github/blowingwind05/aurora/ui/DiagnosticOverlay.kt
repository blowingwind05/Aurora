// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui

import android.widget.Toast
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.interaction.collectIsDraggedAsState
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.compose.ui.zIndex
import io.github.blowingwind05.aurora.diagnostics.TraceLog
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.time.LocalDateTime
import java.time.format.DateTimeFormatter
import kotlin.math.roundToInt

@Composable
fun DiagnosticOverlay() {
    var open by rememberSaveable { mutableStateOf(false) }
    var x by rememberSaveable { mutableFloatStateOf(1f) }
    var y by rememberSaveable { mutableFloatStateOf(.65f) }
    val (exporting, onExport) = rememberLogExporter()
    // Only the pill participates in hit testing. Fractions survive stream rotation.
    BoxWithConstraints(
        Modifier.zIndex(10f).fillMaxSize().safeDrawingPadding().padding(8.dp),
    ) {
        val width = 64.dp
        val height = 48.dp
        val density = LocalDensity.current
        val dx = (constraints.maxWidth - with(density) { width.roundToPx() }).coerceAtLeast(0)
        val dy = (constraints.maxHeight - with(density) { height.roundToPx() }).coerceAtLeast(0)
        Surface(
            onClick = { open = true },
            modifier = Modifier
                .absoluteOffset { IntOffset((x * dx).roundToInt(), (y * dy).roundToInt()) }
                .size(width, height)
                .pointerInput(dx, dy) {
                    detectDragGestures { change, delta ->
                        change.consume()
                        if (dx > 0) x = (x + delta.x / dx).coerceIn(0f, 1f)
                        if (dy > 0) y = (y + delta.y / dy).coerceIn(0f, 1f)
                    }
                },
            shape = RoundedCornerShape(24.dp),
            color = AuroraColors.StreamHudBg,
            contentColor = AuroraColors.StreamText,
            shadowElevation = 4.dp,
        ) {
            Row(
                horizontalArrangement = Arrangement.spacedBy(5.dp, Alignment.CenterHorizontally),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Box(Modifier.size(6.dp).background(AuroraColors.StreamHighlight, RoundedCornerShape(50)))
                Text("日志", fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
            }
        }
    }

    if (open) {
        DiagnosticViewer(
            exporting = exporting,
            onClose = { open = false },
            onExport = onExport,
        )
    }
}

@Composable
private fun DiagnosticViewer(exporting: Boolean, onClose: () -> Unit, onExport: () -> Unit) {
    val live by TraceLog.lines.collectAsState()
    var snapshot by remember { mutableStateOf<List<String>?>(null) }
    var query by rememberSaveable { mutableStateOf("") }
    var confirmClear by remember { mutableStateOf(false) }
    val source = snapshot ?: live
    val term = query.trim()
    val matches = remember(source, term) {
        if (term.isEmpty()) source else source.filter { it.contains(term, ignoreCase = true) }
    }
    val list = rememberLazyListState()
    val dragging by list.interactionSource.collectIsDraggedAsState()
    LaunchedEffect(dragging) {
        if (dragging && snapshot == null) snapshot = live
    }
    // Reverse layout anchors the newest row at the bottom even at the log size limit.
    LaunchedEffect(term) { list.scrollToItem(0) }
    LaunchedEffect(snapshot == null) {
        if (snapshot == null) list.scrollToItem(0)
    }

    Dialog(onDismissRequest = onClose, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        Surface(
            modifier = Modifier.safeDrawingPadding().padding(12.dp).widthIn(max = 720.dp)
                .fillMaxWidth().fillMaxHeight(.94f),
            shape = RoundedCornerShape(20.dp),
            color = AuroraColors.Paper,
        ) {
            Column(Modifier.padding(horizontal = 14.dp, vertical = 6.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text("诊断日志", color = AuroraColors.Ink, fontSize = 18.sp, fontWeight = FontWeight.Bold)
                    Spacer(Modifier.weight(1f))
                    TextButton(onClick = { snapshot = if (snapshot == null) live else null }) {
                        Text(if (snapshot == null) "暂停跟随" else "回到实时", color = AuroraColors.StrongBlue)
                    }
                    TextButton(onClick = onClose) { Text("关闭", color = AuroraColors.Muted) }
                }
                OutlinedTextField(
                    value = query,
                    onValueChange = { query = it },
                    modifier = Modifier.fillMaxWidth(),
                    singleLine = true,
                    placeholder = { Text("搜索日志", color = AuroraColors.Muted) },
                    trailingIcon = {
                        if (query.isNotEmpty()) {
                            TextButton(onClick = { query = "" }) { Text("重置", color = AuroraColors.StrongBlue) }
                        }
                    },
                    shape = RoundedCornerShape(12.dp),
                )
                Box(
                    Modifier.padding(vertical = 8.dp).weight(1f).fillMaxWidth()
                        .background(AuroraColors.TerminalSurface, RoundedCornerShape(12.dp)),
                    contentAlignment = Alignment.Center,
                ) {
                    if (matches.isEmpty()) {
                        Text(
                            if (term.isEmpty()) "暂无日志" else "没有匹配的日志",
                            color = AuroraColors.TerminalOutput,
                        )
                    } else {
                        SelectionContainer {
                            LazyColumn(
                                modifier = Modifier.fillMaxSize(),
                                state = list,
                                reverseLayout = true,
                                contentPadding = PaddingValues(12.dp),
                                verticalArrangement = Arrangement.spacedBy(6.dp, Alignment.Bottom),
                            ) {
                                items(matches.size) { index ->
                                    Text(
                                        matches[matches.lastIndex - index],
                                        color = AuroraColors.TerminalOutput,
                                        fontFamily = FontFamily.Monospace,
                                        fontSize = 12.sp,
                                        lineHeight = 17.sp,
                                    )
                                }
                            }
                        }
                    }
                }
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(
                        (if (snapshot == null) "实时" else "已暂停") + " · ${matches.size} 条",
                        modifier = Modifier.weight(1f),
                        color = AuroraColors.Muted,
                        fontSize = 12.sp,
                    )
                    TextButton(onClick = { confirmClear = true }, enabled = live.isNotEmpty() && !exporting) {
                        Text("清空", color = if (live.isNotEmpty() && !exporting) AuroraColors.DangerText else AuroraColors.DisabledText)
                    }
                    Button(
                        onClick = onExport,
                        enabled = live.isNotEmpty() && !exporting,
                        colors = ButtonDefaults.buttonColors(
                            containerColor = AuroraColors.PrimarySolid,
                            contentColor = AuroraColors.OnPrimary,
                            disabledContainerColor = AuroraColors.PrimaryDisabled,
                            disabledContentColor = AuroraColors.OnPrimaryDisabled,
                        ),
                    ) { Text(if (exporting) "导出中…" else "导出全部") }
                }
            }
        }
    }

    if (confirmClear) {
        AlertDialog(
            onDismissRequest = { confirmClear = false },
            title = { Text("清空全部日志？", color = AuroraColors.Ink) },
            text = { Text("所有记录都会被清除，包括搜索结果以外的日志。", color = AuroraColors.Muted) },
            containerColor = AuroraColors.White,
            confirmButton = {
                TextButton(onClick = {
                    TraceLog.clear()
                    snapshot = null
                    confirmClear = false
                }) { Text("清空", color = AuroraColors.DangerText) }
            },
            dismissButton = {
                TextButton(onClick = { confirmClear = false }) { Text("取消", color = AuroraColors.Muted) }
            },
        )
    }
}

@Composable
internal fun rememberLogExporter(): Pair<Boolean, () -> Unit> {
    var exporting by remember { mutableStateOf(false) }
    val context = LocalContext.current.applicationContext
    val scope = rememberCoroutineScope()
    fun notifyUser(message: String) = Toast.makeText(context, message, Toast.LENGTH_SHORT).show()

    // Keep the picker and write alive if the viewer is dismissed.
    val createDocument = rememberLauncherForActivityResult(
        ActivityResultContracts.CreateDocument("text/plain"),
    ) { uri ->
        if (uri != null) {
            exporting = true
            scope.launch {
                try {
                    withContext(Dispatchers.IO) { TraceLog.export(context, uri) }
                    notifyUser("日志已导出")
                } catch (cancelled: CancellationException) {
                    throw cancelled
                } catch (_: Exception) {
                    notifyUser("导出失败，请检查保存位置和可用空间")
                } finally {
                    exporting = false
                }
            }
        }
    }

    return exporting to {
        val stamp = LocalDateTime.now().format(DateTimeFormatter.ofPattern("yyyyMMdd-HHmmss"))
        try {
            createDocument.launch("Aurora-$stamp.txt")
        } catch (_: Exception) {
            notifyUser("无法打开系统文件选择器")
        }
    }
}
