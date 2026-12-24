// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import android.content.Context
import android.content.SharedPreferences
import android.graphics.*
import androidx.compose.ui.graphics.toArgb
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import android.media.ExifInterface
import android.net.Uri
import android.provider.OpenableColumns
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.model.WallpaperChoice
import io.github.blowingwind05.aurora.model.WallpaperCrop
import io.github.blowingwind05.aurora.protocol.PrivacyStyle
import java.io.File
import java.util.UUID
import kotlin.math.roundToInt

/** Only generated IDs resolve to files. Picker URIs are never persisted or deleted. */
internal class PrivacyPictures(private val app: Context, private val prefs: SharedPreferences) {
    private val library = File(app.filesDir, "privacy-pictures")
    private val cache = File(app.cacheDir, "privacy-rgb-v1")
    private val idPattern = Regex("custom-[0-9a-f-]{36}")

    private fun source(id: String): File {
        require(id.matches(idPattern))
        return File(library, "$id.png")
    }

    private fun picture(id: String, title: String, width: Int, height: Int): WallpaperChoice =
        WallpaperChoice(id, title, customUri = Uri.fromFile(source(id)).toString(),
            aspect = width.toFloat() / height,
            sample = Integer.highestOneBit(maxOf(1, maxOf(width, height) / 720)))

    fun list(): List<WallpaperChoice> = prefs.getString("picture_ids", null).orEmpty().split(',')
        .filter { it.matches(idPattern) }.mapNotNull { id ->
            val w = prefs.getInt("$id.w", 0)
            val h = prefs.getInt("$id.h", 0)
            if (w > 0 && h > 0) picture(id, prefs.getString(id, null) ?: "我的图片", w, h) else null
        }

    fun framed(host: String, picture: WallpaperChoice): WallpaperChoice {
        val key = "hp_${host}_crop_${picture.id}"
        val crop = WallpaperCrop(prefs.getFloat("$key.scale", 1f),
            prefs.getFloat("$key.x", 0f), prefs.getFloat("$key.y", 0f))
        return picture.copy(crop = crop.bounded(picture.aspect))
    }

    fun selection(host: String, pictures: List<WallpaperChoice>): WallpaperChoice {
        val key = "hp_${host}_wallpaper"
        val id = prefs.getString(key, null)
        pictures.find { it.id == id }?.let { return framed(host, it) }
        // Removing a local copy never changes the host. Keep its identity until the next 204.
        if (id != null && id.matches(idPattern)) return WallpaperChoice(id, "自定义图片")
        return WallpaperChoice.Screensavers.find { it.id == id } ?: WallpaperChoice.Screensavers.first()
    }

    private fun digestKey(host: String, pin: String) = "hp_${host}_privacy_sha256_${pin.lowercase()}"
    fun digest(host: String, pin: String) = prefs.getString(digestKey(host, pin), null)

    fun applied(host: String, pin: String, choice: WallpaperChoice, style: PrivacyStyle) {
        val key = "hp_${host}_wallpaper"
        prefs.edit().putString(key, choice.id).apply {
            if (style is PrivacyStyle.Image) {
                val frame = "hp_${host}_crop_${choice.id}"
                putFloat("$frame.scale", choice.crop.scale)
                putFloat("$frame.x", choice.crop.x)
                putFloat("$frame.y", choice.crop.y)
                putString(digestKey(host, pin), style.digest)
            }
        }.apply()
    }

    fun importBatch(uris: List<Uri>): List<WallpaperChoice> {
        val editor = prefs.edit()
        val batch = uris.mapNotNull { uri ->
            runCatching { importOne(uri, editor) }.getOrNull()
        }
        val ids = batch.map { it.id } + list().map { it.id }
        editor.putString("picture_ids", ids.joinToString(",")).apply()
        return batch
    }

