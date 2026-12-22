// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import java.net.URI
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
    private val context by lazy { AuroraProtocolClient.createPinnedMutualTlsContext(identity, pin) }

    suspend fun post(query: String): Pair<Int, ByteArray>? = withContext(Dispatchers.IO) {
        try {
            val url = URI("https", null, host, port, "/${SafetyWire.PATH}", query, null).toURL()
            val connection = url.openConnection() as HttpsURLConnection
            try {
                connection.sslSocketFactory = context.socketFactory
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
