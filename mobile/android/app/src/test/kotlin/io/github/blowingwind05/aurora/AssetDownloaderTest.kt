// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.update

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
    private val calls = CopyOnWriteArrayList<Call>()
    private val timeouts = java.util.concurrent.ConcurrentHashMap<String, Int>()

    // Stop one stream just short of the threshold, even though its headers arrived first.
    private fun race(size: Int, slowBytes: Int, failWinner: Boolean = false, awaitTimeout: Boolean = false) {
        val expected = ByteArray(size) { it.toByte() }
        val release = AuroraUpdateChecker.ReleaseInfo("0.8.3", "", size.toLong(), cnb + path, "a".repeat(64))
        val stalled = CountDownLatch(1)
        val client = AuroraUpdateChecker.updateClient(true).readTimeout(10, TimeUnit.SECONDS)
            .addInterceptor { chain ->
                val call = chain.call()
                calls.add(call)
                val host = call.request().url.host
                timeouts[host] = chain.readTimeoutMillis()
                val slow = host == "github.com" && calls.count { it.request().url.host == host } == 1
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
                        if (host == "cnb.cool" && failWinner && offset >= 65536) throw IOException("reset")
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
        val consumed = mutableListOf<ByteArray>()
        runBlocking {
            AssetDownloader(client, if (awaitTimeout) 100 else 2000).fetch(release, {}) { input ->
                assertTrue(calls.first { it.request().url.host == "github.com" }.isCanceled())
                consumed.add(input.readBytes())
            }
        }
        assertArrayEquals(expected, consumed.single())
        assertEquals(mapOf("github.com" to 4000, "cnb.cool" to 10000), timeouts)
        assertEquals(if (failWinner) 3 else 2, calls.size)
        assertEquals(setOf(github + path, cnb + path), calls.map { it.request().url.toString() }.toSet())
        if (failWinner) assertEquals(github + path, calls.last().request().url.toString())
    }

    @Test fun keepsBufferedPrefixAndContinuesSameResponse() = race(100000, 65535)
    @Test fun smallFileRequiresEveryByte() = race(321, 320)
    @Test fun retriesSameFileOnResetAfterWinning() = race(100000, 42, failWinner = true)
    @Test fun headersAloneDoNotStopFirstByteTimeout() = race(8192, 0, awaitTimeout = true)
}