    private fun importOne(uri: Uri, editor: SharedPreferences.Editor): WallpaperChoice {
        require(uri.scheme == "content")
        val resolver = app.contentResolver
        val title = runCatching {
            resolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use {
                if (it.moveToFirst()) it.getString(0)?.take(128) else null
            }
        }.getOrNull()?.takeIf { it.isNotBlank() } ?: "我的图片"
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        resolver.openInputStream(uri)?.use { BitmapFactory.decodeStream(it, null, bounds) }
        require(bounds.outWidth > 0 && bounds.outHeight > 0)
        val orientation = runCatching {
            resolver.openInputStream(uri)?.use { ExifInterface(it).getAttributeInt(ExifInterface.TAG_ORIENTATION, 1) }
        }.getOrNull()
        val options = BitmapFactory.Options().apply {
            inSampleSize = 1
            while (maxOf(bounds.outWidth, bounds.outHeight) / inSampleSize > 4096 ||
                bounds.outWidth.toLong() * bounds.outHeight / inSampleSize / inSampleSize > 9_000_000)
                inSampleSize *= 2
            inPreferredColorSpace = ColorSpace.get(ColorSpace.Named.SRGB)
        }
        val original = requireNotNull(resolver.openInputStream(uri)?.use { BitmapFactory.decodeStream(it, null, options) })
        val matrix = Matrix().apply {
            when (orientation) {
                3, 4 -> setRotate(180f)
                5, 6 -> setRotate(90f)
                7, 8 -> setRotate(-90f)
            }
            if (orientation == 2 || orientation == 4 || orientation == 5 || orientation == 7) postScale(-1f, 1f)
        }
        val id = "custom-" + UUID.randomUUID()
        val file = source(id)
        try {
            library.mkdirs()
            val bitmap = Bitmap.createBitmap(original, 0, 0, original.width, original.height, matrix, true)
            if (bitmap !== original) original.recycle()
            try {
                file.outputStream().buffered().use { check(bitmap.compress(Bitmap.CompressFormat.PNG, 100, it)) }
                editor.putString(id, title).putInt("$id.w", bitmap.width).putInt("$id.h", bitmap.height)
                return picture(id, title, bitmap.width, bitmap.height)
            } finally {
                bitmap.recycle()
            }
        } catch (e: Exception) {
            file.delete()
            throw e
        } finally {
            if (!original.isRecycled) original.recycle()
        }
    }

    fun remove(id: String) {
        val file = source(id)
        if (file.exists() && !file.delete()) return
        File(cache, id).delete()
        val editor = prefs.edit().remove("frame.$id").remove("hash.$id").remove(id).remove("$id.w").remove("$id.h")
        prefs.all.keys.filter { it.contains("_crop_$id.") }.forEach { editor.remove(it) }
        editor
            .putString("picture_ids", list().filterNot { it.id == id }.joinToString(",") { it.id }).apply()
    }

    /** One replaceable encoded frame per private image, keyed by the exact framing. */
    fun prepare(choice: WallpaperChoice): PrivacyStyle {
        if (!choice.isCustom) return PrivacyStyle.Preset(choice.id)
        val file = source(choice.id)
        val encoded = File(cache, choice.id)
        val key = with(choice.crop) { "$scale,$x,$y" }
        if (prefs.getString("frame.${choice.id}", null) == key && encoded.length() in 1L..PrivacyStyle.MAX_BYTES.toLong()) {
            val hit = runCatching { PrivacyStyle.Image(encoded.readBytes()) }.getOrNull()
            if (hit != null && hit.digest == prefs.getString("hash.${choice.id}", null)) return hit
        }
        val bitmap = requireNotNull(BitmapFactory.decodeFile(file.path))
        val image = try { encodeFrame(bitmap, choice.crop, choice.privacyMaxEdge) } finally { bitmap.recycle() }
        runCatching {
            cache.mkdirs()
            encoded.writeBytes(image.png)
            prefs.edit().putString("frame.${choice.id}", key).putString("hash.${choice.id}", image.digest).apply()
        }
        return image
    }
}

internal fun encodeFrame(bitmap: Bitmap, crop: WallpaperCrop, maxWidth: Int): PrivacyStyle.Image {
    val (x, y, w, h) = requireNotNull(AuroraNative.privacyCrop(bitmap.width, bitmap.height,
        crop.scale.toDouble(), crop.x.toDouble(), crop.y.toDouble()))
    val src = Rect(x, y, x + w, y + h)
    // 1920x1080 RGB fits even for incompressible photographs.
    for (limit in listOf(maxWidth, 1920)) {
        val units = minOf(limit / 16, (w / 16f).roundToInt().coerceAtLeast(1))
        val frame = Bitmap.createBitmap(units * 16, units * 9, Bitmap.Config.ARGB_8888)
        try {
            frame.eraseColor(AuroraColors.PictureMatte.toArgb())
            Canvas(frame).drawBitmap(bitmap, src, Rect(0, 0, frame.width, frame.height), Paint(Paint.FILTER_BITMAP_FLAG))
            val png = encodePrivacyRgb(frame.width, frame.height) { row, pixels ->
                frame.getPixels(pixels, 0, frame.width, 0, row, frame.width, 1)
            }
            if (png.size <= PrivacyStyle.MAX_BYTES) return PrivacyStyle.Image(png)
        } finally {
            frame.recycle()
        }
    }
    error("Oversized privacy frame")
}
