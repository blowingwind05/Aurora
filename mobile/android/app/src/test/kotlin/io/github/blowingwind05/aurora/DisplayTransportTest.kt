// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.protocol.AuroraIdentityStore
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.HostStreamProfile
import io.github.blowingwind05.aurora.protocol.DisplayQuery
import io.github.blowingwind05.aurora.protocol.DisplaySession
import io.github.blowingwind05.aurora.protocol.ResizeRejected
import io.github.blowingwind05.aurora.protocol.DisplayTransport
import java.net.InetAddress
import java.net.SocketTimeoutException
import java.nio.file.Files
import java.security.KeyStore
import javax.net.ssl.*
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withTimeout
import kotlinx.coroutines.async
import kotlinx.coroutines.runBlocking
import org.junit.Assert.*
import org.junit.Test

class DisplayTransportTest {
    @Test fun createFallsBackOnlyOnPinned404() = runBlocking {
        val dir = Files.createTempDirectory("aurora-display-").toFile()
        try {
            val clients = AuroraIdentityStore(dir.resolve("client"))
            val client = clients.loadOrCreate()
            val host = AuroraIdentityStore(dir.resolve("host")).loadOrCreate()
            val pin = host.certificateSha256.joinToString("") { "%02x".format(it) }
            val keys = KeyStore.getInstance(KeyStore.getDefaultType()).apply {
                load(null, null)
                setKeyEntry("host", host.privateKey, charArrayOf(), arrayOf(host.certificate))
            }
            val trust = KeyStore.getInstance(KeyStore.getDefaultType()).apply {
                load(null, null)
                setCertificateEntry("client", client.certificate)
            }
            val km = KeyManagerFactory.getInstance(KeyManagerFactory.getDefaultAlgorithm())
            km.init(keys, charArrayOf())
            val tm = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm())
            tm.init(trust)
            val tls = SSLContext.getInstance("TLS").apply { init(km.keyManagers, tm.trustManagers, null) }
            val address = "127.0.0.1"
            val socket = tls.serverSocketFactory.createServerSocket(0, 4, InetAddress.getByName(address))
            (socket as SSLServerSocket).use { server ->
                server.needClientAuth = true
                server.soTimeout = 8000
                val path = "aurora-session-displays"
                val legacy = "operation=create"
                val query = "$legacy&request=4294967295"
                val v2 = "/$path-v2?$query"
                val snapshot = """{"status":"ok","activeDisplayId":7,"canSetFps":true,"canConfigure":true,
                    "videoWidth":1920,"videoHeight":1080,"videoFps":60,
                    "displays":[{"id":7,"ready":true,"kind":"virtual","refreshRate":120}]}"""
                val cadence = "/$path?operation=cadence&id=7&width=1920&height=1080&fps=120"
                val format = "/$path?operation=configure&id=7&width=1920&height=1080&fps=60&chroma=444&format=16384"
                val refused = snapshot.replace("ok", "mode-unavailable")
                    .replace(""""videoFps":60,""", """"videoFps":60,"videoFormat":4096,"videoFormats":21504,""")
                val replies = listOf(
                    Triple(v2, 404, ""), Triple("/$path?$legacy", 200, snapshot),
                    Triple(v2, 404, ""), Triple("/$path?$legacy", 404, ""),
                    Triple(v2, 404, ""), Triple(v2, 202, snapshot.replace("ok", "pending")),
                    Triple(v2, 409, snapshot), Triple(v2, 503, snapshot),
                    Triple(v2, 307, ""), Triple(v2, 500, ""), Triple(v2, 200, "404"),
                    Triple(v2, 200, snapshot + "\u0000"), Triple(v2, 200, snapshot.padEnd(32769)),
                    Triple("/$path?operation=list", 200, snapshot),
                    Triple(cadence, 202, snapshot),
                    Triple("/$path?operation=list", 200, snapshot.replace(":60,", ":120,")),
                    Triple("/$path?operation=configure&id=7&width=1280&height=720&fps=120", 409, ""),
                    Triple(format, 409, refused),
                    Triple(format, 409, refused.replace("mode-unavailable", "busy")),
                    Triple(format, 403, refused),
                    Triple(v2, 0, ""),
                )
                val fixture = async(Dispatchers.IO) {
                    for ((target, status, body) in replies) {
                        (server.accept() as SSLSocket).use { peer ->
                            peer.soTimeout = 8000
                            peer.startHandshake()
                            assertEquals(client.certificate, peer.session.peerCertificates.single())
                            val input = peer.inputStream.bufferedReader(Charsets.US_ASCII)
                            assertEquals("POST $target HTTP/1.1", input.readLine())
                            val headers = generateSequence { input.readLine() }.takeWhile { it.isNotEmpty() }
                            assertTrue(headers.toList().any { it.equals("Content-Length: 0", true) })
                            if (status == 0) {
                                // The host received the write but its response never arrived.
                                assertEquals(-1, input.read())
                            } else {
                                val location = if (status == 307) "Location: /$path?$legacy\r\n" else ""
                                val response = "HTTP/1.1 $status Test\r\n" + location +
                                    "Connection: close\r\nContent-Length: " + body.length + "\r\n\r\n$body"
                                peer.outputStream.write(response.toByteArray())
                                peer.outputStream.flush()
                            }
                        }
                    }
                    (server.accept() as SSLSocket).use { peer ->
                        peer.soTimeout = 3000
                        assertTrue(runCatching { peer.startHandshake() }.isFailure)
                    }
                    server.soTimeout = 350
                    assertTrue(runCatching { server.accept().close() }.exceptionOrNull() is SocketTimeoutException)
                }
                val api = DisplayTransport(client, address, server.localPort, pin)
                val request = requireNotNull(DisplayQuery.build("create", "4294967295"))
                suspend fun create() = api.post(request)
                assertEquals("7", create()?.activeId)
                assertNull(create())
                assertNull(api.post(request.copy(legacy = "")))
                assertEquals(false, create()?.settled)
                assertEquals(false, create()?.settled)
                assertEquals(false, create()?.settled)
                repeat(5) { assertNull(create()) }
                var session = ActiveStreamSession(AuroraDevice("host", "Host", online = true),
                    HostStreamProfile("host"), address, server.localPort, streamEpoch = 1)
                val ready = CompletableDeferred<Unit>()
                val saved = CompletableDeferred<Int>()
                val controller = DisplaySession(1, this, { session }, api::post, {
                    session = it
                    if (it.canSetFps) ready.complete(Unit)
                }, { saved.complete(it) }, { _, _ -> fail() }, { fail(it) })
                try {
                    controller.start()
                    withTimeout(5000) { ready.await() }
                    assertEquals("7", session.activeDisplay.id)
                    controller.request(session, "cadence", fps = 120)
                    assertEquals(120, withTimeout(5000) { saved.await() })
                    assertEquals(120, session.metrics.fps)
                    assertNull(session.pendingFps)
                } finally {
                    controller.close()
                }
                val resize = requireNotNull(DisplayQuery.build("configure", "7", fps = 120, width = 1280, height = 720))
                assertTrue(runCatching { api.post(resize) }.exceptionOrNull() is ResizeRejected)
                val full = requireNotNull(DisplayQuery.build("configure", "7", fps = 60, width = 1920,
                    height = 1080, chroma = 444, format = 16384))
                for (expected in listOf(4096, null, null)) {
                    val failure = runCatching { api.post(full) }.exceptionOrNull()
                    assertTrue(failure is ResizeRejected)
                    assertEquals(expected, (failure as ResizeRejected).unchanged?.videoFormat)
                }
                assertNull(create())
                assertNull(DisplayTransport(client, address, server.localPort, "0".repeat(64)).post(request))
                fixture.await()
            }
        } finally {
            dir.deleteRecursively()
        }
    }
}
