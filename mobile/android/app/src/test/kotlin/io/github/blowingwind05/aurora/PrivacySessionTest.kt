// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.core.PrivacySession
import io.github.blowingwind05.aurora.protocol.PrivacyStyle
import io.github.blowingwind05.aurora.viewmodel.encodePrivacyRgb
import io.github.blowingwind05.aurora.model.WallpaperChoice
import io.github.blowingwind05.aurora.model.WallpaperCrop
import org.junit.Assert.*
import org.junit.Test
import io.github.blowingwind05.aurora.protocol.AuroraIdentityStore
import io.github.blowingwind05.aurora.protocol.AuroraProtocolClient
import java.net.InetAddress
import java.nio.file.Files
import java.security.KeyStore
import javax.net.ssl.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.runBlocking

class PrivacySessionTest {
    @Test fun statusAndRestore() {
        val lane = PrivacySession()
        assertEquals(0L, lane.begin(1, false, true))
        assertEquals(0L, lane.begin(2, true, false))
        assertEquals("status", AuroraNative.privacyAction(PrivacySession.STATUS))
        val status = lane.begin(PrivacySession.STATUS, true, true)
        assertTrue(lane.finish(status, AuroraNative.privacyHttpMode(200, "display-off".toByteArray(), true), 10))
        assertEquals(2, lane.mode)
        assertTrue(lane.finish(lane.begin(1, true, true), -1, 20))
        assertTrue(lane.restoring)
        assertEquals(750L, lane.retryMs)
        assertFalse(lane.mismatch)
        assertTrue(lane.finish(lane.begin(PrivacySession.STATUS, true, true), 1, 800))
        assertFalse(lane.restoring)
        assertEquals(0L, lane.retryMs)
    }

    @Test fun saveAndRevocation() {
        val lane = PrivacySession()
        assertTrue(lane.finish(lane.begin(PrivacySession.STATUS, true, true), 0, 10))
        val live = AuroraNative.privacyHttpSave(204, 0, "live-update".toByteArray())
        assertEquals(PrivacySession.SAVED_LIVE, live)
        assertTrue(lane.finish(lane.begin(PrivacySession.SAVE, true, true), live, 20))
        assertEquals(live, lane.receipt)
        assertEquals(0, lane.mode)
        val save = lane.begin(PrivacySession.SAVE, true, true)
        lane.revoke()
        val fresh = lane.begin(PrivacySession.STATUS, true, true)
        assertFalse(lane.finish(save, live, 30))
        assertTrue(lane.finish(fresh, AuroraNative.privacyHttpMode(404, null, true), 40))
        assertEquals(350L, lane.retryMs)
        assertEquals(-1, AuroraNative.privacyHttpMode(404, null, false))
        assertEquals(-1, AuroraNative.privacyHttpMode(200, "on ".toByteArray(), false))
        assertTrue(lane.finish(lane.begin(PrivacySession.STATUS, true, true), PrivacySession.UNSUPPORTED, 500))
        assertEquals(PrivacySession.UNSUPPORTED, lane.mode)
        assertEquals(0L, lane.retryMs)
    }

    @Test fun cropAndRgbWireFormat() {
        assertArrayEquals(intArrayOf(0, 450, 800, 450), AuroraNative.privacyCrop(1600, 900, 2.0, .5, -.5))
        assertArrayEquals(intArrayOf(0, 150, 1600, 900), AuroraNative.privacyCrop(1600, 1200, 1.0, 0.0, 0.0))
        assertNull(AuroraNative.privacyCrop(100, 100, 3.1, 0.0, 0.0))
        assertEquals(WallpaperCrop(2f, .5f, -.5f), WallpaperCrop(2f, 4f, -4f).bounded(16f / 9))
        assertNull(AuroraNative.privacyStyleQuery("mountain-valley", null))
        assertNull(AuroraNative.privacyStyleQuery(null, "A".repeat(64)))
        val png = encodePrivacyRgb(16, 9) { y, pixels ->
            for (x in pixels.indices) pixels[x] = (x shl 16) or (y shl 8) or 255
        }
        assertEquals(2, png[25].toInt())
        val decoded = javax.imageio.ImageIO.read(png.inputStream())
        assertFalse(decoded.colorModel.hasAlpha())
        assertEquals(0xff0f08ff.toInt(), decoded.getRGB(15, 8))
        val random = java.util.Random(42)
        val noisy = encodePrivacyRgb(1920, 1080) { _, pixels ->
            for (i in pixels.indices) pixels[i] = random.nextInt()
        }
        assertTrue(noisy.size in 32769..PrivacyStyle.MAX_BYTES)
        assertEquals(1920, javax.imageio.ImageIO.read(noisy.inputStream()).width)
        assertThrows(IllegalArgumentException::class.java) { PrivacyStyle.Image(ByteArray(8_388_609)) }
    }

