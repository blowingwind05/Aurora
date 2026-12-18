// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.AuroraNative.Clipboard
import io.github.blowingwind05.aurora.core.AuroraNative.Clipboard.Action.*
import io.github.blowingwind05.aurora.core.AuroraNative.Clipboard.Event.*
import io.github.blowingwind05.aurora.viewmodel.clipboardPreference
import io.github.blowingwind05.aurora.viewmodel.PhoneClipboard
import io.github.blowingwind05.aurora.viewmodel.StreamClipboardSync
import org.junit.Assert.*
import org.junit.Test

class ClipboardSyncTest {
    @Test fun onlyListenDuringLiveInterval() = kotlinx.coroutines.runBlocking {
        var focused = true
        var reads = 0
        var uploads = 0
        var writes = 0
        var listener: (() -> Unit)? = null
        val phone = object : PhoneClipboard {
            override fun listen(changed: () -> Unit) { listener = changed }
            override fun stop() { listener = null }
            override fun read(): String { reads++; return "new" }
            override fun write(text: String) { writes++ }
        }
        val sync = StreamClipboardSync(this, phone, { focused }, { "old" }, { uploads++; true })
        sync.start()
        kotlinx.coroutines.yield()
        assertEquals(0, reads)
        assertEquals(0, writes)
        val callback = checkNotNull(listener)
        callback()
        kotlinx.coroutines.yield()
        assertEquals(1, uploads)
        focused = false
        callback()
        sync.close()
        focused = true
        callback()
        assertNull(listener)
        assertEquals(1, reads)
        assertEquals(1, uploads)
    }

    @Test fun cancelledNetworkCompletionCannotTouchReplacement() = kotlinx.coroutines.runBlocking {
        var continuation: kotlin.coroutines.Continuation<String>? = null
        val phone = object : PhoneClipboard {
            override fun listen(changed: () -> Unit) {}
            override fun stop() {}
            override fun read() = error("unexpected read")
            override fun write(text: String) = error("late write")
        }
        val sync = StreamClipboardSync(this, phone, { true },
            { kotlin.coroutines.suspendCoroutine<String> { continuation = it } }, { error("unexpected set") })
        sync.start()
        kotlinx.coroutines.yield()
        sync.close()
        checkNotNull(continuation).resumeWith(Result.success("late"))
        kotlinx.coroutines.yield()
    }

    @Test fun freshBaselineAndBothEchoes() = Clipboard().use { c ->
        assertEquals(READ_REMOTE, c.step(ENABLE_FRESH).action)
        assertEquals(IDLE, c.step(REMOTE_READ, "old").action)
        assertEquals(READ_REMOTE, c.step(POLL).action)
        assertEquals(IDLE, c.step(REMOTE_READ, "old").action)
        assertEquals(READ_REMOTE, c.step(POLL).action)
        assertEquals(WRITE_LOCAL, c.step(REMOTE_READ, "电脑").action)
        assertEquals(READ_LOCAL, c.step(LOCAL_CHANGED).action)
        assertEquals(IDLE, c.step(LOCAL_READ, "电脑").action)
        c.step(LOCAL_WRITTEN)
        c.step(LOCAL_CHANGED)
        assertEquals(WRITE_REMOTE, c.step(LOCAL_READ, "手机").action)
        c.step(REMOTE_WRITTEN)
        c.step(POLL)
        assertEquals(IDLE, c.step(REMOTE_READ, "手机").action)
    }

    @Test fun lateReadRetryAndLimits() = Clipboard().use { c ->
        c.step(ENABLE_FRESH)
        c.step(DISABLE)
        assertEquals(IDLE, c.step(REMOTE_READ, "late").action)
        c.step(ENABLE_FRESH)
        assertEquals(2000, c.step(REMOTE_READ, failed = true).retryMs)
        assertEquals(IDLE, c.step(POLL).action)
        assertEquals(READ_REMOTE, c.step(RETRY).action)
        assertEquals(IDLE, c.step(REMOTE_READ, "baseline").action)
        for (text in listOf("", "密".repeat(90000), "x".repeat(262145), "password")) {
            c.step(LOCAL_CHANGED)
            assertEquals(IDLE, c.step(LOCAL_READ, text, concealed = text == "password").action)
        }
        c.step(LOCAL_CHANGED)
        assertEquals(WRITE_REMOTE, c.step(LOCAL_READ, "x".repeat(262144)).action)
        assertEquals(2000, c.step(REMOTE_WRITTEN, failed = true).retryMs)
        assertEquals(READ_LOCAL, c.step(RETRY).action)
    }

    @Test fun disposalAndPreferenceIsolation() {
        val c = Clipboard()
        val task = java.util.concurrent.FutureTask { runCatching { c.step(POLL) }.isFailure }
        Thread(task).start()
        assertTrue(task.get())
        c.close()
        c.close()
        assertThrows(IllegalStateException::class.java) { c.step(POLL) }
        val key = clipboardPreference("a", "b", "c")
        assertNotEquals(key, clipboardPreference("other", "b", "c"))
        assertNotEquals(key, clipboardPreference("a", "other", "c"))
        assertNotEquals(key, clipboardPreference("a", "b", "other"))
    }
}
