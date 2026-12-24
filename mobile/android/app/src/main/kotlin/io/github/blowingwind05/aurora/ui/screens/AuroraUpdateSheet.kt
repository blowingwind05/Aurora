// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.progressSemantics
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.paneTitle
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.compose.ui.window.DialogWindowProvider
import io.github.blowingwind05.aurora.R
import io.github.blowingwind05.aurora.ui.components.AuroraIconButton
import io.github.blowingwind05.aurora.ui.components.AuroraSecondaryButton
import io.github.blowingwind05.aurora.ui.components.AuroraToastPill
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import io.github.blowingwind05.aurora.update.UpdateUiState

@Composable
internal fun AuroraUpdateSheet(
    update: UpdateUiState,
    message: String?,
    onDismiss: () -> Unit,
    onDownload: () -> Unit,
    onCancel: () -> Unit,
    onInstall: () -> Unit,
) {
    Dialog(
        onDismissRequest = onDismiss,
        properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false),
    ) {
        val window = (LocalView.current.parent as? DialogWindowProvider)?.window
        SideEffect { window?.setDimAmount(0f) }
        Box(Modifier.fillMaxSize().background(AuroraColors.SheetBackdrop)) {
            Box(Modifier.matchParentSize().pointerInput(onDismiss) { detectTapGestures { onDismiss() } })
            Surface(
                modifier = Modifier.align(Alignment.BottomCenter).statusBarsPadding().fillMaxWidth()
                    .semantics { paneTitle = "发现新版本" },
                shape = RoundedCornerShape(topStart = 22.dp, topEnd = 22.dp),
                color = AuroraColors.White,
                shadowElevation = 14.dp,
            ) {
                BoxWithConstraints(Modifier.safeDrawingPadding()) {
                    // On short screens scroll the entire sheet so the actions remain reachable.
                    val compact = maxHeight < 330.dp * LocalDensity.current.fontScale
                    val scroll = Modifier.verticalScroll(rememberScrollState())
                    Column(
                        Modifier.fillMaxWidth().then(if (compact) scroll else Modifier)
                            .padding(start = 21.dp, end = 21.dp, top = 23.dp, bottom = 22.dp),
                    ) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Image(painterResource(R.drawable.aurora_logo), null, Modifier.size(42.dp))
                            Column(Modifier.weight(1f).padding(start = 12.dp), Arrangement.spacedBy(3.dp)) {
                                Text("发现新版本", Modifier.semantics { heading() }, color = AuroraColors.Ink,
                                    fontSize = 19.sp, fontWeight = FontWeight.Bold)
                                val size = if (update.size > 0) "　·　${formatBytes(update.size)}" else ""
                                Text("Aurora ${update.version}$size", color = AuroraColors.Muted, fontSize = 13.sp)
                            }
                            AuroraIconButton(AuroraIconKind.Close, "关闭更新详情", onDismiss)
                        }
                        val notes = remember(update.notes) {
                            update.notes.lineSequence().map { it.trim() }.filter { it.isNotEmpty() }
                                .map { it.removePrefix("- ").removePrefix("* ").removePrefix("• ") }.toList()
                        }
                        if (notes.isNotEmpty()) {
                            Spacer(Modifier.height(22.dp))
                            Column(
                                if (compact) Modifier else Modifier.weight(1f, fill = false).then(scroll),
                                verticalArrangement = Arrangement.spacedBy(5.dp),
                            ) {
                                notes.forEach { line ->
                                    Row {
                                        Text("•", Modifier.width(19.dp), color = AuroraColors.Muted, fontSize = 14.sp, lineHeight = 24.sp)
                                        Text(line, color = AuroraColors.Ink, fontSize = 14.sp, lineHeight = 24.sp)
                                    }
                                }
                            }
                        }
                        Spacer(Modifier.height(24.dp))
                        UpdateActions(update, onDownload, onCancel, onInstall)
                    }
                }
            }
            if (!message.isNullOrBlank()) {
                AuroraToastPill(message, Modifier.align(Alignment.TopCenter).safeDrawingPadding().padding(12.dp))
            }
        }
    }
}

@Composable
private fun UpdateActions(update: UpdateUiState, onDownload: () -> Unit, onCancel: () -> Unit, onInstall: () -> Unit) {
    val downloading = update.progress in 0..99
    val ready = update.progress == 100
    val permission = ready && update.needsPermission
    if (permission) {
        Text("请在系统设置中允许 Aurora 安装未知应用，然后返回继续安装。",
            Modifier.padding(bottom = 12.dp), color = AuroraColors.Muted, fontSize = 14.sp, lineHeight = 21.sp)
    }
    val label = when {
        update.installing -> "正在准备安装…"
        permission -> "前往授权"
        ready -> "安装更新"
        downloading -> "正在下载　${update.progress}%"
        else -> "下载更新"
    }
    val action = when {
        downloading -> Modifier.progressSemantics(update.progress / 100f)
        update.installing -> Modifier.progressSemantics()
        else -> Modifier.clickable(role = Role.Button, onClick = if (ready) onInstall else onDownload)
    }
    Box(
        Modifier.fillMaxWidth().heightIn(min = 46.dp).clip(RoundedCornerShape(11.dp))
            .background(AuroraColors.Blue).then(action),
        contentAlignment = Alignment.Center,
    ) {
        if (downloading) {
            Box(Modifier.matchParentSize()) {
                Box(Modifier.fillMaxHeight().fillMaxWidth(update.progress / 100f).background(AuroraColors.PrimarySolid))
            }
        }
        Text(label, color = AuroraColors.OnPrimary, fontSize = 16.sp, fontWeight = FontWeight.SemiBold)
    }
    if (downloading) {
        Spacer(Modifier.height(8.dp))
        AuroraSecondaryButton("取消下载", onCancel, Modifier.fillMaxWidth())
    }
}
