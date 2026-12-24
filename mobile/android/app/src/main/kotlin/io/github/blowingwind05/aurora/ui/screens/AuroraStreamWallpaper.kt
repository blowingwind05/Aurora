// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts.PickMultipleVisualMedia
import androidx.activity.result.contract.ActivityResultContracts.PickVisualMedia
import androidx.compose.foundation.*
import androidx.compose.foundation.gestures.detectTransformGestures
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Slider
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.geometry.*
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalViewConfiguration
import androidx.compose.ui.platform.ViewConfiguration
import androidx.compose.ui.unit.DpSize
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.blowingwind05.aurora.model.*
import io.github.blowingwind05.aurora.ui.components.AuroraWallpaperImage
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.theme.AuroraColors

@Composable
internal fun StreamWallpaperEditor(
    device: AuroraDevice,
    state: AuroraUiState,
    select: (WallpaperChoice) -> Unit,
    importImages: (List<Uri>) -> Unit,
    remove: (WallpaperChoice) -> Unit,
    save: () -> Unit,
) {
    val draft = state.draftWallpaper
    val session = state.activeSession
    var managing by remember(device.id, state.pictures.isEmpty()) { mutableStateOf(false) }
    val picker = rememberLauncherForActivityResult(PickMultipleVisualMedia()) {
        if (it.isNotEmpty()) {
            managing = false
            importImages(it)
        }
    }
    val enabled = !state.importingPictures && !state.savingWallpaper
    val canSave = enabled && draft != state.savedWallpaper && device.supportsCustomScreensaver &&
        !device.certSha256Hex.isNullOrBlank() && (session == null ||
        (session.privacyConfirmed && !session.privacyBusy && !session.watchOnly && session.connectionError == null))
    Row(Modifier.fillMaxSize().padding(start = 13.dp, end = 13.dp, top = 10.dp, bottom = 12.dp),
        horizontalArrangement = Arrangement.spacedBy(14.dp)) {
        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Column(Modifier.weight(1f).verticalScroll(rememberScrollState())) {
                if (draft.isCustom) {
                    PictureFrame(draft, enabled, select)
                } else {
                    PresetImage(draft, true)
                }
                Row(Modifier.fillMaxWidth().height(36.dp), verticalAlignment = Alignment.CenterVertically) {
                    Heading("我的图片", Modifier.weight(1f))
                    if (state.pictures.isNotEmpty()) {
                        Box(Modifier.size(44.dp, 36.dp).clickable(enabled, role = Role.Button) { managing = !managing },
                            contentAlignment = Alignment.CenterEnd) {
                            Text(if (managing) "完成" else "管理", fontSize = 12.sp, color = AuroraColors.Blue)
                        }
                    }
                }
                PictureStrip(state, managing, enabled, select, remove) {
                    picker.launch(PickVisualMediaRequest(PickVisualMedia.ImageOnly))
                }
            }
            val label = when {
                state.savingWallpaper -> "保存中…"
                state.wallpaperApplied == true -> "已应用"
                state.wallpaperApplied == false -> "重试"
                else -> "保存并应用"
            }
            Box(Modifier.fillMaxWidth().height(42.dp).clip(RoundedCornerShape(9.dp))
                .background(if (canSave || state.wallpaperApplied != null || state.savingWallpaper)
                    AuroraColors.PrimarySolid else AuroraColors.PrimaryDisabled)
                .clickable(canSave, role = Role.Button) { managing = false; save() },
                contentAlignment = Alignment.Center) {
                Text(label, fontSize = 14.sp, fontWeight = FontWeight.SemiBold, color = AuroraColors.OnPrimary)
            }
        }
        Column(Modifier.weight(1.18f), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Heading("预设样式")
            PresetGrid(draft, enabled, select)
        }
    }
}

@Composable
private fun Heading(text: String, modifier: Modifier = Modifier) {
    Text(text, modifier, fontSize = 13.sp, lineHeight = 18.sp, fontWeight = FontWeight.SemiBold,
        color = AuroraColors.Ink, maxLines = 1)
}

