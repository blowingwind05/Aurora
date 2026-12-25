// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.network.DirectSockets
import io.github.blowingwind05.aurora.diagnostics.TraceLog
import io.github.blowingwind05.aurora.core.AuroraNative
import java.net.URI
import javax.net.ssl.HttpsURLConnection
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext

// Only a pinned, explicit mode refusal can carry proof of the unchanged display.
internal class ResizeRejected(val unchanged: DisplayInventory? = null) : Exception()

internal data class DisplayQuery(val path: String, val query: String, val legacy: String) {
    companion object {
        fun build(operation: String, target: String? = null, inventory: DisplayInventory? = null, fps: Int = 0,
            width: Int = inventory?.videoWidth ?: 0, height: Int = inventory?.videoHeight ?: 0,
            chroma: Int = 0, format: Int = 0): DisplayQuery? {
            val id = when {
                target != null -> target.toUIntOrNull()?.takeIf { it != 0u }?.toInt() ?: return null
                operation == "create" -> kotlin.random.Random.nextInt().let { if (it == 0) 1 else it }
                else -> 0
            }
            val (path, query, legacy) = AuroraNative.displayQuery(operation, id,
                width, height, fps, chroma, format) ?: return null
            return DisplayQuery(path, query, legacy)
        }
    }
}

private fun java.io.InputStream.readDisplayReply(): String? {
    val bytes = ByteArray(32 * 1024 + 1)
    var size = 0
    while (size < bytes.size) {
        val count = read(bytes, size, bytes.size - size)
        if (count <= 0) break
        size += count
    }
    if (size == 0 || size == bytes.size) return null
    return bytes.decodeToString(endIndex = size, throwOnInvalidSequence = true)
}

// Keep the launch identity and relay endpoint for the lifetime of this stream.
internal class DisplayTransport(
    identity: AuroraIdentityStore.ClientIdentity,
    private val host: String,
    private val httpsPort: Int,
    pin: String,
) {
    private val tls by lazy { AuroraProtocolClient.createPinnedMutualTlsContext(identity, pin) }

    suspend fun post(request: DisplayQuery): DisplayInventory? = withContext(Dispatchers.IO) {
        val (path, query, legacyQuery) = request
        val legacyPath = "aurora-session-displays"
        val endpoint = path.removePrefix("/")
        if (endpoint != legacyPath && endpoint != "$legacyPath-v2") return@withContext null
        if (query.isEmpty() || httpsPort !in 1..65535) return@withContext null
        try {
            // Only the authenticated v2 404 below may advance to the second endpoint.
            for ((resource, parameters) in listOf(endpoint to query, legacyPath to legacyQuery)) {
                currentCoroutineContext().ensureActive()
                val url = URI("https", null, host, httpsPort, "/$resource", parameters, null).toURL()
                val start = TraceLog.now()
                val conn = DirectSockets.open(url) as HttpsURLConnection
                try {
                    conn.sslSocketFactory = tls.socketFactory
                    // The trust manager verifies the exact leaf pin, including on a local relay.
                    conn.setHostnameVerifier { _, _ -> true }
                    conn.instanceFollowRedirects = false
                    conn.useCaches = false
                    conn.connectTimeout = 6000
                    conn.readTimeout = 6000
                    conn.requestMethod = "POST"
                    conn.setRequestProperty("Accept-Encoding", "identity")
                    conn.doOutput = true
                    conn.setFixedLengthStreamingMode(0)
                    currentCoroutineContext().ensureActive()
                    conn.outputStream.close()
                    val status = conn.responseCode
                    fun record(step: String): DisplayInventory? {
                        TraceLog.event("display", step, "op" to query.substringAfter("operation=", "").substringBefore('&'),
                            "status" to status, "ms" to (TraceLog.now() - start))
                        return null
                    }
                    if (status !in listOf(200, 202)) record("response")
                    if (query.startsWith("operation=configure&") && (status in 400..499 || status == 503)) {
                        val unchanged = if (status == 409 && "&format=" in query) runCatching {
                            val body = conn.errorStream?.use { it.readDisplayReply() } ?: return@runCatching null
                            DisplayInventory.parse(body, modeRejection = true)
                        }.getOrNull() else null
                        throw ResizeRejected(unchanged)
                    }
                    val stream = when (status) {
                        404 -> {
                            if (resource == "$legacyPath-v2" && legacyQuery.isNotEmpty()) continue
                            return@withContext null
                        }
                        200, 202 -> conn.inputStream
                        409, 503 -> conn.errorStream ?: return@withContext null
                        else -> return@withContext null
                    }
                    val snapshot = stream.use { it.readDisplayReply() } ?: return@withContext record("invalid_reply")
                    if ('\u0000' in snapshot) return@withContext record("invalid_reply")
                    val inventory = DisplayInventory.parse(snapshot) ?: return@withContext record("invalid_reply")
                    if (status == 200 || status == 202) record("response")
                    return@withContext if (status == 200) inventory else inventory.copy(settled = false)
                } finally {
                    conn.disconnect()
                }
            }
            null
        } catch (rejected: ResizeRejected) {
            throw rejected
        } catch (cancel: kotlinx.coroutines.CancellationException) {
            throw cancel
        } catch (e: Exception) {
            TraceLog.fault("display", "request_failed", e)
            null
        }
    }
}
