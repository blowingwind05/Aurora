// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.AccountProfile
import io.github.blowingwind05.aurora.network.AuroraTailnetClient
import io.github.blowingwind05.aurora.protocol.AuroraIdentityStore
import io.github.blowingwind05.aurora.protocol.AuroraProtocolClient
import java.io.DataInputStream
import java.net.InetAddress
import java.net.ServerSocket
import kotlinx.coroutines.*
import kotlinx.coroutines.test.*
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

@OptIn(ExperimentalCoroutinesApi::class)
class GrantRenewalTest {
    @get:Rule val files = TemporaryFolder()
    private val pin = "ab".repeat(32)
    private val info = requireNotNull(AuroraProtocolClient.parseServerInfoXml(
        "<root status_code='200'><uniqueid>PC</uniqueid><hostname>PC</hostname><appversion/><PairStatus>1</PairStatus></root>".toByteArray(),
        48989, 48984, 5))
    private val success = GrantResult.Verified(pin, info, emptyList())

    @Test fun lanWinnerKeepsOnlyAnUnambiguousAuthenticatedPeer() {
        val lan = AuroraDevice("host-PC", "PC", online = true, lanAddress = "192.168.1.2",
            serverUuid = "PC", certSha256Hex = pin)
        val mesh = AuroraDevice("n123", "PC", online = true, canStream = false,
            tailscaleAddress = "100.64.1.1", tailnetPeerId = "n123")
        fun merge(vararg devices: AuroraDevice): AuroraDevice {
            val candidates = devices.map {
                AuroraNative.PresenceCandidate("presence:desk", it.serverUuid, it.tailscaleAddress != null,
                    it.online, it.canStream)
            }
            val row = AuroraNative.mergePresence(candidates).first { it.lan >= 0 }
            return mergedDevice(devices.toList(), candidates, row)
        }
        val merged = merge(lan, mesh)
        val revision = "0123456789abcdef"
        val versioned = mesh.copy(wallpaperRevision = revision)
        assertEquals(revision, merge(lan, versioned).wallpaperRevision)
        assertEquals(revision, merge(lan.copy(wallpaperRevision = revision), mesh).wallpaperRevision)
        assertEquals("", merge(lan, versioned.copy(certSha256Hex = "cd".repeat(32))).wallpaperRevision)
        assertEquals(lan.id, merged.id)
        assertEquals(pin, merged.certSha256Hex)
        assertEquals(GrantPeer("user", "n123", "100.64.1.1"), GrantPeer.from(merged, "user"))
        assertNull(GrantPeer.from(merge(lan), "user"))
        assertNull(GrantPeer.from(merge(lan, mesh.copy(certSha256Hex = "cd".repeat(32))), "user"))
        assertNull(GrantPeer.from(merge(lan, mesh, mesh.copy(id = "n456", tailnetPeerId = "n456")), "user"))
        assertNull(GrantPeer.from(merged, null))
    }

    @Test fun liveAccountAndNodeMustStillOwnTheAddress() {
        val owner = AccountProfile("id", "name", "user", "network", "100.64.1.2")
        val node = AuroraTailnetClient.PeerNode("n1", "PC", "100.64.1.1", true, "windows")
        val status = AuroraTailnetClient.TailnetStatusSnapshot("Running", "", owner.id, listOf(owner), listOf(node))
        val peer = GrantPeer(requireNotNull(accountBinding(owner)), node.id, node.ipv4)
        assertNull(peer.unavailable(status))
        assertEquals(GrantResult.Retry, peer.unavailable(null))
        assertEquals(GrantResult.Retry, peer.unavailable(status.copy(peers = listOf(node.copy(online = false)))))
        assertEquals(GrantResult.Stop, peer.unavailable(status.copy(profiles = listOf(owner.copy(login = "new")))))
        assertEquals(GrantResult.Stop, peer.unavailable(status.copy(peers = listOf(node.copy(id = "n2")))))
        assertEquals(GrantResult.Stop, peer.unavailable(status.copy(peers = listOf(node, node.copy(id = "n2")))))
    }

    @Test fun markerBindsIdentityAcrossRouteChanges() {
        val peer = GrantPeer("account", "n1", "100.64.1.1")
        val client = byteArrayOf(1)
        val key = peer.marker("PC", pin, client)
        assertEquals(key, peer.copy(address = "100.64.1.2").marker("pc", pin.uppercase(), client))
        assertNotEquals(key, peer.copy(account = "other").marker("PC", pin, client))
        assertNotEquals(key, peer.copy(id = "n2").marker("PC", pin, client))
        assertNotEquals(key, peer.marker("other", pin, client))
        assertNotEquals(key, peer.marker("PC", "cd".repeat(32), client))
        assertNotEquals(key, peer.marker("PC", pin, byteArrayOf(2)))
    }

