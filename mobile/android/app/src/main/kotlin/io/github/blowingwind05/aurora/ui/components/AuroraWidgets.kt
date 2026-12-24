// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.components

import android.graphics.Paint
import android.graphics.Rect
import android.graphics.Typeface
import android.os.Build
import androidx.compose.ui.draw.drawWithCache
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.graphics.toArgb
import android.graphics.BitmapFactory
import android.graphics.Bitmap
import androidx.compose.ui.graphics.asAndroidBitmap
import io.github.blowingwind05.aurora.model.displayHash
import io.github.blowingwind05.aurora.protocol.readCoverBytes
import io.github.blowingwind05.aurora.viewmodel.decodeCover
import java.io.File
import java.net.URL
import javax.net.ssl.HttpsURLConnection
import java.io.ByteArrayOutputStream
import android.net.Uri
import android.util.LruCache
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

private val bitmapCache = object : LruCache<String, ImageBitmap>(24) {}

@Composable
fun AuroraWallpaperImage(
    wallpaperIdOrAsset: String,
    customUri: String? = null,
    contentDescription: String? = null,
    contentScale: ContentScale = ContentScale.Crop,
    modifier: Modifier = Modifier,
    desktopCoverKey: String? = null,
    sampleSize: Int = 1,
) {
    val context = LocalContext.current
    val sourceKey = desktopCoverKey?.let { "desktop:$it" } ?: customUri ?: wallpaperIdOrAsset
    val cacheKey = if (sampleSize == 1) sourceKey else "sample:$sampleSize:$sourceKey"
    var bitmap by remember(cacheKey) { mutableStateOf(bitmapCache.get(cacheKey)) }

    LaunchedEffect(cacheKey) {
        if (bitmap != null) return@LaunchedEffect
        val loaded = withContext(Dispatchers.IO) {
            runCatching {
                // Resolve the paired JPEG before considering any preset, including after an upgrade.
                if (desktopCoverKey != null && desktopCoverKey.matches(Regex("[A-F0-9]{64}"))) {
                    val file = File(context.cacheDir, "desktop-covers/$desktopCoverKey.jpg")
                    val image = readCoverBytes(file)?.let(::decodeCover)?.asImageBitmap()
                    if (image != null) {
                        bitmapCache.put(cacheKey, image)
                        return@runCatching image
                    }
                }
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
                val options = BitmapFactory.Options().apply { inSampleSize = sampleSize }
                stream?.use { BitmapFactory.decodeStream(it, null, options)?.asImageBitmap() }
            }.getOrNull()
        }
        if (loaded != null) {
            if (desktopCoverKey == null) bitmapCache.put(cacheKey, loaded)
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

private fun accountAvatar(url: String): ImageBitmap? {
    if (url.length !in 1..2048) return null
    val target = URL(url)
    if (target.protocol != "https" || target.userInfo != null || target.port != -1 || target.ref != null) return null
    when (target.host) {
        "avatars.githubusercontent.com" -> if (!target.path.matches(Regex("/u/[0-9]+")) ||
            (target.query != null && target.query != "v=4")) return null
        "lh3.googleusercontent.com", "lh4.googleusercontent.com" -> if (target.query != null) return null
        else -> return null
    }
    val connection = target.openConnection() as HttpsURLConnection
    try {
        connection.instanceFollowRedirects = false
        connection.connectTimeout = 4000
        connection.readTimeout = 5000
        val limit = 2 * 1024 * 1024
        if (connection.responseCode != 200 || connection.contentLengthLong > limit) return null
        val bytes = connection.inputStream.use { input ->
            val buffer = ByteArray(8192)
            val output = ByteArrayOutputStream()
            while (true) {
                val count = input.read(buffer)
                if (count < 0) break
                if (output.size() + count > limit) return null
                output.write(buffer, 0, count)
            }
            output.toByteArray()
        }
        val opts = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(bytes, 0, bytes.size, opts)
        if (opts.outWidth !in 1..4096 || opts.outHeight !in 1..4096) return null
        opts.inJustDecodeBounds = false
        while (maxOf(opts.outWidth, opts.outHeight) / opts.inSampleSize.coerceAtLeast(1) > 256)
            opts.inSampleSize = opts.inSampleSize.coerceAtLeast(1) * 2
        return BitmapFactory.decodeByteArray(bytes, 0, bytes.size, opts)?.asImageBitmap()
    } finally {
        connection.disconnect()
    }
}

@Composable
fun AuroraAvatar(
    initial: String,
    size: Dp = 44.dp,
    fontSize: TextUnit = 15.sp,
    modifier: Modifier = Modifier,
    avatarUrl: String = "",
    cachedKey: String = "",
) {
    val context = LocalContext.current
    val hash = remember(avatarUrl, cachedKey) {
        if (avatarUrl.isNotEmpty()) displayHash(avatarUrl) else cachedKey
    }
    val key = "avatar:$hash"
    val file = remember(hash) {
        hash.takeIf { it.matches(Regex("[a-f0-9]{64}")) }?.let { File(context.cacheDir, "avatar-$it.png") }
    }
    var photo by remember(key) { mutableStateOf(bitmapCache.get(key) ?: runCatching {
        file?.takeIf { it.length() in 1L..524288L }?.let {
            BitmapFactory.decodeFile(it.path)?.asImageBitmap()?.also { image -> bitmapCache.put(key, image) }
        }
    }.getOrNull()) }
    LaunchedEffect(key, avatarUrl) {
        if (photo == null && avatarUrl.isNotEmpty()) {
            val loaded = withContext(Dispatchers.IO) { runCatching { accountAvatar(avatarUrl) }.getOrNull() }
            if (loaded != null) {
                bitmapCache.put(key, loaded)
                photo = loaded
                withContext(Dispatchers.IO) {
                    runCatching {
                        file?.outputStream()?.use { loaded.asAndroidBitmap().compress(Bitmap.CompressFormat.PNG, 100, it) }
                    }
                }
            }
        }
    }
    Box(
        contentAlignment = Alignment.Center,
        modifier = modifier
            .size(size)
            .clip(CircleShape)
            .background(AuroraColors.AvatarBg),
    ) {
        val image = photo
        if (image != null) {
            Image(image, contentDescription = null, modifier = Modifier.size(size), contentScale = ContentScale.Crop)
        } else {
            // Center the ink, not the line box (Latin and CJK have different bearings).
            val letter = initial.take(1)
            Box(Modifier.size(size).semantics { contentDescription = letter }.drawWithCache {
                val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
                    color = AuroraColors.StrongBlue.toArgb()
                    textSize = fontSize.toPx().coerceAtMost(this@drawWithCache.size.minDimension * 0.8f)
                    typeface = if (Build.VERSION.SDK_INT >= 28) Typeface.create(Typeface.DEFAULT, 600, false)
                        else Typeface.create("sans-serif-medium", Typeface.NORMAL)
                }
                val bounds = Rect()
                paint.getTextBounds(letter, 0, letter.length, bounds)
                onDrawBehind {
                    drawContext.canvas.nativeCanvas.drawText(
                        letter, center.x - bounds.exactCenterX(), center.y - bounds.exactCenterY(), paint,
                    )
                }
            })
        }
    }
}

@Composable
fun AuroraSwitch(
    checked: Boolean,
    onCheckedChange: ((Boolean) -> Unit)?,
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
            .then(
                if (onCheckedChange == null) Modifier
                else Modifier.toggleable(checked, role = Role.Switch, onValueChange = onCheckedChange)
            ),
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
fun AuroraIconButton(
    kind: AuroraIconKind,
    label: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    Box(
        modifier.size(44.dp).clip(RoundedCornerShape(8.dp))
            .semantics { contentDescription = label }
            .clickable(role = Role.Button, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        AuroraIcon(kind, AuroraColors.Muted, size = if (kind == AuroraIconKind.Copy) 15.dp else 18.dp)
    }
}

@Composable
fun SpinningRefreshButton(
    refreshing: Boolean,
    contentDescription: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    if (!refreshing) {
        AuroraIconButton(AuroraIconKind.Refresh, contentDescription, onClick, modifier)
        return
    }
    Box(
        contentAlignment = Alignment.Center,
        modifier = modifier
            .size(44.dp)
            .clip(RoundedCornerShape(8.dp))
            .semantics { this.contentDescription = contentDescription; stateDescription = "正在刷新" }
            .clickable(enabled = !refreshing, role = Role.Button, onClick = onClick),
    ) {
        InlineSpinner(size = 20.dp)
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
    leadingTint: androidx.compose.ui.graphics.Color = AuroraColors.Muted,
    valueText: String? = null,
    showChevron: Boolean = false,
    destructive: Boolean = false,
    enabled: Boolean = true,
    minHeight: Dp = 44.dp,
    labelColor: androidx.compose.ui.graphics.Color = AuroraColors.Ink,
    loading: Boolean = false,
    valueColor: androidx.compose.ui.graphics.Color = AuroraColors.Muted,
    valueFontSize: TextUnit = 13.sp,
    onClick: () -> Unit,
) {
    val textColor = when {
        !enabled -> AuroraColors.DisabledText
        destructive -> AuroraColors.DestructiveRowText
        else -> labelColor
    }
    Row(
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(if (minHeight == 51.dp) 12.dp else 9.dp),
        modifier = modifier
            .fillMaxWidth()
            .heightIn(min = minHeight)
            .clip(RoundedCornerShape(6.dp))
            .clickable(enabled = enabled, role = Role.Button, onClick = onClick)
            .padding(horizontal = if (minHeight == 51.dp) 11.dp else 8.dp, vertical = 6.dp),
    ) {
        if (loading) {
            InlineSpinner(18.dp)
        } else if (leadingIcon != null) {
            AuroraIcon(
                kind = leadingIcon,
                tint = if (!enabled) AuroraColors.DisabledText else if (destructive) AuroraColors.DestructiveRowText else leadingTint,
                size = 18.dp,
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
                color = valueColor,
                fontSize = valueFontSize,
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
            .selectable(selected, role = Role.RadioButton, onClick = onClick)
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
    login: Boolean = false,
) {
    Button(
        onClick = onClick,
        enabled = enabled,
        shape = RoundedCornerShape(8.dp),
        contentPadding = PaddingValues(horizontal = 14.dp, vertical = 0.dp),
        colors = ButtonDefaults.buttonColors(
            containerColor = if (login) AuroraColors.LoginFill else AuroraColors.PrimarySolid,
            contentColor = AuroraColors.OnPrimary,
            disabledContainerColor = if (login) AuroraColors.LoginDisabled else AuroraColors.PrimaryDisabled,
            disabledContentColor = AuroraColors.OnPrimaryDisabled,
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
    enabled: Boolean = true,
) {
    Button(
        onClick = onClick,
        enabled = enabled,
        shape = RoundedCornerShape(8.dp),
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
        shape = RoundedCornerShape(8.dp),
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

@Composable
fun AuroraToastPill(
    message: String,
    modifier: Modifier = Modifier,
) {
    Box(
        modifier = modifier
            .clip(RoundedCornerShape(10.dp))
            .semantics { liveRegion = LiveRegionMode.Polite }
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