@Composable
private fun PictureFrame(choice: WallpaperChoice, enabled: Boolean, select: (WallpaperChoice) -> Unit) {
    val crop = choice.crop
    fun change(value: WallpaperCrop) = select(choice.copy(crop = value.bounded(choice.aspect)))
    val latest by rememberUpdatedState(choice)
    Box(Modifier.fillMaxWidth().aspectRatio(16f / 9).clip(RoundedCornerShape(8.dp))
        .background(AuroraColors.PictureMatte).pointerInput(choice.id, enabled) {
            if (enabled) detectTransformGestures { _, pan, zoom, _ ->
                val current = latest
                val c = current.crop
                val moved = WallpaperCrop(c.scale * zoom, c.x + pan.x / size.width, c.y + pan.y / size.height)
                select(current.copy(crop = moved.bounded(current.aspect)))
            }
        }) {
        val ratio = choice.aspect * 9 / 16
        AuroraWallpaperImage(choice.id, choice.customUri, "隐私屏保本地预览", ContentScale.FillBounds,
            Modifier.fillMaxSize().graphicsLayer {
                scaleX = maxOf(1f, ratio) * crop.scale
                scaleY = maxOf(1f, 1 / ratio) * crop.scale
                translationX = crop.x * size.width
                translationY = crop.y * size.height
            }, sampleSize = choice.sample)
    }
    Row(Modifier.height(36.dp), verticalAlignment = Alignment.CenterVertically) {
        Text("缩放", color = AuroraColors.Muted, fontSize = 12.sp)
        Slider(crop.scale, { change(crop.copy(scale = it)) },
            Modifier.weight(1f).semantics { contentDescription = "取景缩放" },
            enabled = enabled, valueRange = 1f..3f)
        Row(Modifier.fillMaxHeight().clickable(enabled, role = Role.Button) { change(WallpaperCrop()) },
            horizontalArrangement = Arrangement.spacedBy(4.dp), verticalAlignment = Alignment.CenterVertically) {
            AuroraIcon(AuroraIconKind.RotateCcw, AuroraColors.PrimarySolid, size = 14.dp)
            Text("还原取景", color = AuroraColors.PrimarySolid, fontSize = 12.sp)
        }
    }
}

