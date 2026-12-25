// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.diagnostics.TraceLog
import io.github.blowingwind05.aurora.network.DirectSockets
import java.net.URI
import java.net.Proxy
import java.io.IOException
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import io.github.blowingwind05.aurora.core.AuroraNative
import kotlinx.coroutines.suspendCancellableCoroutine
import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Request
import okhttp3.RequestBody
import okio.BufferedSink
import java.security.MessageDigest
import javax.net.ssl.HttpsURLConnection
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** Use the same identity, leaf pin and endpoint as the paired launch, including local relay ports. */
internal class SessionSafetyTransport(
    private val identity: AuroraIdentityStore.ClientIdentity,
    private val host: String,
    private val port: Int,
    private val pin: String,
) {
    private val tls by lazy {
        AuroraProtocolClient.pinnedTls(identity, requireNotNull(AuroraNative.certificatePin(pin)))
    }

    // Unlike persistent safety options, this POST must never be replayed by
    // an HTTP client, including after a stale socket, redirect or Retry-After.
    suspend fun requestSas(id: String, current: () -> Boolean): SasResult = withContext(Dispatchers.IO) {
        val query = SafetyWire.query(id, "sas")
        if (!current()) return@withContext SasResult.Unavailable
        try {
            val url = URI("https", null, host, port, "/${SafetyWire.PATH}", query, null).toURL()
            val started = AtomicBoolean()
            val client = OkHttpClient.Builder().proxy(Proxy.NO_PROXY)
                .apply { DirectSockets.configure(this, host) }
                .sslSocketFactory(tls.context.socketFactory, tls.trust)
                .hostnameVerifier { _, session -> session.peerCertificates.firstOrNull()?.let {
                    MessageDigest.isEqual(MessageDigest.getInstance("SHA-256").digest(it.encoded),
                        AuroraNative.certificatePin(pin))
                } == true }
                .protocols(listOf(Protocol.HTTP_1_1))
                .followRedirects(false).followSslRedirects(false).retryOnConnectionFailure(false)
                .callTimeout(2500, TimeUnit.MILLISECONDS)
                .addNetworkInterceptor { chain ->
                    if (!current() || !started.compareAndSet(false, true)) throw IOException("Inactive security request")
                    TraceLog.event("safety", "sas_post")
                    chain.proceed(chain.request())
                }.build()
            val empty = object : RequestBody() {
                override fun contentType() = null
                override fun contentLength() = 0L
                override fun isOneShot() = true
                override fun writeTo(sink: BufferedSink) = Unit
            }
            val call = client.newCall(Request.Builder().url(url).post(empty)
                .header("Connection", "close").header("Accept-Encoding", "identity").build())
            suspendCancellableCoroutine { continuation ->
                continuation.invokeOnCancellation { call.cancel() }
                continuation.resumeWith(runCatching {
                    call.execute().use { response ->
                        val body = response.body
                        val text = if (response.code == 200 && body != null &&
                            response.header("Content-Type")?.substringBefore(';')?.trim().equals("text/plain", true) &&
                            body.contentLength() <= 64 && !body.source().request(65))
                            body.bytes().toString(Charsets.US_ASCII) else null
                        TraceLog.event("safety", "sas_response", "status" to response.code)
                        SasResult.parse(response.code, text)
                    }
                })
            }
        } catch (cancel: CancellationException) {
            throw cancel
        } catch (error: Exception) {
            TraceLog.fault("safety", "sas_failed", error)
            SasResult.Unknown
        }
    }

    suspend fun post(query: String): Pair<Int, ByteArray>? = withContext(Dispatchers.IO) {
        // SAS is an explicit one-shot action, never a settings or polling request.
        require(!query.endsWith("&action=sas"))
        try {
            val url = URI("https", null, host, port, "/${SafetyWire.PATH}", query, null).toURL()
            val connection = DirectSockets.open(url) as HttpsURLConnection
            try {
                connection.sslSocketFactory = tls.context.socketFactory
                // LAN addresses and loopback relays aren't DNS names on the host certificate.
                connection.setHostnameVerifier { _, session ->
                    val der = session.peerCertificates.first().encoded
                    val actual = MessageDigest.getInstance("SHA-256").digest(der)
                    actual.joinToString("") { "%02x".format(it) }.equals(pin, ignoreCase = true)
                }
                connection.instanceFollowRedirects = false
                connection.useCaches = false
                connection.connectTimeout = 2500
                connection.readTimeout = 2500
                connection.requestMethod = "POST"
                connection.setRequestProperty("Accept-Encoding", "identity")
                connection.doOutput = true
                connection.setFixedLengthStreamingMode(0)
                connection.outputStream.close()
                val code = connection.responseCode
                if (code == 404) return@withContext code to byteArrayOf()
                if (code != 200 && code != 202) {
                    io.github.blowingwind05.aurora.diagnostics.TraceLog.event("safety", "response", "status" to code)
                    return@withContext null
                }
                val bytes = ByteArray(65)
                var size = 0
                connection.inputStream.use { input ->
                    while (size < bytes.size) {
                        val count = input.read(bytes, size, bytes.size - size)
                        if (count <= 0) break
                        size += count
                    }
                }
                if (size > 64) null else code to bytes.copyOf(size)
            } finally {
                connection.disconnect()
            }
        } catch (cancel: CancellationException) {
            throw cancel
        } catch (e: Exception) {
            io.github.blowingwind05.aurora.diagnostics.TraceLog.fault("safety", "request_failed", e)
            null
        }
    }
}
