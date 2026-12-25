// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.protocol.AuroraAgentClient
import io.github.blowingwind05.aurora.protocol.AuroraAgentClient.Endpoint
import io.github.blowingwind05.aurora.protocol.AuroraAgentClient.LockState
import io.github.blowingwind05.aurora.protocol.AuroraIdentityStore
import io.github.blowingwind05.aurora.protocol.AuroraProtocolClient
import io.github.blowingwind05.aurora.protocol.DesktopCoverCache
import io.github.blowingwind05.aurora.viewmodel.CoverPoller
import io.github.blowingwind05.aurora.core.AuroraNative
import java.awt.image.BufferedImage
import java.io.ByteArrayOutputStream
import javax.imageio.ImageIO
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
import java.io.DataInputStream
import java.io.DataOutputStream
import java.security.MessageDigest
import java.util.Base64
import java.util.UUID
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Proxy
import java.net.ProxySelector
import java.net.SocketAddress
import java.net.URI
import java.net.ServerSocket
import java.net.SocketTimeoutException
import java.security.KeyStore
import javax.net.ssl.KeyManagerFactory
import javax.net.ssl.SSLContext
import javax.net.ssl.SSLServerSocket
import javax.net.ssl.SSLSocket
import javax.net.ssl.TrustManagerFactory

class AuroraAgentTlsTest {
    @Test
    fun responseRequiresMatchedNumericIdAndOnlyAnObjectResult() {
        fun decode(frame: String) = AuroraAgentClient.companionResult(Json.parseToJsonElement(frame).jsonObject, 7L)
        val good = """{"jsonrpc":"2.0","id":7,"result":{}}"""
        assertTrue(decode(good).isEmpty())
        for (bad in listOf(
            good.replace("2.0", "2.0\\u0000"),
            good.replace("2.0", "1.0"),
            good.replace("7", "8"),
            good.replace("7", "\"7\""),
            """{"jsonrpc":"2.0","id":7,"result":{},"error":null}""",
            """{"jsonrpc":"2.0","id":7,"result":{},"error":{}}""",
            """{"jsonrpc":"2.0","id":7,"error":{}}""",
            """{"jsonrpc":"2.0","id":7,"result":null}""",
            """{"jsonrpc":"2.0","id":7,"result":[]}""",
            """{"jsonrpc":"2.0","id":7}""",
        )) assertThrows(IOException::class.java) { decode(bad) }
    }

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

    // Inspect actual bytes on the authenticated loopback peer, including client masking.
    private class Peer(socket: SSLSocket) {
        val input = DataInputStream(socket.inputStream)
        val output = DataOutputStream(socket.outputStream)

        @Suppress("DEPRECATION")
        fun headers(expected: String): Map<String, String> {
            assertEquals(expected, input.readLine())
            return generateSequence { input.readLine() }.takeWhile { it.isNotEmpty() }
                .associate { it.substringBefore(':').lowercase() to it.substringAfter(':').trim() }
        }

        fun upgrade(): Peer {
            val headers = headers("GET /rpc HTTP/1.1")
            assertEquals("websocket", headers["upgrade"]?.lowercase())
            assertEquals("upgrade", headers["connection"]?.lowercase())
            assertEquals("13", headers["sec-websocket-version"])
            assertNull(headers["sec-websocket-protocol"])
            assertNull(headers["sec-websocket-extensions"])
            val key = headers.getValue("sec-websocket-key") + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
            val accept = Base64.getEncoder().encodeToString(MessageDigest.getInstance("SHA-1").digest(key.encodeToByteArray()))
            output.writeBytes("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n" +
                "Connection: Upgrade\r\nSec-WebSocket-Accept: $accept\r\n\r\n")
            return this
        }

        fun read(method: String): JsonObject {
            assertEquals(0x81, input.readUnsignedByte())
            val flags = input.readUnsignedByte()
            assertTrue(flags >= 128)
            val length = when (val n = flags and 127) {
                126 -> input.readUnsignedShort()
                127 -> Math.toIntExact(input.readLong())
                else -> n
            }
            val mask = ByteArray(4).also { input.readFully(it) }
            val data = ByteArray(length).also { input.readFully(it) }
            for (i in data.indices) data[i] = (data[i].toInt() xor mask[i % 4].toInt()).toByte()
            val message = data.decodeToString(throwOnInvalidSequence = true)
            assertFalse('\n' in message)
            val frame = Json.parseToJsonElement(message).jsonObject
            assertEquals("2.0", frame.getValue("jsonrpc").jsonPrimitive.content)
            assertEquals(method, frame.getValue("method").jsonPrimitive.content)
            return frame
        }

