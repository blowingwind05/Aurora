// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.components

import android.graphics.BitmapFactory
import android.net.Uri
import android.util.LruCache
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlin.math.roundToInt

private val bitmapCache = object : LruCache<String, ImageBitmap>(24) {}

@Composable
fun AuroraWallpaperImage(
    wallpaperIdOrAsset: String,
    customUri: String? = null,
    contentDescription: String? = null,
    contentScale: ContentScale = ContentScale.Crop,
    modifier: Modifier = Modifier,
) {
    val context = LocalContext.current
    val cacheKey = customUri ?: wallpaperIdOrAsset
    var bitmap by remember(cacheKey) { mutableStateOf(bitmapCache.get(cacheKey)) }

    LaunchedEffect(cacheKey) {
        if (bitmap != null) return@LaunchedEffect
        val loaded = withContext(Dispatchers.IO) {
            runCatching {
                val stream = if (customUri != null) {
                    context.contentResolver.openInputStream(Uri.parse(customUri))
                } else {
                    val path = if (wallpaperIdOrAsset.startsWith("wallpapers/") || wallpaperIdOrAsset.startsWith("brand/")) {
                        wallpaperIdOrAsset
                    } else {
                        "wallpapers/$wallpaperIdOrAsset.webp"
                    }
                    context.assets.open(path)
                }
                stream?.use { BitmapFactory.decodeStream(it)?.asImageBitmap() }
            }.getOrNull()
        }
        if (loaded != null) {
            bitmapCache.put(cacheKey, loaded)
            bitmap = loaded
        }
    }

    val current = bitmap
    if (current != null) {
        Image(
            bitmap = current,
            contentDescription = contentDescription,
            contentScale = contentScale,
            modifier = modifier,
        )
    } else {
        Box(modifier = modifier.background(AuroraColors.StreamStageBg))
    }
}

@Composable
fun AuroraAvatar(
    initial: String,
    size: Dp = 44.dp,
    fontSize: TextUnit = 15.sp,
    modifier: Modifier = Modifier,
) {
    Box(
        contentAlignment = Alignment.Center,
        modifier = modifier
            .size(size)
            .clip(CircleShape)
            .background(AuroraColors.AvatarBg),
    ) {
        Text(
            text = initial.take(1),
            color = AuroraColors.StrongBlue,
            fontSize = fontSize,
            fontWeight = FontWeight.SemiBold,
        )
    }
}

@Composable
fun AuroraSwitch(
    checked: Boolean,
    onCheckedChange: (Boolean) -> Unit,
    modifier: Modifier = Modifier,
) {
    val thumbOffsetDp by animateFloatAsState(
        targetValue = if (checked) 19f else 3f,
        animationSpec = tween(durationMillis = 150),
        label = "switchThumb",
    )
    Box(
        modifier = modifier
            .size(width = 38.dp, height = 22.dp)
            .clip(RoundedCornerShape(11.dp))
            .background(if (checked) AuroraColors.Blue else AuroraColors.SwitchOffTrack)
            .clickable(role = Role.Switch) { onCheckedChange(!checked) },
    ) {
        Box(
            modifier = Modifier
                .offset(x = thumbOffsetDp.dp, y = 3.dp)
                .size(16.dp)
                .clip(CircleShape)
                .background(AuroraColors.White),
        )
    }
}

@Composable
fun SpinningRefreshButton(
    refreshing: Boolean,
    contentDescription: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val infinite = rememberInfiniteTransition(label = "refreshSpin")
    val angle by infinite.animateFloat(
        initialValue = 0f,
        targetValue = 360f,
        animationSpec = infiniteRepeatable(
            animation = tween(durationMillis = 650, easing = LinearEasing),
            repeatMode = RepeatMode.Restart,
        ),
        label = "refreshAngle",
    )
    Box(
        contentAlignment = Alignment.Center,
        modifier = modifier
            .size(44.dp)
            .clip(RoundedCornerShape(8.dp))
            .semantics { this.contentDescription = contentDescription }
            .clickable(enabled = !refreshing, role = Role.Button, onClick = onClick),
    ) {
        AuroraIcon(
            kind = AuroraIconKind.Refresh,
            tint = AuroraColors.Muted,
            size = 20.dp,
            modifier = if (refreshing) Modifier.rotate(angle) else Modifier,
        )
    }
}

