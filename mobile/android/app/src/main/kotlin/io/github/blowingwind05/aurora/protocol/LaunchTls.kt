// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.diagnostics.TraceLog
import io.github.blowingwind05.aurora.network.DirectSockets
import java.io.IOException
import java.net.Proxy
import java.net.URL
import java.util.concurrent.TimeUnit
import kotlin.coroutines.resumeWithException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.withContext
import kotlinx.coroutines.suspendCancellableCoroutine
import okhttp3.*

// A single click owns the pool. Never share sockets across identities, pins or
// loopback relay leases. A closing server can still allow TLS session resumption.
class LaunchTls internal constructor(
    private val identity: AuroraIdentityStore.ClientIdentity, private val pin: String,
) {
    @Volatile var mismatch = false
        private set
    @Volatile internal var mediaPath = 0L
        private set

    // A click can race LAN, IPv6 and loopback. A different SocketFactory alone
    // does not isolate OkHttp's idle connections, or the TLS context's session cache.
    private val clients = mutableMapOf<DirectSockets.PeerSockets, OkHttpClient>()
    private fun client(path: DirectSockets.PeerSockets) = synchronized(clients) {
        clients.getOrPut(path) { newClient(path) }
    }

    private fun newClient(path: DirectSockets.PeerSockets): OkHttpClient {
        val tls = AuroraProtocolClient.pinnedTls(identity, requireNotNull(AuroraNative.certificatePin(pin)),
            onPinMismatch = { mismatch = true })
        return OkHttpClient.Builder().connectionPool(ConnectionPool(3, 10, TimeUnit.SECONDS))
            .socketFactory(path).proxy(Proxy.NO_PROXY)
            .addNetworkInterceptor { chain ->
                if (!DirectSockets.isCurrent(path)) throw IOException("Network changed before request")
                chain.proceed(chain.request())
            }
            .protocols(listOf(Protocol.HTTP_1_1))
            .sslSocketFactory(tls.context.socketFactory, tls.trust)
            .hostnameVerifier { _, _ -> !mismatch } // Exact leaf verified by the pinned trust manager.
            .followRedirects(false).followSslRedirects(false)
            .retryOnConnectionFailure(false) // Never replay launch/resume.
            .build()
    }

    internal suspend fun get(
        bound: AuroraIdentityStore.ClientIdentity, expected: String, url: URL,
        timeout: Int, limit: Int, unauthorized: (() -> Unit)?,
    ): ByteArray? {
        require(bound === identity && pin.equals(expected, true) && !mismatch && url.protocol == "https")
        var path = DirectSockets.sockets(url.host)
        val bytes = try {
            getOn(path, url, timeout, limit, unauthorized)
        } catch (_: DirectSockets.BindDenied) {
            // No HTTP request has been sent. Keep fallback out of the bound pool.
            path = DirectSockets.systemSockets
            getOn(path, url, timeout, limit, unauthorized)
        }
        if (bytes != null && (url.path == "/launch" || url.path == "/resume")) {
            mediaPath = path.id
            TraceLog.event("network", "launch", "resume" to (url.path == "/resume"),
                "binding" to if (path.id == 0L) "system" else "physical")
        }
        return bytes
    }

    private suspend fun getOn(
        path: DirectSockets.PeerSockets, url: URL, timeout: Int, limit: Int, unauthorized: (() -> Unit)?,
    ): ByteArray? {
        val request = Request.Builder().url(url).header("Accept-Encoding", "identity").build()
        val call = client(path).newBuilder()
            .connectTimeout(minOf(timeout, 5000).toLong(), TimeUnit.MILLISECONDS)
            .readTimeout(timeout.toLong(), TimeUnit.MILLISECONDS)
            .callTimeout(timeout.toLong(), TimeUnit.MILLISECONDS)
            .build().newCall(request)
        val start = TraceLog.now()
        return suspendCancellableCoroutine { continuation ->
            continuation.invokeOnCancellation {
                // Cancellation can run on the UI thread and close a live socket.
                Dispatchers.IO.dispatch(continuation.context, Runnable { call.cancel() })
            }
            call.enqueue(object : Callback {
                override fun onFailure(call: Call, e: IOException) = continuation.resumeWithException(e)
                override fun onResponse(call: Call, response: Response) {
                    continuation.resumeWith(runCatching {
                        response.use {
                            TraceLog.event("https", "response", "op" to url.path, "status" to it.code,
                                "ms" to (TraceLog.now() - start))
                            if (it.code == 401) unauthorized?.invoke()
                            val body = it.body ?: return@use null
                            if (it.code != 200 || body.contentLength() > limit || mismatch) return@use null
                            body.byteStream().readCoverBounded(limit)
                        }
                    })
                }
            })
        }
    }

    // Closing idle TLS sockets can write close_notify. Both launch and
    // cancellation clean up here, including when the caller is on Main.
    internal suspend fun close() = withContext(NonCancellable + Dispatchers.IO) {
        val retired = synchronized(clients) { clients.values.toList().also { clients.clear() } }
        retired.forEach { it.connectionPool.evictAll() }
    }
}
