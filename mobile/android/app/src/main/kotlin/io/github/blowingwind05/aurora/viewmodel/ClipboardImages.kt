// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import android.content.ClipData
import android.content.ClipDescription
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.net.Uri
import android.os.ParcelFileDescriptor
import androidx.core.content.FileProvider
import io.github.blowingwind05.aurora.core.AuroraNative.Clipboard.imageSize
import io.github.blowingwind05.aurora.core.ClipContent
import io.github.blowingwind05.aurora.core.MAX_PNG
import io.github.blowingwind05.aurora.protocol.LocalClipboard
import java.io.ByteArrayOutputStream
import java.io.File
import java.util.UUID
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

class ClipboardImageProvider : FileProvider() {
    override fun openFile(uri: Uri, mode: String): ParcelFileDescriptor {
        if (mode != "r") throw SecurityException("Read only")
        return super.openFile(uri, mode) ?: throw java.io.FileNotFoundException("Clipboard image unavailable")
    }

    override fun delete(uri: Uri, selection: String?, selectionArgs: Array<out String>?): Int =
        throw SecurityException("Read only")
}

private class LimitedBytes : ByteArrayOutputStream() {
    override fun write(b: ByteArray, off: Int, len: Int) {
        require(len <= MAX_PNG - size())
        super.write(b, off, len)
    }
    override fun write(b: Int) {
        require(size() < MAX_PNG)
        super.write(b)
    }
}

private fun decode(bytes: ByteArray, png: Boolean): Bitmap {
    val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
    BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
    require(imageSize(bounds.outWidth, bounds.outHeight))
    if (png) require(bounds.outMimeType == "image/png")
    return requireNotNull(BitmapFactory.decodeByteArray(bytes, 0, bytes.size))
}

private fun encode(context: Context, uri: Uri): ByteArray {
    val resolver = context.contentResolver
    require(uri.scheme == "content" && uri.authority != context.packageName + ".clipboard")
    require(resolver.getType(uri)?.startsWith("image/") == true)
    // Freeze the source so a provider cannot change dimensions after the bounds check.
    val source = LimitedBytes()
    requireNotNull(resolver.openInputStream(uri)).use { it.copyTo(source) }
    val bitmap = decode(source.toByteArray(), false)
    try {
        require(imageSize(bitmap.width, bitmap.height))
        val out = LimitedBytes()
        check(bitmap.compress(Bitmap.CompressFormat.PNG, 100, out))
        return out.toByteArray()
    } finally {
        bitmap.recycle()
    }
}

private suspend fun <T> clipboardAttempt(block: suspend () -> T): T? = try {
    block()
} catch (cancel: CancellationException) {
    throw cancel
} catch (_: Exception) {
    null
} catch (_: OutOfMemoryError) {
    null
}

internal class ForegroundClipboard(
    private val context: Context,
    private val manager: ClipboardManager,
    private val current: () -> Boolean,
) : LocalClipboard {
    override val revisions = Channel<Long>(Channel.CONFLATED)
    private val since = System.currentTimeMillis()
    private var stamp = manager.primaryClipDescription?.timestamp
    @Volatile override var revision = 0L
        private set

    private val listener = ClipboardManager.OnPrimaryClipChangedListener {
        if (current()) {
            val description = runCatching { manager.primaryClipDescription }.getOrNull()
            val previous = stamp
            stamp = description?.timestamp
            // Android may send another notification after text classification.
            if (stamp != previous && description?.label?.toString() != REMOTE_CLIP) revisions.trySend(++revision)
        }
    }

    fun start() {
        manager.addPrimaryClipChangedListener(listener)
        listener.onPrimaryClipChanged()
    }
    fun stop() = manager.removePrimaryClipChangedListener(listener)

    private fun unchanged(expected: Long) = current() && revision == expected &&
        manager.primaryClipDescription?.timestamp == stamp

    override suspend fun read(revision: Long): ClipContent? =
        clipboardAttempt {
            val clip = withContext(Dispatchers.Main.immediate) {
                require(unchanged(revision))
                val desc = requireNotNull(manager.primaryClipDescription)
                require(desc.shareable() && desc.timestamp > since)
                requireNotNull(manager.primaryClip).also {
                    require(it.itemCount == 1 && it.description.shareable() && it.description.timestamp == stamp)
                }
            }
            val item = clip.getItemAt(0)
            require(item.intent == null)
            val uri = item.uri
            val content = if (uri != null) {
                require(clip.description.hasMimeType("image/*"))
                ClipContent.Png(encode(context, uri))
            } else {
                require(clip.description.hasMimeType(ClipDescription.MIMETYPE_TEXT_PLAIN))
                val text = requireNotNull(item.text)
                require(text.length in 1..(256 shl 10))
                ClipContent.Text(text.toString())
            }
            if (withContext(Dispatchers.Main.immediate) { unchanged(revision) }) content else null
        }

    override suspend fun apply(revision: Long, content: ClipContent): Boolean {
        var pending: File? = null
        try {
            return clipboardAttempt {
                val clip = when (content) {
                    is ClipContent.Text -> ClipData.newPlainText(REMOTE_CLIP, content.value)
                    is ClipContent.Png -> {
                        val bytes = content.bytes
                        decode(bytes, true).recycle()
                        val directory = File(context.cacheDir, "clipboard-images")
                        directory.mkdirs()
                        val file = File(directory, UUID.randomUUID().toString() + ".png")
                        pending = file
                        file.writeBytes(bytes)
                        val uri = FileProvider.getUriForFile(context, context.packageName + ".clipboard", file)
                        ClipData(REMOTE_CLIP, arrayOf("image/png"), ClipData.Item(uri))
                    }
                }
                val file = pending
                withContext(Dispatchers.Main.immediate) {
                    require(unchanged(revision))
                    manager.setPrimaryClip(clip)
                    val result = requireNotNull(manager.primaryClipDescription)
                    require(result.label?.toString() == REMOTE_CLIP)
                    stamp = result.timestamp
                    pending = null
                }
                file?.parentFile?.listFiles()?.forEach {
                    if (it != file && it.lastModified() < file.lastModified()) it.delete()
                }
                true
            } ?: false
        } finally {
            pending?.delete()
        }
    }
}
