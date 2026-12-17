// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.protocol.AuroraAgentClient
import io.github.blowingwind05.aurora.protocol.AuroraAgentClient.Endpoint
import io.github.blowingwind05.aurora.protocol.AuroraAgentClient.LockState
import io.github.blowingwind05.aurora.protocol.AuroraIdentityStore
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.withTimeout
import kotlinx.coroutines.runBlocking
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.IOException
import java.net.InetAddress
import java.net.ServerSocket
import java.net.SocketTimeoutException
import java.security.KeyStore
import javax.net.ssl.KeyManagerFactory
import javax.net.ssl.SSLContext
import javax.net.ssl.SSLServerSocket
import javax.net.ssl.SSLSocket
import javax.net.ssl.TrustManagerFactory

class AuroraAgentTlsTest {
    @get:Rule val files = TemporaryFolder()
    private val loopback = InetAddress.getByName("127.0.0.1")
    private val store by lazy { AuroraIdentityStore(files.newFolder("client")) }
    private val client by lazy { AuroraAgentClient(store) }
    private val host by lazy { AuroraIdentityStore(files.newFolder("host")).loadOrCreate() }
    private val pin by lazy { host.certificateSha256.joinToString("") { "%02x".format(it) } }

    private fun listener(mutual: Boolean = true): SSLServerSocket {
        val key = KeyStore.getInstance(KeyStore.getDefaultType()).apply {
            load(null)
            setKeyEntry("host", host.privateKey, charArrayOf(), arrayOf(host.certificate))
        }
        val paired = KeyStore.getInstance(KeyStore.getDefaultType()).apply {
            load(null)
            setCertificateEntry("paired", store.loadOrCreate().certificate)
        }
        val keys = KeyManagerFactory.getInstance(KeyManagerFactory.getDefaultAlgorithm()).apply { init(key, charArrayOf()) }
        val trust = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm()).apply { init(paired) }
        val tls = SSLContext.getInstance("TLS").apply { init(keys.keyManagers, trust.trustManagers, null) }
        return (tls.serverSocketFactory.createServerSocket(0, 4, loopback) as SSLServerSocket).apply {
            needClientAuth = mutual
            soTimeout = 5000
        }
    }

    private fun exchange(
        method: String,
        result: String,
        request: suspend (Endpoint) -> Any?,
        check: (JsonObject) -> Unit = {},
    ): Any? = runBlocking {
        listener().use { server ->
            val reply = async(Dispatchers.IO) { request(Endpoint("127.0.0.1", pin, server.localPort)) }
            (server.accept() as SSLSocket).use { socket ->
                socket.soTimeout = 5000
                socket.startHandshake()
                assertEquals(store.loadOrCreate().certificate, socket.session.peerCertificates.first())
                assertTrue(socket.session.protocol in setOf("TLSv1.2", "TLSv1.3"))
                val frame = Json.parseToJsonElement(socket.inputStream.bufferedReader().readLine()).jsonObject
                assertEquals(setOf("jsonrpc", "method", "id", "params"), frame.keys)
                assertEquals(method, frame.getValue("method").jsonPrimitive.content)
                check(frame.getValue("params").jsonObject)
                val response = """{"jsonrpc":"2.0","id":${frame["id"]},"result":$result}""" + "\n"
                socket.outputStream.write(response.encodeToByteArray())
            }
            reply.await()
        }
    }

    @Test
    fun loopbackUsesPairedIdentityAndOnlyAdvertisedCapabilities() {
        val result = """{"protocol":"AURORA/AGENT/1","hostname":"pc","os":"windows","arch":"amd64",
            "agentVersion":"0.8.0","features":["files","clipboard","lockState"],"displays":[]}""".replace("\n", "")
        val caps = exchange("system.capabilities", result, client::queryCapabilities) as AuroraAgentClient.AgentCapabilities
        assertTrue(caps.supportsFiles && caps.supportsClipboard && caps.supportsLockState)
        assertFalse(caps.supportsPower || caps.supportsTerminal)
        assertNull(exchange("system.capabilities", result.replace("AGENT/1", "AGENT/2"), client::queryCapabilities))
        assertNull(exchange("system.capabilities", result.replace("\"files\"", "true"), client::queryCapabilities))
    }

    @Test
    fun lockStatePreservesUnknownAndLegacyCurtain() {
        fun state(data: String) = exchange("system.lockState", data, client::queryLockState) { assertTrue(it.isEmpty()) }
        assertEquals(LockState.Locked, state("""{"locked":true,"supported":false,"sessionStateKnown":true}"""))
        assertEquals(LockState.Unknown, state("""{"locked":false,"supported":true,"sessionStateKnown":false}"""))
        assertEquals(LockState.Unknown, state("""{"locked":false,"supported":false}"""))
        assertEquals(LockState.Locked, state("""{"locked":false,"supported":true,"lockCurtain":true}"""))
        assertEquals(LockState.Unlocked, state("""{"locked":false,"supported":true}"""))
        assertEquals(LockState.Unknown, state("""{"locked":"false","supported":true}"""))
    }

    @Test
    fun wrongPinOrOneWayTlsNeverGetsAnApplicationFrame() = runBlocking {
        for (mutual in listOf(true, false)) {
            listener(mutual).use { server ->
                val expected = if (mutual) "00".repeat(32) else pin
                val reply = async(Dispatchers.IO) { client.setClipboard(Endpoint("127.0.0.1", expected, server.localPort), "sample") }
                (server.accept() as SSLSocket).use { socket ->
                    socket.soTimeout = 3000
                    try {
                        assertEquals(-1, socket.inputStream.read())
                    } catch (timeout: SocketTimeoutException) {
                        throw timeout
                    } catch (_: IOException) {
                        // A certificate alert or an immediate transport close are both acceptable.
                    }
                }
                assertFalse(reply.await())
            }
        }
    }

    @Test
    fun missingIdentityMalformedPinAndOversizedClipboardNeverConnect() = runBlocking {
        val empty = files.newFolder("empty")
        ServerSocket(0, 1, loopback).use { server ->
            server.soTimeout = 300
            val endpoint = Endpoint("127.0.0.1", pin, server.localPort)
            assertNull(AuroraAgentClient(AuroraIdentityStore(empty)).queryCapabilities(endpoint))
            assertTrue(empty.listFiles()!!.isEmpty())
            store.loadOrCreate()
            for (invalid in listOf("", "00", "g".repeat(64), pin + "00")) {
                assertNull(client.queryCapabilities(endpoint.copy(pin = invalid)))
            }
            assertFalse(client.setClipboard(endpoint, "界".repeat(90_000)))
            assertFalse(client.setClipboard(endpoint, "bad\u0000text"))
            try {
                server.accept().close()
                fail("Unexpected socket connection")
            } catch (_: SocketTimeoutException) {
                // Local validation must run before opening the TCP transport.
            }
        }
    }

    @Test
    fun plaintextEndpointOnlyReceivesTlsClientHello() = runBlocking {
        store.loadOrCreate()
        ServerSocket(0, 1, loopback).use { server ->
            server.soTimeout = 5000
            val reply = async(Dispatchers.IO) { client.queryCapabilities(Endpoint("127.0.0.1", pin, server.localPort)) }
            server.accept().use { socket ->
                socket.soTimeout = 3000
                assertEquals(0x16, socket.getInputStream().read())
                socket.getOutputStream().write("not TLS\n".encodeToByteArray())
            }
            assertNull(reply.await())
            server.soTimeout = 250
            try {
                server.accept().close()
                fail("Unexpected plaintext retry")
            } catch (_: SocketTimeoutException) {
                // No second connection.
            }
        }
    }

    @Test
    fun uploadKeepsOneAuthenticatedChannelAcrossLoopbackRelay() = runBlocking {
        val bytes = ByteArray(104_321) { it.toByte() }
        listener().use { server ->
            ServerSocket(0, 1, loopback).use { relay ->
                relay.soTimeout = 5000
                val pending = async(Dispatchers.IO) {
                    client.uploadFileBytes(Endpoint("127.0.0.1", pin, relay.localPort), "sample.bin", bytes)
                }
                relay.accept().use { downstream ->
                    java.net.Socket(loopback, server.localPort).use { upstream ->
                        downstream.soTimeout = 5000
                        upstream.soTimeout = 5000
                        val outbound = async(Dispatchers.IO) {
                            runCatching { downstream.getInputStream().copyTo(upstream.getOutputStream()) }
                        }
                        val inbound = async(Dispatchers.IO) {
                            runCatching { upstream.getInputStream().copyTo(downstream.getOutputStream()) }
                        }
                        (server.accept() as SSLSocket).use { socket ->
                            socket.soTimeout = 5000
                            val input = socket.inputStream.bufferedReader()
                            val collected = java.io.ByteArrayOutputStream()
                            var frames = 0
                            while (collected.size() < bytes.size) {
                                val frame = Json.parseToJsonElement(input.readLine()).jsonObject
                                assertFalse("auth" in frame)
                                assertEquals("fs.upload", frame.getValue("method").jsonPrimitive.content)
                                val params = frame.getValue("params").jsonObject
                                assertEquals(collected.size().toString(), params["offset"].toString())
                                assertEquals((frames++ == 0).toString(), params["truncate"].toString())
                                val block = java.util.Base64.getDecoder().decode(params.getValue("dataBase64").jsonPrimitive.content)
                                collected.write(block)
                                val result = """{"written":${block.size},"totalSize":${collected.size()}}"""
                                val reply = """{"jsonrpc":"2.0","id":${frame["id"]},"result":$result}""" + "\n"
                                socket.outputStream.write(reply.encodeToByteArray())
                            }
                            assertTrue(frames > 1)
                            assertArrayEquals(bytes, collected.toByteArray())
                        }
                        assertTrue(pending.await())
                        downstream.close()
                        upstream.close()
                        inbound.await()
                        outbound.await()
                    }
                }
            }
        }
        Unit
    }

    @Test
    fun rejectsUnpairedClientAndNeverFallsBackToAnonymousTls() = runBlocking {
        val other = AuroraIdentityStore(files.newFolder("unpaired"))
        other.loadOrCreate()
        listener().use { server ->
            server.enabledProtocols = arrayOf("TLSv1.2")
            val result = async(Dispatchers.IO) {
                AuroraAgentClient(other).getClipboard(Endpoint("127.0.0.1", pin, server.localPort))
            }
            (server.accept() as SSLSocket).use { socket ->
                socket.soTimeout = 3000
                try {
                    socket.startHandshake()
                    fail("Unpaired identity accepted")
                } catch (_: javax.net.ssl.SSLException) {
                    // Trust store contains only the paired client.
                }
            }
            assertNull(result.await())
        }
    }

    @Test
    fun cancellationClosesTransportDuringHandshake() = runBlocking {
        store.loadOrCreate()
        ServerSocket(0, 1, loopback).use { server ->
            server.soTimeout = 5000
            val pending = async(Dispatchers.IO) { client.queryCapabilities(Endpoint("127.0.0.1", pin, server.localPort)) }
            server.accept().use { socket ->
                socket.soTimeout = 3000
                assertEquals(0x16, socket.getInputStream().read())
                withTimeout(2000) { pending.cancelAndJoin() }
                assertTrue(pending.isCancelled)
                assertTrue(socket.getInputStream().readBytes().size < 8192)
            }
        }
    }

    @Test
    fun powerAndClipboardRequirePositiveAcknowledgement() {
        val dryRun: suspend (Endpoint) -> Boolean = { client.sendPowerAction(it, "lock", dryRun = true) }
        assertEquals(true, exchange("system.power", """{"accepted":true,"action":"lock"}""", dryRun) {
            assertEquals("true", it["dryRun"].toString())
        })
        assertEquals(false, exchange("system.power", """{"accepted":true,"action":"sleep"}""", dryRun))
        assertEquals(false, exchange("clipboard.set", """{"ok":"true"}""", { client.setClipboard(it, "sample") }))
    }
}
