// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.update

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
        var urls = downloadUrls(release)
        while (true) {
            var selected: String? = null
            try {
                race(urls, size, active) { url, input ->
                    selected = url
                    consume(input)
                }
                return
            } catch (error: IOException) {
                active()
                // Only restart after a winner failed mid-transfer. Never change the asset.
                if (selected == null || urls.size == 1 || error is InvalidApk) throw error
                urls = urls.filterNot { it == selected }
            }
        }
    }

    private suspend fun race(
        urls: List<String>, size: Long, active: () -> Unit, consume: (String, InputStream) -> Unit,
    ) = coroutineScope {
        val results = Channel<Candidate>(Channel.UNLIMITED, onUndeliveredElement = { it.response?.close() })
        val pending = urls.map { url ->
            val request = Request.Builder().url(url).header("Accept-Encoding", "identity").build()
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
                            if (response.code != 200) throw IOException("HTTP ${response.code}")
                            val body = response.body ?: throw InvalidApk()
                            if (body.contentLength() >= 0 && body.contentLength() != size) throw InvalidApk()
                            // request() buffers without consuming the prefix, including on redirects.
                            val source = body.source()
                            if (!source.request(1)) throw EOFException()
                            if (call === primary && !waitingForBody.compareAndSet(true, false)) {
                                response.close()
                                return
                            }
                            if (!source.request(minOf(size, 64L * 1024))) throw EOFException()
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
                    if (remaining.isEmpty()) throw result.error
                    continue
                }
                requireNotNull(result.response).use { response ->
                    winner = result.call
                    timer?.cancel()
                    remaining.forEach { it.cancel() }
                    results.cancel()
                    active()
                    consume(result.call.request().url.toString(), requireNotNull(response.body).byteStream())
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
