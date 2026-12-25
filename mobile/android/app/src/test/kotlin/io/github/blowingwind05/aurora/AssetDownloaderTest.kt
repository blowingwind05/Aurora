// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.update

import io.github.blowingwind05.aurora.diagnostics.TraceArchive
import io.github.blowingwind05.aurora.diagnostics.TraceFields
import io.github.blowingwind05.aurora.network.AuroraUpdateChecker
import java.io.IOException
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.runBlocking
import okhttp3.Call
import okhttp3.Protocol
import okhttp3.Response
import okhttp3.ResponseBody.Companion.asResponseBody
import okio.Buffer
import okio.Source
import okio.Timeout
import okio.buffer
import org.junit.Assert.*
import org.junit.Test

class AssetDownloaderTest {
    private val github = AuroraUpdateChecker.GITHUB_DOWNLOAD
    private val cnb = AuroraUpdateChecker.CNB_DOWNLOAD
    private val path = "v0.8.3/Aurora-Android-0.8.3.apk"

    // Stop one stream just short of the threshold, even though its headers arrived first.
    private fun race(size: Int, slowBytes: Int, failWinner: Boolean = false, awaitTimeout: Boolean = false,
        range: String? = null, patch: Boolean = false, corrupt: Boolean = false,
        cleanEof: Boolean = false, badLength: Boolean = false,
    ) {
        val calls = CopyOnWriteArrayList<Call>()
        val timeouts = java.util.concurrent.ConcurrentHashMap<String, Int>()
        val expected = ByteArray(size) { it.toByte() }
        val hash = java.security.MessageDigest.getInstance("SHA-256").apply { update(expected) }.hexDigest()
        val asset = if (patch) "v0.8.3/Aurora-Android-0.8.2-to-0.8.3.apk.zst" else path
        val delta = if (patch) AuroraUpdateChecker.PatchInfo("0.8.2", size.toLong(), cnb + asset, hash, hash) else null
        val release = AuroraUpdateChecker.ReleaseInfo("0.8.3", "", size.toLong(), cnb + path, hash, delta)
        val stalled = CountDownLatch(1)
        val client = AuroraUpdateChecker.updateClient(true).readTimeout(10, TimeUnit.SECONDS)
            .addInterceptor { chain ->
                val call = chain.call()
                calls.add(call)
                val host = call.request().url.host
                timeouts[host] = chain.readTimeoutMillis()
                val slow = host == "github.com" && calls.count { it.request().url.host == host } == 1
                if (call.request().header("Range") != null && range != null) {
                    val tail = expected.copyOfRange(65536, size)
                    if (corrupt) tail[0]++
                    return@addInterceptor Response.Builder().request(chain.request()).protocol(Protocol.HTTP_1_1)
                        .code(206).message("partial").apply { if (range.isNotEmpty()) header("Content-Range", range) }
                        .body(Buffer().write(tail).asResponseBody(contentLength = if (badLength) 1L else tail.size.toLong()))
                        .build()
                }
                val source = object : Source {
                    var offset = 0
                    override fun timeout() = Timeout.NONE
                    override fun close() = Unit
                    override fun read(sink: Buffer, byteCount: Long): Long {
                        if (slow && offset == slowBytes) {
                            stalled.countDown()
                            while (!call.isCanceled()) Thread.sleep(5)
                            throw IOException("cancelled")
                        }
                        if (!slow && offset == 0) {
                            if (!stalled.await(2, TimeUnit.SECONDS)) throw IOException("serial requests")
                            if (awaitTimeout) {
                                val other = calls.single { it.request().url.host == "github.com" }
                                repeat(200) { if (!other.isCanceled()) Thread.sleep(5) }
                                if (!other.isCanceled()) throw IOException("first byte timeout missing")
                            }
                        }
                        if (host == "cnb.cool" && failWinner && offset >= 65536) {
                            if (cleanEof) return -1
                            throw IOException("reset")
                        }
                        if (offset == size) return -1
                        val count = minOf(byteCount.toInt(), (if (slow) slowBytes else size) - offset)
                        sink.write(expected, offset, count)
                        offset += count
                        return count.toLong()
                    }
                }
                Response.Builder().request(chain.request()).protocol(Protocol.HTTP_1_1).code(200)
                    .message("test").body(source.buffer().asResponseBody(contentLength = size.toLong())).build()
            }.build()
        val consumed = java.io.ByteArrayOutputStream()
        val transfer = ApkTransfer(size.toLong(), hash)
        val offsets = mutableListOf<Long>()
        val events = mutableListOf<String>()
        try {
            runBlocking {
                val downloader = AssetDownloader(client, if (awaitTimeout) 100 else 2000) { step, fields ->
                    events += step + TraceFields.encode(fields)
                }
                if (patch) {
                    withVerifiedPatch(temp.root, release, {}, {}, downloader::fetch) { consumed.write(it.readBytes()) }
                } else {
                    downloader.fetch(release, {}) { input ->
                        assertTrue(calls.first { it.request().url.host == "github.com" }.isCanceled())
                        offsets.add(input.resumeOffset)
                        if (input.resumeOffset == 0L) consumed.reset()
                        transfer.copy(input, consumed, {}) {}
                    }
                }
            }
        } catch (error: InvalidApk) {
            assertFalse(events.any { it.startsWith("downloaded") })
            assertTrue(events.last().contains("source=github"))
            throw error
        }
        val exported = java.io.ByteArrayOutputStream()
        val archive = TraceArchive(temp.root)
        archive.append(events.map { "update.$it" })
        archive.export(exported, "")
        archive.clear()
        val done = exported.toString("UTF-8").lineSequence()
            .single { it.startsWith("update.downloaded ") }.removePrefix("update.")
        val kind = if (patch) "patch" else "apk"
        val winner = if (failWinner) "github" else "cnb"
        assertTrue(done.startsWith("downloaded asset=$kind source=$winner bytes=$size "))
        val total = done.substringAfter(" ms=").substringBefore(" ").toLong()
        assertTrue(done.substringAfter(" attemptMs=").substringBefore(" ").toLong() in 0..total)
        assertFalse(events.any { it.contains("https") || it.contains("unknown") })
        if (failWinner) {
            val cause = if (cleanEof) "EOFException" else "IOException"
            assertTrue(events.single { it.startsWith("switch ") }
                .contains("from=cnb to=github offset=65536 cause=$cause ms="))
            assertTrue(done.endsWith("requestedOffset=65536 offset=" + if (range == null) 0 else 65536))
            assertEquals("bytes=65536-", calls.last().request().header("Range"))
            if (!patch) assertEquals(listOf(0L, if (range == null) 0L else 65536L), offsets)
        }
        assertArrayEquals(expected, consumed.toByteArray())
        assertEquals(mapOf("github.com" to 4000, "cnb.cool" to 10000), timeouts)
        assertEquals(if (failWinner) 3 else 2, calls.size)
        assertEquals(setOf(github + asset, cnb + asset), calls.map { it.request().url.toString() }.toSet())
        if (failWinner) assertEquals(github + asset, calls.last().request().url.toString())
    }