        fun send(message: String) {
            val bytes = message.encodeToByteArray()
            output.writeByte(0x81)
            when {
                bytes.size < 126 -> output.writeByte(bytes.size)
                bytes.size <= 65535 -> { output.writeByte(126); output.writeShort(bytes.size) }
                else -> { output.writeByte(127); output.writeLong(bytes.size.toLong()) }
            }
            output.write(bytes)
        }

        fun reply(frame: JsonObject, result: String) =
            send("""{"jsonrpc":"2.0","id":${frame["id"]},"result":$result}""")

        fun negotiate(session: String) {
            reply(read("system.capabilities"), """{"protocol":"AURORA/AGENT/1","hostname":"pc","os":"windows","arch":"amd64","agentVersion":"1","features":["clipboard","clipboardV3"]}""")
            val subscribe = read("clipboard.subscribe")
            assertTrue(subscribe.getValue("params").jsonObject.isEmpty())
            reply(subscribe, """{"ok":true,"session":"$session"}""")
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
                val peer = Peer(socket).upgrade()
                val frame = peer.read(method)
                assertEquals(setOf("jsonrpc", "method", "id", "params"), frame.keys)
                assertEquals(method, frame.getValue("method").jsonPrimitive.content)
                check(frame.getValue("params").jsonObject)
                peer.reply(frame, result)
            }
            reply.await()
        }
    }

    @Test
    fun clipboardSubscriptionPushAndSeparateAuthenticatedBodies() = runBlocking {
        val session = UUID.randomUUID().toString()
        val id = UUID.randomUUID().toString()
        val bytes = ByteArray(70000) { it.toByte() }
        listener().use { server ->
            val worker = async(Dispatchers.IO) {
                client.clipboardSession(Endpoint("127.0.0.1", pin, server.localPort)) { link ->
                    assertEquals("true", link.incoming.receive()["cancel"].toString())
                    assertArrayEquals(bytes, link.download(id, bytes.size))
                    link.send(buildJsonObject { put("applied", id) })
                    link.upload(id, bytes)
                    link.ping()
                }
            }
            (server.accept() as SSLSocket).use { socket ->
                socket.soTimeout = 5000
                val peer = Peer(socket).upgrade()
                peer.negotiate(session)
                peer.send("""{"jsonrpc":"2.0","method":"clipboard.changed","params":{"ok":true,"cancel":true}}""")
                fun body(method: String, mime: String, response: ByteArray) {
                    (server.accept() as SSLSocket).use { data ->
                        data.soTimeout = 5000
                        val http = Peer(data)
                        val headers = http.headers("$method /clipboard/$id HTTP/1.1")
                        assertEquals(store.loadOrCreate().certificate, data.session.peerCertificates.first())
                        assertEquals(session, headers["x-aurora-session"])
                        assertEquals("close", headers["connection"]?.lowercase())
                        if (method == "PUT") {
                            assertEquals("application/octet-stream", headers["content-type"])
                            assertEquals(bytes.size.toString(), headers["content-length"])
                            assertArrayEquals(bytes, ByteArray(bytes.size).also { http.input.readFully(it) })
                        }
                        http.output.writeBytes("HTTP/1.1 200 OK\r\nContent-Type: $mime\r\n" +
                            "Connection: close\r\nContent-Length: ${response.size}\r\n\r\n")
                        http.output.write(response)
                    }
                }
                body("GET", "application/octet-stream", bytes)
                val applied = peer.read("clipboard.sync")
                assertEquals(id, applied.getValue("params").jsonObject.getValue("applied").jsonPrimitive.content)
                peer.reply(applied, """{"ok":true}""")
                body("PUT", "application/json", """{"ok":true,"applied":"$id"}""".encodeToByteArray())
                peer.reply(peer.read("ping"), "{}")
                worker.await()
            }
        }
    }

    @Test
    fun missingSubscriptionCapabilityClosesWithoutFallback() = runBlocking {
        listener().use { server ->
            val worker = async(Dispatchers.IO) {
                runCatching {
                    client.clipboardSession(Endpoint("127.0.0.1", pin, server.localPort)) {
                        fail("Unexpected clipboard subscription")
                    }
                }.exceptionOrNull()
            }
            (server.accept() as SSLSocket).use { socket ->
                socket.soTimeout = 5000
                val peer = Peer(socket).upgrade()
                peer.reply(peer.read("system.capabilities"),
                    """{"protocol":"AURORA/AGENT/1","hostname":"pc","os":"windows","arch":"amd64","agentVersion":"1","features":["clipboard"]}""")
                assertTrue(worker.await() is IllegalArgumentException)
                assertEquals(-1, peer.input.read())
            }
        }
    }

    @Test
    fun foregroundCancellationClosesPendingClipboardRead() = runBlocking {
        listener().use { server ->
            val worker = async(Dispatchers.IO) {
                client.clipboardSession(Endpoint("127.0.0.1", pin, server.localPort)) { link ->
                    link.incoming.receive()
                }
            }
            (server.accept() as SSLSocket).use { socket ->
                socket.soTimeout = 5000
                val peer = Peer(socket).upgrade()
                peer.negotiate(UUID.randomUUID().toString())
                withTimeout(2000) { worker.cancelAndJoin() }
                assertTrue(worker.isCancelled)
                assertEquals(-1, peer.input.read())
            }
        }
    }

    @Test
    fun agentDoesNotConsultSystemProxyEvenForLoopbackRelay() {
        val previous = ProxySelector.getDefault()
        val calls = java.util.concurrent.atomic.AtomicInteger()
        try {
            ProxySelector.setDefault(object : ProxySelector() {
                override fun select(uri: URI): List<Proxy> {
                    calls.incrementAndGet()
                    val type = if (uri.scheme == "socket") Proxy.Type.SOCKS else Proxy.Type.HTTP
                    return listOf(Proxy(type, InetSocketAddress(loopback, 1)))
                }
                override fun connectFailed(uri: URI, sa: SocketAddress, ioe: IOException) = Unit
            })
            val state = exchange("system.lockState", """{"locked":true,"sessionStateKnown":true}""", client::queryLockState)
            assertEquals(LockState.Locked, state)
            assertEquals(0, calls.get())
        } finally {
            ProxySelector.setDefault(previous)
        }
    }

    @Test
    fun loopbackUsesPairedIdentityAndOnlyAdvertisedCapabilities() {
        val result = """{"protocol":"AURORA/AGENT/1","hostname":"pc","os":"windows","arch":"amd64",
            "agentVersion":"0.8.0","features":["files","clipboard","lockState"],"displays":[]}""".replace("\n", "")
        val caps = exchange("system.capabilities", result, client::queryCapabilities) as AuroraAgentClient.AgentCapabilities
        assertTrue(caps.supportsFiles && caps.supportsClipboard && caps.supportsLockState)
        assertFalse(caps.supportsPower || caps.supportsTerminal)
        val extra = caps.copy(features = setOf("terminal", "power", "files\u0000", "Clipboard", "lockStateX"))
        assertTrue(extra.supportsPower && extra.supportsTerminal)
        assertFalse(extra.supportsFiles || extra.supportsClipboard || extra.supportsLockState)
        assertNull(exchange("system.capabilities", result.replace("AGENT/1", "AGENT/2"), client::queryCapabilities))
        assertNull(exchange("system.capabilities", result.replace("\"files\"", "true"), client::queryCapabilities))
    }

    @Test
    fun lockStateRequiresExplicitObservation() {
        fun state(data: String) = exchange("system.lockState", data, client::queryLockState) { assertTrue(it.isEmpty()) }
        assertEquals(LockState.Locked, state("""{"locked":true,"supported":false,"sessionStateKnown":true}"""))
        assertEquals(LockState.Unknown, state("""{"locked":false,"supported":true,"sessionStateKnown":false}"""))
        assertEquals(LockState.Unknown, state("""{"locked":false,"supported":false}"""))
        assertEquals(LockState.Unknown, state("""{"locked":false,"supported":true,"lockCurtain":true}"""))
        assertEquals(LockState.Unlocked, state("""{"locked":false,"supported":true,"sessionStateKnown":true}"""))
        assertEquals(LockState.Unknown, state("""{"locked":"false","supported":true,"sessionStateKnown":true}"""))
    }

    @Test
    fun lockStateSnapshotPreservesCurtainAndPasswordFocusFields() {
        fun state(data: String) = exchange("system.lockState", data, client::queryLockStateSnapshot) {
            assertTrue(it.isEmpty())
        } as AuroraAgentClient.LockStateSnapshot
        val curtain = state("""{"locked":true,"supported":false,"sessionStateKnown":true}""")
        assertTrue(curtain.locked && curtain.sessionStateKnown)
        assertFalse(curtain.supported || curtain.focusSupported || curtain.passwordFocused || curtain.queryFailed)
        val focus = state("""{"locked":true,"supported":true,"focusSupported":true,"passwordFocused":true,"sessionStateKnown":true}""")
        assertTrue(focus.locked && focus.supported && focus.focusSupported && focus.passwordFocused && focus.sessionStateKnown)
        assertFalse(focus.queryFailed)
        assertEquals(AuroraAgentClient.LockStateSnapshot(), state("{}"))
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
                            val peer = Peer(socket).upgrade()
                            val collected = java.io.ByteArrayOutputStream()
                            var frames = 0
                            while (collected.size() < bytes.size) {
                                val frame = peer.read("fs.upload")
                                assertFalse("auth" in frame)
                                assertEquals("fs.upload", frame.getValue("method").jsonPrimitive.content)
                                val params = frame.getValue("params").jsonObject
                                assertEquals(collected.size().toString(), params["offset"].toString())
                                assertEquals((frames++ == 0).toString(), params["truncate"].toString())
                                val block = java.util.Base64.getDecoder().decode(params.getValue("dataBase64").jsonPrimitive.content)
                                collected.write(block)
                                val result = """{"written":${block.size},"totalSize":${collected.size()}}"""
                                peer.reply(frame, result)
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
    fun desktopCoverUsesPairedIdentityAndConditionalJpeg() = runBlocking {
        val protocol = AuroraProtocolClient(store)
        assertArrayEquals(intArrayOf(524288, 960, 120000, 3500), AuroraNative.wallpaperLimits)
        val jpeg = jpeg(16)
        val hash = java.security.MessageDigest.getInstance("SHA-256").digest(jpeg)
            .joinToString("") { "%02X".format(it) }
        suspend fun request(expected: String, paired: Int, revision: String, code: Int, size: Int? = null, renew: (suspend () -> Boolean)? = null): ByteArray? {
            listener().use { server ->
                val response = async(Dispatchers.IO) {
                    protocol.fetchAuroraWallpaper("127.0.0.1", server.localPort, pin, expected, revision, renew)
                }
                fun serve(path: String, status: Int, bytes: ByteArray, size: Int = bytes.size) {
                    (server.accept() as SSLSocket).use { socket ->
                        socket.soTimeout = 3000
                        val reader = socket.inputStream.bufferedReader()
                        val line = reader.readLine()
                        assertTrue(line, line.startsWith("GET /$path"))
                        while (!reader.readLine().isNullOrEmpty()) Unit
                        val head = "HTTP/1.1 $status Test\r\nConnection: close\r\n" +
                            "Content-Type: image/jpeg\r\nContent-Length: $size\r\n\r\n"
                        socket.outputStream.write(head.encodeToByteArray() + bytes)
                    }
                }
                serve("serverinfo?", 200, ("<root status_code='200'><uniqueid>pc</uniqueid>" +
                    "<hostname>PC</hostname><appversion/><PairStatus>$paired</PairStatus></root>").encodeToByteArray())
                if (code > 0) {
                    val body = if (code == 200) jpeg else byteArrayOf()
                    serve("aurora-wallpaper?revision=$revision&", code, body, size ?: body.size)
                }
                return response.await()
            }
        }
        assertArrayEquals(jpeg, request("PC", 1, "", 200))
        assertArrayEquals(byteArrayOf(), request("pc", 1, hash, 204))
        assertNull(request("other", 1, "", 0) { error("wrong UUID must not renew") })
        assertArrayEquals(jpeg, request("pc", 0, "", 200) { true })
        assertNull(request("pc", 0, "", 0) { false })
        assertNull(request("pc", 0, "", 0))
        assertNull(request("pc", 1, "", 404))
        assertNull(request("pc", 1, "", 200, size = 524289))
        listener().use { server ->
            val rejected = async(Dispatchers.IO) {
                protocol.fetchAuroraWallpaper("127.0.0.1", server.localPort, "0".repeat(64), "pc")
            }
            (server.accept() as SSLSocket).use { socket ->
                socket.soTimeout = 3000
                assertThrows(IOException::class.java) { socket.startHandshake() }
            }
            assertNull(rejected.await())
        }
        val empty = files.newFolder("no-identity")
        assertNull(AuroraProtocolClient(AuroraIdentityStore(empty))
            .fetchAuroraWallpaper("127.0.0.1", 1, pin, "pc"))
        assertTrue(empty.listFiles()!!.isEmpty())
    }

    private fun jpeg(width: Int) = ByteArrayOutputStream().also {
        ImageIO.write(BufferedImage(width, 8, BufferedImage.TYPE_INT_RGB), "jpeg", it)
    }.toByteArray()

    @Test
    fun discoveryChecksOriginalJpegBeforeOpeningAnyRoute() = runBlocking {
        val dir = files.newFolder("presence-covers")
        var decodes = 0
        fun cache() = DesktopCoverCache(dir, "owner", "pc", pin) {
            decodes++
            ImageIO.read(it.inputStream())?.width
        }
        val jpeg = jpeg(48)
        val digest = java.security.MessageDigest.getInstance("SHA-256").digest(jpeg)
            .joinToString("") { "%02x".format(it) }
        val hint = digest.take(16)
        val poller = CoverPoller(this, { 0L }, 120_000) {}
        val first = cache()
        assertTrue(poller.needsFetch(first, hint, null, true) { fail() })
        assertEquals(48, first.refresh(listOf({ jpeg })))
        val cold = cache()
        val images = mutableListOf<Int>()
        assertFalse(poller.needsFetch(cold, hint, null, true) { images.add(it) })
        assertEquals(listOf(48), images)
        assertFalse(poller.needsFetch(cache(), hint, cold.revision, true) { fail() })
        assertEquals(2, decodes)
        assertTrue(poller.needsFetch(cache(), "0".repeat(16), cold.revision, true) { fail() })
        assertTrue(dir.listFiles()!!.single().delete())
        assertTrue(poller.needsFetch(cache(), hint, cold.revision, true) { fail() })
    }

    @Test
    fun desktopCoverIsolatedAtomicCacheAndRouteFallback() = runBlocking {
        val dir = files.newFolder("covers")
        fun cache(account: String = "a", uuid: String = "pc", cert: String = pin) =
            DesktopCoverCache(dir, account, uuid, cert) { bytes ->
                val img = ImageIO.read(bytes.inputStream())
                img?.width?.takeIf { AuroraNative.wallpaperValid(bytes, it, img.height) }
            }
        val c = cache()
        assertNull(c.read())
        val first = jpeg(24)
        assertEquals(24, c.refresh(listOf({ assertEquals("", it); null }, { first })))
        assertArrayEquals(first, dir.listFiles()!!.single().readBytes())
        assertEquals(24, cache(uuid = "PC").read())
        assertNull(cache("b").read())
        assertNull(cache(uuid = "pc2").read())
        assertNull(cache(cert = "A".repeat(64)).read())
        val hash = java.security.MessageDigest.getInstance("SHA-256").digest(first)
            .joinToString("") { "%02X".format(it) }
        assertNull(c.refresh(listOf({ assertEquals(hash, it); byteArrayOf() }, { error("204 retried") })))
        assertTrue(c.confirmed)
        assertNull(c.refresh(listOf({ byteArrayOf(1) }, { jpeg(961) })))
        assertFalse(c.confirmed)
        assertEquals(24, cache().read())
        val stale = async { c.refresh(listOf({ coroutineContext[kotlinx.coroutines.Job]!!.cancel(); jpeg(32) })) }
        stale.join()
        assertTrue(stale.isCancelled)
        assertEquals(24, cache().read())
        assertEquals(48, c.refresh(listOf({ jpeg(48) }, { error("LAN hit retried") })))
        assertEquals(48, cache().read())
        assertEquals(1, dir.listFiles()!!.size)
    }

    @Test
    fun clipboardUsesStrictFieldsAndUtf8ByteLimit() {
        val limit = "é".repeat(128 * 1024)
        assertTrue(exchange("clipboard.get", """{"text":"$limit"}""", client::getClipboard) == limit)
        assertEquals("", exchange("clipboard.get", """{"text":""}""", client::getClipboard))
        for (field in listOf("null", "42", "true", "[]", """ "a\u0000b" """, "\"$limit!\"")) {
            assertTrue(exchange("clipboard.get", """{"text":$field}""", client::getClipboard) == null)
        }
        assertEquals(true, exchange("clipboard.set", """{"ok":true}""", { client.setClipboard(it, limit) }))
        assertEquals(false, exchange("clipboard.set", """{"ok":1}""", { client.setClipboard(it, "") }))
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
