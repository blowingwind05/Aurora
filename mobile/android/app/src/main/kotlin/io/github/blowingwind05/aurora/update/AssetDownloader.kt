// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.update

import io.github.blowingwind05.aurora.diagnostics.TraceLog
import io.github.blowingwind05.aurora.network.AuroraUpdateChecker
import io.github.blowingwind05.aurora.network.AuroraUpdateChecker.ReleaseInfo
import java.io.EOFException
import java.io.IOException
import java.io.InputStream
import java.net.SocketTimeoutException
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import okhttp3.Call
import okhttp3.Callback
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response

private class InterruptedDownload(val position: Long, val failure: IOException) : IOException(failure)

internal class DownloadInput(input: InputStream, val offset: Long, private val size: Long) :
    java.io.FilterInputStream(input) {
    private var position = offset

    private inline fun readCount(block: () -> Int): Int {
        try {
            val n = block()
            if (n < 0 && position < size) throw EOFException()
            if (n > 0) position += n
            return n
        } catch (error: IOException) {
            if (position >= size) throw error
            throw InterruptedDownload(position, error)
        }
    }

    override fun read(bytes: ByteArray, off: Int, len: Int) = readCount { super.read(bytes, off, len) }
    override fun read(): Int {
        var byte = -1
        readCount { byte = super.read(); if (byte < 0) -1 else 1 }
        return byte
    }
}

internal class AssetDownloader(
    client: OkHttpClient = AuroraUpdateChecker.updateClient(apk = true)
        .connectTimeout(4, TimeUnit.SECONDS).readTimeout(10, TimeUnit.SECONDS).build(),
    private val firstByteMs: Long = 2000,
) {
    private val cnb = client
    private val github = client.newBuilder().readTimeout(4, TimeUnit.SECONDS).build()
    private val calls = ConcurrentHashMap.newKeySet<Call>()

    fun cancel() = calls.forEach { it.cancel() }

    private data class Candidate(val call: Call, val response: Response? = null, val error: IOException? = null)

    suspend fun fetch(release: ReleaseInfo, active: () -> Unit, consume: (InputStream) -> Unit) {
        val size = release.patch?.size ?: release.size
        val urls = downloadUrls(release)
        val asset = if (release.patch == null) "apk" else "patch"
        val start = TraceLog.now()
        var selected: String? = null
        suspend fun attempt(sources: List<String>, offset: Long) {
            val begin = TraceLog.now()
            race(sources, size, offset, active) { url, response ->
                selected = url
                val resume = response.code == 206
                val input = DownloadInput(requireNotNull(response.body).byteStream(), if (resume) offset else 0, size)
                TraceLog.event("update", "selected", "asset" to asset, "source" to sourceName(url),
                    "ms" to TraceLog.now() - begin, "status" to response.code, "offset" to input.offset,
                    "mode" to when {
                        resume -> "resume"
                        offset > 0 -> "restart"
                        else -> "race"
                    })
                consume(input)
            }
        }
        try {
            attempt(urls, 0)
        } catch (error: InterruptedDownload) {
            active()
            if (error.suppressed.isNotEmpty()) throw error
            val other = urls.single { it != selected }
            TraceLog.event("update", "switch", "asset" to asset, "from" to sourceName(requireNotNull(selected)),
                "to" to sourceName(other), "offset" to error.position, "cause" to error.failure.javaClass.simpleName,
                "ms" to TraceLog.now() - start)
            attempt(listOf(other), error.position)
        }
        TraceLog.event("update", "downloaded", "asset" to asset, "source" to sourceName(requireNotNull(selected)),
            "bytes" to size, "ms" to TraceLog.now() - start)
    }

    private fun sourceName(url: String) = if (url.startsWith(AuroraUpdateChecker.GITHUB_DOWNLOAD)) "github" else "cnb"

    private suspend fun race(
        urls: List<String>, size: Long, offset: Long, active: () -> Unit, consume: (String, Response) -> Unit,
    ) = coroutineScope {
        val started = TraceLog.now()
        val results = Channel<Candidate>(Channel.UNLIMITED, onUndeliveredElement = { it.response?.close() })
        val pending = urls.map { url ->
            val request = Request.Builder().url(url).header("Accept-Encoding", "identity")
                .apply { if (offset > 0) header("Range", "bytes=$offset-") }.build()
            (if (url.startsWith(AuroraUpdateChecker.GITHUB_DOWNLOAD)) github else cnb).newCall(request)
        }
        calls.addAll(pending)
        val primary = pending.find { it.request().url.host == "github.com" }
        val waitingForBody = AtomicBoolean(true)
        val timer = primary?.let { call ->
            launch(start = kotlinx.coroutines.CoroutineStart.UNDISPATCHED) {
                delay(firstByteMs)
                if (waitingForBody.compareAndSet(true, false)) {
                    results.trySend(Candidate(call, error = SocketTimeoutException("No GitHub body data")))
                    call.cancel()
                }
            }
        }
        var winner: Call? = null
        try {
            active()
            for (request in pending) {
                request.enqueue(object : Callback {
                    override fun onFailure(call: Call, e: IOException) {
                        results.trySend(Candidate(call, error = e))
                    }

                    override fun onResponse(call: Call, response: Response) {
                        try {
                            val ranges = response.headers("Content-Range")
                            val expected = when (response.code) {
                                200 -> {
                                    if (ranges.isNotEmpty()) throw InvalidApk()
                                    size
                                }
                                206 -> {
                                    if (offset <= 0 || !ranges.singleOrNull().equals("bytes $offset-${size - 1}/$size", true))
                                        throw InvalidApk()
                                    size - offset
                                }
                                else -> throw IOException("HTTP ${response.code}")
                            }
                            val body = response.body ?: throw InvalidApk()
                            if (body.contentLength() >= 0 && body.contentLength() != expected) throw InvalidApk()
                            // request() buffers without consuming the prefix, including on redirects.
                            val source = body.source()
                            if (!source.request(1)) throw EOFException()
                            if (call === primary && !waitingForBody.compareAndSet(true, false)) {
                                response.close()
                                return
                            }
                            if (!source.request(minOf(expected, 64L * 1024))) throw EOFException()
                            if (results.trySend(Candidate(call, response)).isFailure) response.close()
                        } catch (e: IOException) {
                            response.close()
                            onFailure(call, e)
                        }
                    }
                })
            }
            val remaining = pending.toMutableSet()
            while (remaining.isNotEmpty()) {
                val result = results.receive()
                if (!remaining.remove(result.call)) {
                    result.response?.close()
                    continue
                }
                if (result.error != null) {
                    active()
                    TraceLog.event("update", "candidateRejected",
                        "source" to sourceName(result.call.request().url.toString()),
                        "cause" to result.error.javaClass.simpleName, "offset" to offset,
                        "ms" to TraceLog.now() - started)
                    if (remaining.isEmpty()) throw result.error
                    continue
                }
                requireNotNull(result.response).use { response ->
                    winner = result.call
                    timer?.cancel()
                    remaining.forEach { it.cancel() }
                    results.cancel()
                    active()
                    consume(result.call.request().url.toString(), response)
                }
                break
            }
        } finally {
            timer?.cancel()
            pending.forEach { if (it !== winner) it.cancel() }
            calls.removeAll(pending.toSet())
            results.cancel()
        }
    }
}