    @get:org.junit.Rule val temp = org.junit.rules.TemporaryFolder()

    @Test fun resumesApkAndPatchAndRestartsPatchOn200() {
        race(100000, 42, true, range = "bytes 65536-99999/100000")
        race(100000, 42, true, range = "bytes 65536-99999/100000", patch = true, cleanEof = true)
        race(100000, 42, true, patch = true)
        assertTrue(temp.root.listFiles()!!.isEmpty())
    }

    @Test fun rejectsMissingOrWrongRangeAndCorruption() {
        for (range in listOf("", "bytes 0-99999/100000", "bytes 65536-99998/100000", "bytes 65536-99999/100001")) {
            assertThrows(InvalidApk::class.java) { race(100000, 42, true, range = range) }
        }
        val valid = "bytes 65536-99999/100000"
        assertThrows(InvalidApk::class.java) { race(100000, 42, true, range = valid, badLength = true) }
        assertThrows(InvalidApk::class.java) { race(100000, 42, true, range = valid, corrupt = true, patch = true) }
        assertTrue(temp.root.listFiles()!!.isEmpty())
    }

    @Test fun keepsBufferedPrefixAndContinuesSameResponse() = race(100000, 65535)
    @Test fun smallFileRequiresEveryByte() = race(321, 320)
    @Test fun retriesSameFileOnResetAfterWinning() = race(100000, 42, failWinner = true)
    @Test fun headersAloneDoNotStopFirstByteTimeout() = race(8192, 0, awaitTimeout = true)
}
