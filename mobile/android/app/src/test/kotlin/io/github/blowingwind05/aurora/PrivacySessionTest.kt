// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.core.PrivacySession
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
                val fixture = async(Dispatchers.IO) {
                    val replies = listOf(
                        Triple("aurora-session-privacy?action=status", 404, ""),
                        Triple("aurora-session-privacy?action=on", 200, "on"),
                        Triple("aurora-privacy-appearance?action=reset", 204, ""),
                        Triple("aurora-privacy-appearance?action=reset", 200, "saved"),
                    )
                    for ((target, code, body) in replies) {
                        (server.accept() as SSLSocket).use { peer ->
                            peer.soTimeout = 8000
                            peer.startHandshake()
                            val input = peer.inputStream.bufferedReader()
                            assertEquals("POST /$target HTTP/1.1", input.readLine())
                            while (!input.readLine().isNullOrEmpty()) { }
                            val response = "HTTP/1.1 $code Reply\r\nConnection: close\r\n" +
                                "X-Aurora-Privacy-Apply: live-update\r\nContent-Length: ${body.length}\r\n\r\n$body"
                            peer.outputStream.write(response.toByteArray())
                            peer.outputStream.flush()
                        }
                    }
                }
                val api = AuroraProtocolClient(clients)
                val port = server.localPort
                assertEquals(PrivacySession.UNSUPPORTED, api.sendAuroraPrivacy(address, port, pin, PrivacySession.STATUS))
                assertEquals(1, api.sendAuroraPrivacy(address, port, pin, 1))
                assertEquals(PrivacySession.SAVED_LIVE, api.saveAuroraPrivacyAppearance(address, port, pin, null))
                assertEquals(5, api.saveAuroraPrivacyAppearance(address, port, pin, null))
                fixture.await()
            }
        } finally {
            dir.deleteRecursively()
        }
    }
}
