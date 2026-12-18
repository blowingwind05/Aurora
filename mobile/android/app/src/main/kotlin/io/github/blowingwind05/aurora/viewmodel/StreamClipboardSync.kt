// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import android.content.ClipData
import android.content.ClipDescription
import android.content.ClipboardManager
import io.github.blowingwind05.aurora.core.AuroraNative.Clipboard
import io.github.blowingwind05.aurora.core.AuroraNative.Clipboard.Action
import io.github.blowingwind05.aurora.core.AuroraNative.Clipboard.Event
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

internal fun clipboardPreference(account: String, uuid: String, pin: String): String =
    "clipboard_${account.length}:$account:${uuid.lowercase()}:${pin.lowercase()}"

private fun ClipDescription.allowedText(): Boolean {
    val flags = extras
    return hasMimeType(ClipDescription.MIMETYPE_TEXT_PLAIN) &&
        flags?.getBoolean("android.content.extra.IS_SENSITIVE") != true &&
        flags?.getBoolean("android.content.extra.IS_PASSWORD") != true &&
        flags?.getBoolean("android.content.extra.PASSWORD") != true
}

private fun ClipboardManager.plainClipboardText(since: Long): String? = runCatching {
    fun ClipDescription.allowed() = allowedText() && timestamp > since && label?.toString() != "Aurora Remote Clipboard"
    if (primaryClipDescription?.allowed() != true) return null
    val clip = primaryClip ?: return null
    if (clip.itemCount != 1 || !clip.description.allowed()) return null
    val item = clip.getItemAt(0)
    if (item.uri != null || item.intent != null) return null
    val text = item.text ?: return null
    if (text.length !in 1..Clipboard.MAX_BYTES) return null
    text.toString().takeIf { '\u0000' !in it && it.encodeToByteArray().size <= Clipboard.MAX_BYTES }
}.getOrNull()

internal interface PhoneClipboard {
    fun listen(changed: () -> Unit)
    fun stop()
    fun read(): String?
    fun write(text: String)
}

internal class AndroidClipboard(private val manager: ClipboardManager) : PhoneClipboard {
    private var listener: ClipboardManager.OnPrimaryClipChangedListener? = null
    private val since = System.currentTimeMillis()

    override fun listen(changed: () -> Unit) {
        val callback = ClipboardManager.OnPrimaryClipChangedListener { changed() }
        listener = callback
        manager.addPrimaryClipChangedListener(callback)
    }

    override fun stop() {
        listener?.let { manager.removePrimaryClipChangedListener(it) }
        listener = null
    }

    override fun read() = manager.plainClipboardText(since)

    override fun write(text: String) {
        manager.setPrimaryClip(ClipData.newPlainText("Aurora Remote Clipboard", text))
    }
}

// One foreground interval owns one native state. Listener, timers, completions and
// disposal all run on Main. Only the companion client dispatches socket IO.
internal class StreamClipboardSync(
    parent: CoroutineScope,
    private val phone: PhoneClipboard,
    private val current: () -> Boolean,
    private val get: suspend () -> String?,
    private val set: suspend (String) -> Boolean,
) : AutoCloseable {
    private val job = Job(parent.coroutineContext[Job])
    private val scope = CoroutineScope(parent.coroutineContext + job)
    private val machine = Clipboard()

    private var closed = false

    fun start() {
        phone.listen { event(Event.LOCAL_CHANGED) }
        event(Event.ENABLE_FRESH)
        scope.launch {
            while (job.isActive) {
                delay(Clipboard.POLL_MS)
                event(Event.POLL)
            }
        }
    }

    override fun close() {
        if (closed) return
        closed = true
        job.cancel()
        runCatching { phone.stop() }
        machine.step(Event.DISABLE)
        machine.close()
    }

    private suspend fun <T> request(block: suspend () -> T): T? = try {
        if (job.isActive && current()) block() else null
    } catch (cancel: CancellationException) {
        throw cancel
    } catch (_: Exception) {
        null
    }

    private fun event(type: Event, text: String? = null, failed: Boolean = false) {
        if (closed || !job.isActive || !current()) return
        val result = machine.step(type, text, concealed = type == Event.LOCAL_READ && text == null, failed = failed)
        if (result.retryMs > 0) scope.launch {
            delay(result.retryMs.toLong())
            event(Event.RETRY)
        }
        when (result.action) {
            Action.IDLE -> Unit
            Action.READ_LOCAL -> event(Event.LOCAL_READ, phone.read())
            Action.READ_REMOTE -> scope.launch {
                val remote = request(get)
                event(Event.REMOTE_READ, remote, failed = remote == null)
            }
            Action.WRITE_LOCAL -> {
                val written = runCatching {
                    phone.write(checkNotNull(text))
                }.isSuccess
                event(Event.LOCAL_WRITTEN, failed = !written)
                if (!written) close() // Do not repeatedly ask a denying OS.
            }
            Action.WRITE_REMOTE -> scope.launch {
                val sent = request { set(checkNotNull(text)) }
                event(Event.REMOTE_WRITTEN, failed = sent != true)
            }
        }
    }
}