@Composable
private fun PictureStrip(
    state: AuroraUiState, managing: Boolean, enabled: Boolean, select: (WallpaperChoice) -> Unit,
    remove: (WallpaperChoice) -> Unit, pick: () -> Unit,
) {
    val scroll = rememberLazyListState()
    val draft = state.draftWallpaper
    LaunchedEffect(draft.id) {
        val index = state.pictures.indexOfFirst { it.id == draft.id }
        if (index >= 0 && scroll.layoutInfo.visibleItemsInfo.none {
                it.index == index + 1 && it.offset >= 0 && it.offset + it.size <= scroll.layoutInfo.viewportEndOffset
            }) scroll.scrollToItem(if (index == 0) 0 else index + 1)
    }
    val shape = RoundedCornerShape(7.dp)
    LazyRow(state = scroll, horizontalArrangement = Arrangement.spacedBy(6.dp),
        contentPadding = PaddingValues(end = 9.dp, bottom = 4.dp)) {
        item {
            Box(Modifier.padding(top = 9.dp).size(66.dp, 46.dp).clip(shape).background(AuroraColors.Paper)
                .drawBehind {
                    val stroke = Stroke(1.5.dp.toPx(), pathEffect = PathEffect.dashPathEffect(
                        floatArrayOf(3.dp.toPx(), 2.dp.toPx())))
                    drawRoundRect(AuroraColors.PictureOutline, Offset(stroke.width / 2, stroke.width / 2),
                        Size(size.width - stroke.width, size.height - stroke.width), CornerRadius(7.dp.toPx()), stroke)
                }.semantics { contentDescription = "导入图片" }.clickable(enabled, role = Role.Button, onClick = pick),
                contentAlignment = Alignment.Center) {
                AuroraIcon(AuroraIconKind.Plus, AuroraColors.Blue, size = 22.dp)
            }
        }
        items(state.pictures, key = { it.id }) { picture ->
            val active = draft.id == picture.id
            Box(Modifier.size(66.dp, 55.dp)) {
                AuroraWallpaperImage(picture.id, picture.customUri,
                    sampleSize = picture.sample * 4,
                    modifier = Modifier.align(Alignment.BottomStart).size(66.dp, 46.dp)
                        .semantics { selected = active; contentDescription = picture.title }
                        .clickable(enabled, role = Role.RadioButton) {
                            if (!active) select(picture)
                        }.then(if (active) Modifier.border(2.dp, AuroraColors.Blue, shape).padding(4.dp) else Modifier)
                        .clip(RoundedCornerShape(5.dp)))
                if (managing) {
                    // Do not extend the destructive hit area into the thumbnail.
                    val config = LocalViewConfiguration.current
                    val target = remember(config) {
                        object : ViewConfiguration by config {
                            override val minimumTouchTargetSize = DpSize(30.dp, 30.dp)
                        }
                    }
                    CompositionLocalProvider(LocalViewConfiguration provides target) {
                        Box(Modifier.align(Alignment.TopEnd).offset(x = 9.dp).size(30.dp)
                            .semantics { contentDescription = "移除 " + picture.title }
                            .clickable(enabled, role = Role.Button) { remove(picture) }
                            .padding(5.dp).background(AuroraColors.RemovePicture, CircleShape),
                            contentAlignment = Alignment.Center) {
                            AuroraIcon(AuroraIconKind.Close, AuroraColors.White, size = 16.dp)
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun PresetGrid(draft: WallpaperChoice, enabled: Boolean, select: (WallpaperChoice) -> Unit) {
    val scroll = rememberScrollState()
    Column(Modifier.fillMaxWidth().drawWithContent {
        drawContent()
        val range = scroll.maxValue.toFloat()
        if (range > 0 && size.height > 0) {
            val h = (size.height * size.height / (range + size.height)).coerceAtLeast(20.dp.toPx()).coerceAtMost(size.height)
            drawRoundRect(AuroraColors.PresetScrollThumb,
                Offset(size.width + 2.dp.toPx(), (size.height - h) * scroll.value / range),
                Size(3.dp.toPx(), h), CornerRadius(3.dp.toPx()))
        }
    }.verticalScroll(scroll).padding(end = 2.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        for (row in WallpaperChoice.Screensavers.chunked(2)) {
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                for (choice in row) {
                    val active = draft.id == choice.id
                    val shape = RoundedCornerShape(6.dp)
                    Column(Modifier.weight(1f).clip(shape)
                        .background(if (active) AuroraColors.PresetSelectedFill else AuroraColors.Paper)
                        .border(1.5.dp, if (active) AuroraColors.Blue else AuroraColors.Clear, shape)
                        .semantics { selected = active }.clickable(enabled, role = Role.RadioButton) { select(choice) }
                        .padding(3.dp), horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.spacedBy(3.dp)) {
                        PresetImage(choice, false)
                        Text(choice.title, maxLines = 1, overflow = TextOverflow.Ellipsis, fontSize = 11.sp,
                            lineHeight = 14.sp, color = if (active) AuroraColors.StrongBlue else AuroraColors.Ink,
                            fontWeight = if (active) FontWeight.SemiBold else FontWeight.Normal)
                    }
                }
            }
        }
    }
}

@Composable
private fun PresetImage(choice: WallpaperChoice, preview: Boolean) {
    AuroraWallpaperImage(choice.id, sampleSize = if (preview) 4 else 8,
        contentDescription = if (preview) "隐私屏保本地预览" else null,
        modifier = Modifier.fillMaxWidth().aspectRatio(16f / 9).clip(RoundedCornerShape(if (preview) 8.dp else 4.dp)))
}