    @Test fun onlyPinnedPairedSameUuidCanCommit() = runTest {
        val reply = AuroraProtocolClient.GrantExchangeResult(true, pin.uppercase(), emptyList())
        suspend fun verify(result: AuroraProtocolClient.GrantExchangeResult? = reply,
                           server: AuroraProtocolClient.ServerInfoSnapshot? = info,
                           stale: Boolean = false): GrantResult {
            var current = true
            return confirmGrant("pc", pin, { current }, { result }) {
                assertEquals(pin, it)
                current = !stale
                server
            }
        }
        assertEquals(success, verify())
        assertEquals(GrantResult.Stop, verify(server = info.copy(paired = false)))
        assertEquals(GrantResult.Stop, verify(server = info.copy(uniqueId = "other")))
        assertEquals(GrantResult.Stop, verify(stale = true))
        assertEquals(GrantResult.Retry, verify(server = null))
        assertEquals(GrantResult.Retry, verify(null))
        assertEquals(GrantResult.Stop, confirmGrant("pc", pin, { true },
            { reply.copy(hostCertSha256Hex = "cd".repeat(32)) }) { error("replaced pin") })
        assertEquals(GrantResult.Stop, verify(reply.copy(accepted = false, terminal = true)))
        assertEquals(GrantResult.Retry, verify(reply.copy(accepted = false)))
    }

    @Test fun firstFrameBackoffAndRefusalSurviveHandoff() = runTest {
        val renewal = GrantRenewal()
        var rendered = false
        val attempts = mutableListOf<Long>()
        fun start() = launch {
            renewal.run({ true }, { rendered }, { currentTime }) {
                attempts += currentTime
                when (attempts.size) {
                    1 -> GrantResult.Retry
                    2 -> success
                    else -> GrantResult.Stop
                }
            }
        }
        val initial = start()
        advanceTimeBy(500)
        assertTrue(attempts.isEmpty())
        rendered = true
        runCurrent()
        assertEquals(listOf(500L), attempts)
        advanceTimeBy(6000)
        initial.cancelAndJoin()
        start().join()
        start().join()
        assertEquals(listOf(500L, 5500L, 215500L), attempts)
    }

    @Test fun freshGrantCountsFromConfirmationAndLateReplyIsDiscarded() = runTest {
        val renewal = GrantRenewal()
        renewal.record(success, currentTime)
        advanceTimeBy(12000)
        var current = true
        renewal.run({ current }, { true }, { currentTime }) {
            assertEquals(210000L, currentTime)
            current = false
            success
        }
        var called = false
        renewal.run({ true }, { true }, { currentTime }) {
            called = true
            assertEquals(210000L, currentTime)
            GrantResult.Stop
        }
        assertTrue(called)
        assertTrue(AuroraNative.grantTerminal(0))
        assertTrue(AuroraNative.grantTerminal(6))
        assertFalse(AuroraNative.grantTerminal(7))
        assertFalse(AuroraNative.grantTerminal(-1))
    }

    @Test fun wrongScopePinOrRetiredSessionNeverSendsCertificate() = runBlocking {
        val store = AuroraIdentityStore(files.newFolder())
        val client = AuroraProtocolClient(store)
        val identity = store.loadOrCreate()
        val challenge = ByteArray(96) { (it + 1).toByte() }
        val digest = challenge.copyOfRange(32, 64)
        val leaf = digest.joinToString("") { "%02x".format(it) }
        val routes = ByteArray(98).also { it[0] = 3; digest.copyInto(it, 1) }
        for (case in 0..2) {
            val scope = challenge.copyOfRange(64, 96)
            if (case == 0) scope[0] = 0
            ServerSocket(0, 1, InetAddress.getByName("127.0.0.1")).use { server ->
                server.soTimeout = 5000
                val result = async(Dispatchers.IO) {
                    client.performLoopbackClientGrant(server.localPort, ByteArray(32), scope,
                        if (case == 1) pin else leaf, identity) { case != 2 }
                }
                server.accept().use { socket ->
                    socket.soTimeout = 4000
                    socket.getOutputStream().write(ByteArray(32))
                    val input = DataInputStream(socket.getInputStream())
                    input.readFully(ByteArray(32 + "AURORA/AUTH/1\n".length))
                    socket.getOutputStream().write(byteArrayOf(4) + challenge + routes)
                    assertEquals(-1, input.read())
                }
                assertTrue(result.await()?.terminal == true)
            }
        }
    }
}
