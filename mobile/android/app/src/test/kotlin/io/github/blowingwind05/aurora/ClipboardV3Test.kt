// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.*
import io.github.blowingwind05.aurora.protocol.*
import java.util.UUID
import kotlinx.coroutines.*
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.test.*
import kotlinx.serialization.json.*
import org.junit.Assert.*
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ClipboardV3Test {
    private val id = UUID.randomUUID().toString()

    @Test fun sharedOfferLimitsAndWireFields() {
        val text = "é".repeat(128 * 1024)
        val offer = ClipOffer.local(ClipContent.Text(text)).params().getValue("offer").jsonObject
        assertEquals(setOf("id", "kind", "size", "text"), offer.keys)
        assertEquals(262144, ClipOffer.remote(offer).size)
        assertEquals(text, ClipOffer.remote(offer).text)
        assertThrows(IllegalArgumentException::class.java) { ClipOffer.local(ClipContent.Text(text + "!")) }
        val png = ClipOffer.local(ClipContent.Png(byteArrayOf(1))).params().getValue("offer").jsonObject
        assertEquals(setOf("id", "kind", "size"), png.keys)
        assertNull(ClipOffer.remote(png).text)
        assertTrue(AuroraNative.Clipboard.imageSize(8192, 4096))
        assertFalse(AuroraNative.Clipboard.imageSize(8192, 4097))
        assertFalse(AuroraNative.Clipboard.imageSize(16385, 1))
        assertTrue(AuroraNative.Clipboard.validOffer(2, MAX_PNG.toLong(), -1))
        for (bad in listOf(
            """{"kind":"png","size":33554433}""", """{"kind":"png","size":1,"text":""}""",
            """{"kind":"text","size":1,"text":"é"}""", """{"kind":"text","size":1}""",
            """{"kind":"files","size":1}""", """{"kind":"png","size":1,"inline":"AA=="}""",
        )) {
            val fields = Json.parseToJsonElement(bad).jsonObject
            assertThrows(IllegalArgumentException::class.java) {
                ClipOffer.remote(JsonObject(fields + ("id" to JsonPrimitive(id))))
            }
        }
        assertThrows(IllegalArgumentException::class.java) { clipId("1-1-1-1-1") }
    }

    private class Fake : ClipboardLink, LocalClipboard {
        override val incoming = Channel<JsonObject>(16)
        override val revisions = Channel<Long>(Channel.CONFLATED)
        override var revision = 0L
        val sent = mutableListOf<JsonObject>()
        var pings = 0
        var reads = 0
        var applied: ClipContent? = null
        var downloaded = CompletableDeferred<ByteArray>()
        var cancelled = false
        var uploaded: ByteArray? = null
        val bytes = byteArrayOf(1, 2, 3)
        override suspend fun ping() { pings++ }
        override suspend fun send(params: JsonObject) { sent.add(params) }
        override suspend fun download(id: String, size: Int): ByteArray =
            try { downloaded.await() } finally { cancelled = !currentCoroutineContext().isActive }
        override suspend fun upload(id: String, bytes: ByteArray) { uploaded = bytes }
        override suspend fun read(revision: Long): ClipContent {
            reads++
            return ClipContent.Png(bytes)
        }
        override suspend fun apply(revision: Long, content: ClipContent): Boolean {
            applied = content
            return true
        }
        fun push(fields: String) {
            val params = Json.parseToJsonElement(fields).jsonObject
            incoming.trySend(JsonObject(params + ("ok" to JsonPrimitive(true)))).getOrThrow()
        }
    }

    @Test fun noBaselineReadIdlePingAndPullOnlyUpload() = runTest {
        val f = Fake()
        val job = launch { f.sync(f) }
        advanceTimeBy(20_000)
        assertEquals(0, f.pings)
        runCurrent()
        assertEquals(1, f.pings)
        assertEquals(0, f.reads)
        assertTrue(f.sent.isEmpty())
        f.revisions.send(++f.revision)
        runCurrent()
        val offer = f.sent.single().getValue("offer").jsonObject
        assertNull(f.uploaded)
        f.push("""{"pull":${offer["id"]}}""")
        runCurrent()
        assertArrayEquals(f.bytes, f.uploaded)
        job.cancelAndJoin()
    }

    @Test fun cancelSupersedesImageAndRejectsFiles() = runTest {
        val f = Fake()
        val job = launch { f.sync(f) }
        f.push("""{"offer":{"id":"$id","kind":"png","size":3}}""")
        runCurrent()
        assertTrue(f.sent.isEmpty())
        f.push("""{"cancel":true,"offer":{"id":"$id","kind":"files","size":3,"entries":[]}}""")
        runCurrent()
        assertTrue(f.cancelled)
        assertNull(f.applied)
        assertEquals(JsonPrimitive(id), f.sent.single()["reject"])
        job.cancelAndJoin()
    }

    @Test fun localCopyCancelsDownloadAndIgnoresLatePull() = runTest {
        val f = Fake()
        val job = launch { f.sync(f) }
        f.push("""{"offer":{"id":"$id","kind":"png","size":3}}""")
        runCurrent()
        f.revisions.send(++f.revision)
        runCurrent()
        assertTrue(f.cancelled)
        assertEquals(JsonPrimitive(true), f.sent.first()["cancel"])
        assertTrue("offer" in f.sent.last())
        f.downloaded.complete(f.bytes)
        f.push("""{"pull":"$id"}""")
        runCurrent()
        assertNull(f.applied)
        assertNull(f.uploaded)
        job.cancelAndJoin()
    }

    @Test fun textNotificationWritesBeforeAcknowledging() = runTest {
        val f = Fake()
        val job = launch { f.sync(f) }
        f.push("""{"offer":{"id":"$id","kind":"text","size":5,"text":"hello"}}""")
        runCurrent()
        assertEquals("hello", (f.applied as ClipContent.Text).value)
        assertEquals(JsonPrimitive(id), f.sent.single()["applied"])
        job.cancelAndJoin()
    }

    @Test fun acknowledgeOnlyAfterApplyAndRecoverFromFailedTransfer() = runTest {
        val f = Fake()
        val job = launch { f.sync(f) }
        f.push("""{"offer":{"id":"$id","kind":"png","size":3}}""")
        runCurrent()
        f.downloaded.completeExceptionally(java.io.IOException())
        runCurrent()
        assertEquals(JsonPrimitive(id), f.sent.single()["reject"])
        f.downloaded = CompletableDeferred()
        f.push("""{"offer":{"id":"$id","kind":"png","size":3}}""")
        runCurrent()
        assertNull(f.applied)
        f.downloaded.complete(f.bytes)
        runCurrent()
        assertArrayEquals(f.bytes, (f.applied as ClipContent.Png).bytes)
        assertEquals(JsonPrimitive(id), f.sent.last()["applied"])
        job.cancelAndJoin()
    }
}
