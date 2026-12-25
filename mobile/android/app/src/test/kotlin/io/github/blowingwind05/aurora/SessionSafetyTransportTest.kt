// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.protocol.*
import java.net.InetAddress
import java.nio.file.Files
import java.security.KeyStore
import javax.net.ssl.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.runBlocking
import org.junit.Assert.*
import io.github.blowingwind05.aurora.model.AuroraDesktop
import org.junit.Test

class SessionSafetyTransportTest {
    @Test fun sameMutualTlsIdentityFromLaunchThroughResumeAndFinish() = runBlocking {
        val dir = Files.createTempDirectory("aurora-safety-").toFile()
        try {
            val clients = AuroraIdentityStore(dir.resolve("client"))
            val client = clients.loadOrCreate()
            val host = AuroraIdentityStore(dir.resolve("host")).loadOrCreate()
            val pin = host.certificateSha256.joinToString("") { "%02x".format(it) }
            val keys = KeyStore.getInstance(KeyStore.getDefaultType()).apply {
                load(null, null)
                setKeyEntry("server", host.privateKey, charArrayOf(), arrayOf(host.certificate))
            }
            val trusted = KeyStore.getInstance(KeyStore.getDefaultType()).apply {
                load(null, null)
                setCertificateEntry("client", client.certificate)
            }
            val km = KeyManagerFactory.getInstance(KeyManagerFactory.getDefaultAlgorithm())
            km.init(keys, charArrayOf())
            val tm = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm())
            tm.init(trusted)
            val context = SSLContext.getInstance("TLS").apply { init(km.keyManagers, tm.trustManagers, null) }
            val address = "127.0.0.1"
            val server = context.serverSocketFactory.createServerSocket(0, 4, InetAddress.getByName(address)) as SSLServerSocket
            server.use {
                server.needClientAuth = true
                server.soTimeout = 7000
                val port = server.localPort
                val id = "0123456789abcdef".repeat(2)
                val actions = listOf("status", "mute-on", "restore-off", "lock-on", "gain-0", "gain-status", "finish")
                val replies = listOf("ok 0 1 0 1 1 1", "pending", "ok 1 0 0 1 1 1", "ok 1 0 1 1 1 1",
                    "gain 0", "x".repeat(65), "")
                val manual = listOf(
                    Triple(200, "requested", SasResult.Requested),
                    Triple(200, "policy-disabled", SasResult.PolicyDisabled),
                    Triple(403, "policy-disabled", SasResult.Rejected),
                    Triple(200, "requested\n", SasResult.Unknown),
                    Triple(200, "x".repeat(65), SasResult.Unknown),
                    Triple(200, "unsupported", SasResult.Unsupported),
                    Triple(403, "requested", SasResult.Rejected),
                    Triple(307, "requested", SasResult.Unknown),
                    Triple(503, "requested", SasResult.Unavailable),
                    Triple(0, "", SasResult.Unknown),
                )
                val fixture = async(Dispatchers.IO) {
                    for (i in -2 until actions.size) {
                        (server.accept() as SSLSocket).use { socket ->
                            socket.soTimeout = 5000
                            socket.startHandshake()
                            assertEquals(client.certificate, socket.session.peerCertificates.single())
                            val input = socket.inputStream.bufferedReader(Charsets.US_ASCII)
                            val line = input.readLine()
                            val headers = generateSequence { input.readLine() }.takeWhile { it.isNotEmpty() }.toList()
                            val code = when (i) { 1 -> 202; 6 -> 404; else -> 200 }
                            val body = if (i < 0) {
                                val path = if (i == -2) "launch" else "resume"
                                val field = if (i == -2) "gamesession" else "resume"
                                assertEquals(1, line.split('&').count { it == "auroraBatch=1" })
                                val marker = if (i == -2) "" else "?auroraBatch=1"
                                assertTrue(line.startsWith("GET /$path?appid=${AuroraDesktop.id}&"))
                                assertEquals(1, line.split('&').count { it == "auroraSafetySession=$id" })
                                "<root status_code=\"200\"><$field>1</$field><sessionUrl0>rtspenc://127.0.0.1:49010$marker</sessionUrl0></root>"
                            } else {
                                assertEquals("POST /aurora-session-safety?session=$id&action=${actions[i]} HTTP/1.1", line)
                                assertTrue(headers.any { it.equals("Content-Length: 0", ignoreCase = true) })
                                replies[i]
                            }
                            val response = "HTTP/1.1 $code Test\r\nConnection: close\r\nContent-Length: ${body.length}\r\n\r\n$body"
                            socket.outputStream.write(response.toByteArray())
                            socket.outputStream.flush()
                        }
                    }
                    // Only this in-process loopback fixture receives the mock actions.
                    for ((index, sample) in manual.withIndex()) {
                        (server.accept() as SSLSocket).use { socket ->
                            socket.soTimeout = 4000
                            socket.startHandshake()
                            assertEquals(client.certificate, socket.session.peerCertificates.single())
                            val input = socket.inputStream.bufferedReader(Charsets.US_ASCII)
                            val token = index.toString().padStart(32, '0')
                            assertEquals("POST /aurora-session-safety?session=$token&action=sas HTTP/1.1", input.readLine())
                            val headers = generateSequence { input.readLine() }.takeWhile { it.isNotEmpty() }.toList()
                            assertTrue(headers.any { it.equals("Content-Length: 0", true) })
                            val (code, body) = sample
                            if (code != 0) {
                                val response = "HTTP/1.1 $code Test\r\nContent-Type: text/plain; charset=utf-8\r\n" +
                                    "Location: /redirect\r\nRetry-After: 0\r\nConnection: close\r\n" +
                                    "Content-Length: ${body.length}\r\n\r\n$body"
                                socket.outputStream.write(response.toByteArray())
                                socket.outputStream.flush()
                            }
                        }
                    }
                    (server.accept() as SSLSocket).use { socket ->
                        socket.soTimeout = 4000
                        assertTrue(runCatching { socket.startHandshake() }.isFailure)
                    }
                }
                val api = AuroraProtocolClient(clients)
                for (resume in listOf(false, true)) {
                    val result = api.launchOrResumeApp(address, port, pin, AuroraDesktop.id, 1280, 720, 60,
                        resume = resume, safetySessionId = id, rtspBatchAdvertised = !resume)
                    assertEquals("rtspenc://127.0.0.1:49010" + if (resume) "?auroraBatch=1" else "", result?.sessionUrl0)
                    assertEquals(id, result?.safetySessionId)
                    assertEquals(0L, result?.mediaPath)
                }
                val route = SessionSafetyTransport(client, address, port, pin)
                for ((i, action) in actions.withIndex()) {
                    val response = route.post(SafetyWire.query(id, action))
                    if (i == 5) {
                        assertNull(response)
                    } else {
                        assertEquals(when (i) { 1 -> 202; 6 -> 404; else -> 200 }, response?.first)
                        assertEquals(replies[i], response?.second?.toString(Charsets.US_ASCII))
                    }
                }
                assertEquals(SasResult.Unavailable, route.requestSas(id) { false })
                for ((index, sample) in manual.withIndex()) {
                    assertEquals(sample.third, route.requestSas(index.toString().padStart(32, '0')) { true })
                }
                val wrong = SessionSafetyTransport(client, address, port, "0".repeat(64))
                assertNull(wrong.post(SafetyWire.query(id, "lock-on")))
                fixture.await()
            }
        } finally {
            dir.deleteRecursively()
        }
    }
}