@Composable
fun AuroraCard(
    modifier: Modifier = Modifier,
    cornerRadius: Dp = 11.dp,
    contentPadding: PaddingValues = PaddingValues(horizontal = 8.dp, vertical = 4.dp),
    content: @Composable ColumnScope.() -> Unit,
) {
    Column(
        modifier = modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(cornerRadius))
            .background(AuroraColors.White)
            .border(1.dp, AuroraColors.Line, RoundedCornerShape(cornerRadius))
            .padding(contentPadding),
        content = content,
    )
}

@Composable
fun AuroraSettingRow(
    label: String,
    modifier: Modifier = Modifier,
    leadingIcon: AuroraIconKind? = null,
    leadingTint: androidx.compose.ui.graphics.Color = AuroraColors.Ink,
    valueText: String? = null,
    showChevron: Boolean = false,
    destructive: Boolean = false,
    enabled: Boolean = true,
    minHeight: Dp = 44.dp,
    onClick: () -> Unit,
) {
    val textColor = when {
        !enabled -> AuroraColors.DisabledText
        destructive -> AuroraColors.DestructiveRowText
        else -> AuroraColors.Ink
    }
    Row(
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(10.dp),
        modifier = modifier
            .fillMaxWidth()
            .heightIn(min = minHeight)
            .clip(RoundedCornerShape(6.dp))
            .clickable(enabled = enabled, role = Role.Button, onClick = onClick)
            .padding(horizontal = 8.dp, vertical = 6.dp),
    ) {
        if (leadingIcon != null) {
            AuroraIcon(
                kind = leadingIcon,
                tint = if (!enabled) AuroraColors.DisabledText else if (destructive) AuroraColors.DestructiveRowText else leadingTint,
                size = 20.dp,
            )
        }
        Text(
            text = label,
            color = textColor,
            fontSize = 14.sp,
            modifier = Modifier.weight(1f),
        )
        if (valueText != null) {
            Text(
                text = valueText,
                color = AuroraColors.Muted,
                fontSize = 13.sp,
            )
        }
        if (showChevron) {
            AuroraIcon(
                kind = AuroraIconKind.ChevronRight,
                tint = AuroraColors.Muted,
                size = 15.dp,
            )
        }
    }
}

@Composable
fun AuroraChoiceRow(
    label: String,
    selected: Boolean,
    onClick: () -> Unit,
) {
    Row(
        verticalAlignment = Alignment.CenterVertically,
        modifier = Modifier
            .fillMaxWidth()
            .heightIn(min = 44.dp)
            .clip(RoundedCornerShape(6.dp))
            .background(if (selected) AuroraColors.Selected else AuroraColors.White)
            .clickable(role = Role.RadioButton, onClick = onClick)
            .padding(horizontal = 10.dp, vertical = 6.dp),
    ) {
        Text(
            text = label,
            color = if (selected) AuroraColors.StrongBlue else AuroraColors.Ink,
            fontSize = 14.sp,
            fontWeight = if (selected) FontWeight.Medium else FontWeight.Normal,
            modifier = Modifier.weight(1f),
        )
        if (selected) {
            AuroraIcon(
                kind = AuroraIconKind.Check,
                tint = AuroraColors.StrongBlue,
                size = 15.dp,
            )
        }
    }
}