    @Suppress("DEPRECATION")
    @Test fun pinnedStatusAndSave() = runBlocking {
        val dir = Files.createTempDirectory("aurora-privacy-").toFile()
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
                val png = encodePrivacyRgb(16, 9) { _, pixels -> pixels.fill(0x123456) }
                val image = PrivacyStyle.Image(png)
                val hash = java.util.HexFormat.of().formatHex(java.security.MessageDigest.getInstance("SHA-256").digest(png))
                val cached = "aurora-privacy-appearance?action=cached&sha256=$hash"
                val fixture = async(Dispatchers.IO) {
                    val replies = listOf(
                        Triple("aurora-session-privacy?action=status", 404, ""),
                        Triple("aurora-session-privacy?action=on", 200, "on"),
                        Triple("aurora-privacy-appearance?action=save", 204, ""),
                        *Array(8) { Triple("aurora-privacy-appearance?action=preset&id=${it + 1}", 204, "") },
                        Triple(cached, 204, ""),
                        Triple(cached, 409, ""),
                        Triple("aurora-privacy-appearance?action=save", 204, ""),
                        Triple(cached, 500, ""),
                        Triple("aurora-privacy-appearance?action=save", 200, "saved"),
                    )
                    for ((target, code, body) in replies) {
                        (server.accept() as SSLSocket).use { peer ->
                            peer.soTimeout = 8000
                            peer.startHandshake()
                            val input = java.io.DataInputStream(peer.inputStream)
                            assertEquals("POST /$target HTTP/1.1", input.readLine())
                            val headers = generateSequence { input.readLine() }.takeWhile { it.isNotEmpty() }
                                .associate { it.substringBefore(':').lowercase() to it.substringAfter(':').trim() }
                            val upload = target.endsWith("action=save")
                            assertEquals(if (upload) hash else null, headers["x-aurora-privacy-sha256"])
                            val bytes = ByteArray(headers.getValue("content-length").toInt())
                            input.readFully(bytes)
                            assertArrayEquals(if (upload) png else byteArrayOf(), bytes)
                            if (upload) assertEquals("image/png", headers["content-type"])
                            val response = "HTTP/1.1 $code Reply\r\nConnection: close\r\n" +
                                "X-Aurora-Privacy-Apply: live-update\r\nContent-Length: ${body.length}\r\n\r\n$body"
                            peer.outputStream.write(response.toByteArray())
                            peer.outputStream.flush()
                        }
                    }
                }
                val api = AuroraProtocolClient(clients)
                val port = server.localPort
                suspend fun send(style: PrivacyStyle, last: String? = null) =
                    api.saveAuroraPrivacyAppearance(address, port, pin, style, last)
                assertEquals(PrivacySession.UNSUPPORTED, api.sendAuroraPrivacy(address, port, pin, PrivacySession.STATUS))
                assertEquals(1, api.sendAuroraPrivacy(address, port, pin, 1))
                assertEquals(PrivacySession.SAVED_LIVE, send(image))
                for (preset in WallpaperChoice.Screensavers)
                    assertEquals(PrivacySession.SAVED_LIVE, send(PrivacyStyle.Preset(preset.id), hash))
                assertEquals(PrivacySession.SAVED_LIVE, send(image, hash))
                assertEquals(PrivacySession.SAVED_LIVE, send(image, hash))
                assertEquals(5, send(image, hash))
                assertEquals(5, send(image, "0".repeat(64)))
                fixture.await()
            }
        } finally {
            dir.deleteRecursively()
        }
    }
}
