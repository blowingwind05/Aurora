// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import android.net.Uri
import android.provider.OpenableColumns
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts.PickVisualMedia
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.style.TextOverflow
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.AuroraUiState
import io.github.blowingwind05.aurora.model.WallpaperChoice
import io.github.blowingwind05.aurora.ui.components.AuroraWallpaperImage
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

@Composable
internal fun StreamWallpaperEditor(
    session: ActiveStreamSession,
    state: AuroraUiState,
    select: (WallpaperChoice) -> Unit,
    importImage: (Uri, String) -> Unit,
    restore: () -> Unit,
    save: () -> Unit,
) {
    val draft = state.draftWallpaper
    val choices = remember { listOf(WallpaperChoice.Default) + WallpaperChoice.BuiltInPresets }
    val resolver = LocalContext.current.contentResolver
    val scope = rememberCoroutineScope()
    var loading by remember { mutableStateOf(false) }
    val picker = rememberLauncherForActivityResult(PickVisualMedia()) { uri ->
        if (uri != null) {
            loading = true
            scope.launch {
                val name = withContext(Dispatchers.IO) {
                    runCatching {
                        resolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use {
                            if (it.moveToFirst()) it.getString(0) else null
                        }
                    }.getOrNull()
                }
                importImage(uri, name?.takeIf { it.isNotBlank() } ?: "自定义壁纸")
                loading = false
            }
        }
    }
    val enabled = !loading && !state.savingWallpaper
    val canSave = session.privacyConfirmed && !session.privacyBusy && !session.watchOnly && session.device.supportsCustomScreensaver &&
        !session.device.certSha256Hex.isNullOrBlank() && session.connectionError == null
    Row(
        Modifier.fillMaxSize().padding(start = 13.dp, end = 13.dp, top = 10.dp, bottom = 12.dp),
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        BoxWithConstraints(Modifier.weight(1f).fillMaxHeight()) {
            val height = maxHeight
            Column(
                Modifier.fillMaxWidth().verticalScroll(rememberScrollState()).heightIn(min = height),
                verticalArrangement = Arrangement.SpaceBetween,
            ) {
                Column(verticalArrangement = Arrangement.spacedBy(5.dp)) {
                    WallpaperTile(draft, preview = true)
                    Text("${session.device.name} · ${draft.title}", fontSize = 12.sp, color = AuroraColors.Muted,
                        maxLines = 2, overflow = TextOverflow.Ellipsis)
                    if (!canSave) StreamHint("当前连接无法保存样式，仍可预览。")
                }
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    WallpaperButton("恢复默认", enabled, click = restore)
                    WallpaperButton(if (state.savingWallpaper) "保存中…" else "保存样式",
                        enabled && canSave, primary = true, click = save)
                }
            }
        }
        Column(Modifier.weight(1.18f)) {
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                Text("预设样式", Modifier.weight(1f), color = AuroraColors.Ink, fontSize = 12.sp,
                    fontWeight = FontWeight.SemiBold)
                WallpaperButton(if (loading) "正在导入…" else "导入图片", enabled, plus = true) {
                    picker.launch(PickVisualMediaRequest(PickVisualMedia.ImageOnly))
                }
            }
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                for (row in choices.chunked(3)) {
                    Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                        for (choice in row) {
                            val active = draft.id == choice.id
                            val shape = RoundedCornerShape(6.dp)
                            Column(
                                Modifier.weight(1f).heightIn(min = 44.dp).clip(shape)
                                    .background(if (active) AuroraColors.PresetSelectedFill else AuroraColors.Paper)
                                    .border(1.5.dp, if (active) AuroraColors.Blue else AuroraColors.Clear, shape)
                                    .semantics { selected = active }
                                    .clickable(enabled, role = Role.RadioButton) { select(choice) }
                                    .padding(3.dp),
                                horizontalAlignment = Alignment.CenterHorizontally,
                            ) {
                                WallpaperTile(choice, preview = false)
                                Text(choice.title, maxLines = 1, overflow = TextOverflow.Ellipsis, fontSize = 11.sp,
                                    color = if (active) AuroraColors.StrongBlue else AuroraColors.Ink,
                                    fontWeight = if (active) FontWeight.SemiBold else FontWeight.Normal)
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun WallpaperTile(choice: WallpaperChoice, preview: Boolean) {
    val shape = RoundedCornerShape(if (preview) 8.dp else 4.dp)
    AuroraWallpaperImage(
        wallpaperIdOrAsset = choice.assetPath ?: choice.id,
        customUri = choice.customUri,
        contentDescription = if (preview) "样式预览，${choice.title}" else null,
        modifier = Modifier.fillMaxWidth().aspectRatio(16f / 9f).clip(shape)
            .then(if (preview) Modifier.border(1.dp, AuroraColors.Line, shape) else Modifier),
    )
}

@Composable
private fun WallpaperButton(
    text: String, enabled: Boolean, primary: Boolean = false, plus: Boolean = false, click: () -> Unit,
) {
    Row(
        Modifier.heightIn(min = 44.dp).alpha(if (enabled) 1f else AuroraColors.DisabledControlOpacity)
            .clip(RoundedCornerShape(8.dp)).background(if (primary) AuroraColors.PrimarySolid else AuroraColors.Clear)
            .clickable(enabled, role = Role.Button, onClick = click).padding(horizontal = if (primary) 10.dp else 4.dp),
        horizontalArrangement = Arrangement.spacedBy(4.dp), verticalAlignment = Alignment.CenterVertically,
    ) {
        if (plus) AuroraIcon(AuroraIconKind.Plus, AuroraColors.StrongBlue, size = 14.dp)
        Text(text, fontSize = 12.sp, fontWeight = FontWeight.SemiBold,
            color = if (primary) AuroraColors.OnPrimary else AuroraColors.StrongBlue)
    }
}