@Composable
fun AuroraPrimaryButton(
    text: String,
    onClick: () -> Unit,
    enabled: Boolean = true,
    modifier: Modifier = Modifier,
) {
    Button(
        onClick = onClick,
        enabled = enabled,
        shape = RoundedCornerShape(7.dp),
        contentPadding = PaddingValues(horizontal = 14.dp, vertical = 0.dp),
        colors = ButtonDefaults.buttonColors(
            containerColor = AuroraColors.PrimarySolid,
            contentColor = AuroraColors.White,
            disabledContainerColor = AuroraColors.PrimarySolid.copy(alpha = 0.5f),
            disabledContentColor = AuroraColors.White.copy(alpha = 0.9f),
        ),
        modifier = modifier.heightIn(min = 44.dp),
    ) {
        Text(text = text, fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
    }
}

@Composable
fun AuroraSecondaryButton(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    Button(
        onClick = onClick,
        shape = RoundedCornerShape(7.dp),
        contentPadding = PaddingValues(horizontal = 14.dp, vertical = 0.dp),
        colors = ButtonDefaults.buttonColors(
            containerColor = AuroraColors.Frame,
            contentColor = AuroraColors.Ink,
        ),
        elevation = ButtonDefaults.buttonElevation(0.dp, 0.dp, 0.dp),
        modifier = modifier.heightIn(min = 44.dp),
    ) {
        Text(text = text, fontSize = 14.sp, fontWeight = FontWeight.Medium)
    }
}

@Composable
fun AuroraDangerButton(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    Button(
        onClick = onClick,
        shape = RoundedCornerShape(7.dp),
        contentPadding = PaddingValues(horizontal = 14.dp, vertical = 0.dp),
        colors = ButtonDefaults.buttonColors(
            containerColor = AuroraColors.DangerFill,
            contentColor = AuroraColors.DangerText,
        ),
        elevation = ButtonDefaults.buttonElevation(0.dp, 0.dp, 0.dp),
        modifier = modifier.heightIn(min = 44.dp),
    ) {
        Text(text = text, fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
    }
}

/**
 * Centered R13 Modal Sheet matching `aurora-mobile.css` & `aurora-mobile.js`:
 * - Top `29x3dp` pill handle (`#D7DEEA`) + header title (`17sp`, semi-bold) + right `44x44dp` close button
 * - Supports downward drag-to-dismiss from header (or content when scrolled to top):
 *   dismisses if `distance >= 84dp` or fast downward flick (`>= 36dp` & `>= 0.55 px/ms`), else springs back!
 */
@Composable
fun AuroraModalSheet(
    title: String,
    onDismiss: () -> Unit,
    content: @Composable ColumnScope.() -> Unit,
) {
    val density = LocalDensity.current
    val scope = rememberCoroutineScope()
    val offsetY = remember { Animatable(0f) }
    val scrollState = rememberScrollState()

    val thresholdPx = with(density) { 84.dp.toPx() }
    val fastMinPx = with(density) { 36.dp.toPx() }
    val slideOutPx = with(density) { 520.dp.toPx() }

    var dragStartMs by remember { mutableStateOf(0L) }

    Box(
        contentAlignment = Alignment.Center,
        modifier = Modifier
            .fillMaxSize()
            .background(AuroraColors.SheetBackdrop)
            .clickable(
                interactionSource = remember { MutableInteractionSource() },
                indication = null,
                onClick = onDismiss,
            )
            .padding(horizontal = 16.dp, vertical = 20.dp),
    ) {
        Surface(
            shape = RoundedCornerShape(13.dp),
            color = AuroraColors.White,
            border = BorderStroke(1.dp, AuroraColors.Line),
            shadowElevation = 14.dp,
            modifier = Modifier
                .widthIn(max = 420.dp)
                .fillMaxWidth()
                .heightIn(max = 645.dp)
                .offset { IntOffset(0, offsetY.value.roundToInt()) }
                .clickable(
                    interactionSource = remember { MutableInteractionSource() },
                    indication = null,
                    onClick = {}, // Consume taps inside modal
                ),
        ) {
            Column(modifier = Modifier.fillMaxWidth()) {
                // Header with drag handle & close button
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .heightIn(min = 55.dp)
                        .pointerInput(Unit) {
                            detectVerticalDragGestures(
                                onDragStart = { dragStartMs = System.currentTimeMillis() },
                                onVerticalDrag = { change, dragAmount ->
                                    change.consume()
                                    val next = (offsetY.value + dragAmount).coerceAtLeast(0f)
                                    scope.launch { offsetY.snapTo(next) }
                                },
                                onDragCancel = {
                                    scope.launch { offsetY.animateTo(0f, tween(180)) }
                                },
                                onDragEnd = {
                                    val dist = offsetY.value
                                    val dt = (System.currentTimeMillis() - dragStartMs).coerceAtLeast(1L)
                                    val fast = dist >= fastMinPx && (dist / dt.toFloat()) >= 0.55f
                                    if (dist >= thresholdPx || fast) {
                                        scope.launch {
                                            offsetY.animateTo(slideOutPx, tween(170))
                                            onDismiss()
                                        }
                                    } else {
                                        scope.launch { offsetY.animateTo(0f, tween(180)) }
                                    }
                                },
                            )
                        }
                        .padding(start = 16.dp, top = 15.dp, end = 52.dp, bottom = 8.dp),
                ) {
                    Box(
                        modifier = Modifier
                            .align(Alignment.TopCenter)
                            .offset(y = (-9).dp)
                            .size(width = 29.dp, height = 3.dp)
                            .clip(RoundedCornerShape(2.dp))
                            .background(AuroraColors.SheetHandle),
                    )
                    Text(
                        text = title,
                        color = AuroraColors.Ink,
                        fontSize = 17.sp,
                        fontWeight = FontWeight.SemiBold,
                    )
                    Box(
                        contentAlignment = Alignment.Center,
                        modifier = Modifier
                            .align(Alignment.TopEnd)
                            .offset(x = 46.dp, y = (-9).dp)
                            .size(44.dp)
                            .clip(RoundedCornerShape(8.dp))
                            .semantics { contentDescription = "关闭菜单" }
                            .clickable(role = Role.Button, onClick = onDismiss),
                    ) {
                        AuroraIcon(kind = AuroraIconKind.Close, tint = AuroraColors.Ink, size = 20.dp)
                    }
                }

                // Body
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .verticalScroll(scrollState)
                        .padding(start = 8.dp, end = 8.dp, bottom = 10.dp),
                    content = content,
                )
            }
        }
    }
}

@Composable
fun AuroraToastPill(
    message: String,
    modifier: Modifier = Modifier,
) {
    Box(
        modifier = modifier
            .clip(RoundedCornerShape(10.dp))
            .background(AuroraColors.ToastBg)
            .padding(horizontal = 12.dp, vertical = 7.dp),
    ) {
        Text(
            text = message,
            color = AuroraColors.ToastFg,
            fontSize = 12.sp,
        )
    }
}

@Composable
fun InlineSpinner(
    size: Dp = 17.dp,
    modifier: Modifier = Modifier,
) {
    val infinite = rememberInfiniteTransition(label = "inlineSpin")
    val angle by infinite.animateFloat(
        initialValue = 0f,
        targetValue = 360f,
        animationSpec = infiniteRepeatable(
            animation = tween(650, easing = LinearEasing),
            repeatMode = RepeatMode.Restart,
        ),
        label = "spinDeg",
    )
    androidx.compose.foundation.Canvas(modifier = modifier.size(size).rotate(angle)) {
        val strokeW = 2.dp.toPx()
        drawCircle(color = AuroraColors.Line, style = androidx.compose.ui.graphics.drawscope.Stroke(strokeW))
        drawArc(
            color = AuroraColors.Blue,
            startAngle = -90f,
            sweepAngle = 95f,
            useCenter = false,
            style = androidx.compose.ui.graphics.drawscope.Stroke(strokeW),
        )
    }
}
