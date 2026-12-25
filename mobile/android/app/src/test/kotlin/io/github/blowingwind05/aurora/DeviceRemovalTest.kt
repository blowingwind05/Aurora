// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.core.AuroraNative.PresenceCandidate
import io.github.blowingwind05.aurora.model.*
import io.github.blowingwind05.aurora.viewmodel.*
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.withContext
import org.junit.Assert.*
import org.junit.Test

class DeviceRemovalTest {
    private val account = AccountProfile("profile", "Alex", "alex@example.org", "work", "")
    private val owner = displayHash(accountBinding(account)!!)
    private val known = KnownDesktop("aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa", "电脑", "windows",
        WallpaperChoice.BuiltInPresets.first().id, "A".repeat(64))
    private val pc = known.offline("peer")
    private val catalog = mapOf(pc.id to known)
    private val state = AuroraUiState(
        activeAccount = account, signedIn = true, activeSheet = SheetKind.DeviceMore,
        devices = listOf(pc), selectedDeviceId = pc.id,
        startup = StartupDisplay().observe("Running", account, owner)
            .copy(coverKeys = mapOf(pc.id to known.coverKey!!)).discovered(listOf(pc), false),
    )
    private val target = requireNotNull(state.removalTarget())

    @Test fun nativeSelectionSeparatesHostAndPresenceAndRejectsInvalidOrLiveRows() {
        val item = PresenceCandidate("desk", "host", true, false, false)
        val batch = listOf(item, item.copy(identity = "old", host = "HOST", mesh = false),
            item.copy(identity = "DESK", host = null), item.copy(host = "other"),
            item.copy(identity = "host", host = "desk"), item.copy(identity = "", host = null))
        assertArrayEquals(intArrayOf(0, 1, 2), AuroraNative.forgetPresence(batch, 0))
        for (index in listOf(-1, batch.lastIndex, batch.size))
            assertTrue(AuroraNative.forgetPresence(batch, index).isEmpty())
        assertTrue(AuroraNative.forgetPresence(emptyList(), 0).isEmpty())
        assertTrue(AuroraNative.forgetPresence(batch + item.copy(live = true), 0).isEmpty())
        assertTrue(AuroraNative.forgetPresence(batch + batch[1].copy(stream = true), 0).isEmpty())
    }

    @Test fun removesUnlistedAndProvisionalAliasesButPreservesDifferentHostsAndUserSettings() {
        val history = mapOf(
            pc.id to known.copy(trustedHost = "paired"),
            "unlisted" to known.copy(name = "旧名称", presence = known.presence.uppercase()),
            "alias" to known.copy(presence = "old", trustedHost = "PAIRED"),
            "different" to known.copy(trustedHost = "different"),
            "same-name" to known.copy(presence = "unrelated"),
        )
        val cards = listOf(pc.copy(tailnetPeerId = null), history.getValue("alias").offline("alias")
            .copy(lanAddress = "192.168.0.2", tailscaleAddress = "100.64.0.2", publicIpv6 = "2001:db8::2"),
            history.getValue("same-name").offline("same-name"))
        val before = state.copy(devices = cards, startup = state.startup.discovered(cards, false),
            hostProfiles = mapOf(pc.hostUuid to HostStreamProfile(pc.hostUuid, fps = 120)),
            deviceUnlockPreferences = mapOf(pc.id to DeviceUnlockPreferences(true, true)))
        val result = requireNotNull(before.forgetOffline(target, history, emptyList()))
        assertEquals(setOf(pc.id, "unlisted", "alias"), result.ids)
        assertEquals(setOf("different", "same-name"), KnownDesktop.read(KnownDesktop.encode(result.catalog)).keys)
        assertEquals(cards.last(), result.state.devices.single())
        assertEquals("same-name", result.state.selectedDeviceId)
        assertEquals(before.hostProfiles, result.state.hostProfiles)
        assertTrue(result.state.startup.coverKeys.isEmpty())
        assertNull(result.state.activeSheet)
        assertEquals(1, HomePreview.read(result.state.startup.preview!!.encode())!!.devices.size)
    }

    @Test fun lastCardStaysGoneAcrossRestartAndMeshOnlyRefreshUntilValidNewReply() {
        val result = requireNotNull(state.forgetOffline(target, catalog, emptyList()))
        assertTrue(result.state.devices.isEmpty())
        val restored = HomePreview.read(result.state.startup.preview!!.encode())!!
        assertTrue(restored.devices.isEmpty())
        assertTrue(StartupDisplay(HomePhase.Checking, restored).observe("Running", account, owner)
            .discovered(emptyList(), warming = true).preview!!.devices.isEmpty())
        val history = KnownDesktop.read(KnownDesktop.encode(result.catalog))
        assertTrue(history.missingDesktops(listOf(pc.id), emptyList()).isEmpty())
        assertNull(KnownDesktop.fromReply(pc, null, history[pc.id]))

        val request = AuroraNative.encodePresenceRequest(ByteArray(16) { 7 })
        val reply = request.copyOf().apply {
            this[17] = 2
            fill(0xaa.toByte(), 34, 50)
            this[50] = 1
            "新名称".encodeToByteArray().copyInto(this, 52)
        }
        val ip = "100.64.0.37"
        val stale = AuroraNative.encodePresenceRequest(ByteArray(16) { 8 })
        assertNull(AuroraNative.decodePresenceReply(reply, stale, "", ip))
        val hit = requireNotNull(AuroraNative.decodePresenceReply(reply, request, "", ip))
        val live = AuroraDevice(pc.id, hit.name, online = true, canStream = hit.hosting,
            tailnetPeerId = pc.id, tailscaleAddress = ip, presenceUuid = hit.uuid, hostUuid = hit.uuid)
        val again = requireNotNull(KnownDesktop.fromReply(live, null, history[pc.id]))
        assertEquals(known.presence, again.presence)
        assertEquals("新名称", again.name)
        assertNull(again.coverKey)
        assertNull(again.offline(pc.id).tailscaleAddress)
        assertNull(again.offline(pc.id).serverUuid)
    }

    @Test fun staleConfirmationCannotFollowAccountPeerOrSelectionChanges() {
        val other = known.offline("other")
        for (changed in listOf(
            state.copy(activeAccount = account.copy(login = "other")),
            state.copy(activeAccount = account.copy(network = "other")),
            state.copy(activeAccount = account.copy(id = "other")),
            state.copy(signedIn = false), state.copy(switchingAccountId = "other"),
            state.copy(devices = listOf(other)), state.copy(selectedDeviceId = "gone"),
            state.copy(activeSheet = null), state.copy(devices = listOf(pc.copy(presenceUuid = "new"))),
            state.copy(devices = listOf(pc.copy(online = true))),
            state.copy(devices = listOf(pc.copy(canStream = true))),
        )) assertNull(changed.forgetOffline(target, catalog, emptyList()))
        assertNull(state.forgetOffline(target, mapOf(pc.id to known.copy(presence = "new")), emptyList()))
        assertNull(state.forgetOffline(target, emptyMap(), emptyList()))
    }

    @Test fun freshEvidenceBlocksRemovalEvenBeforeScanPublication() {
        val live = pc.copy(id = "lan", online = true, tailnetPeerId = null, hostUuid = "server",
            serverUuid = "server", lanAddress = "192.168.1.2")
        assertNull(state.copy(devices = listOf(pc, live)).forgetOffline(target, catalog, emptyList()))
        val history = mapOf(pc.id to known.copy(trustedHost = "server"),
            "old" to known.copy(presence = "alias", trustedHost = "server"))
        for (reply in listOf(DiscoveryReply(known.presence), DiscoveryReply("alias", "old"),
            DiscoveryReply("reassigned", pc.id)))
            assertNull(state.forgetOffline(target, history, listOf(reply)))
        // Unauthenticated LAN serverinfo alone cannot identify the paired host.
        assertNotNull(state.copy(devices = listOf(pc, live.copy(presenceUuid = "other")))
            .forgetOffline(target, history, emptyList()))
        val changed = live.copy(tailnetPeerId = pc.id, presenceUuid = "other")
        assertNull(KnownDesktop.fromReply(changed, null, history[pc.id])!!.trustedHost)
    }

    @Test fun queuedLanReplyAlreadyCountsBeforeAProbeSlotOpens() = runTest {
        val pending = mutableListOf<DiscoveryReply>()
        var started = 0
        val scan = launch {
            probeAsReceived<String, String>({ emit ->
                repeat(8) { emit("unrelated-$it") }
                delay(20)
                emit(known.presence)
            }, { _, presence ->
                started++
                delay(100)
                presence
            }, onReceived = { pending += DiscoveryReply(it) }) { _, _ -> error("still probing") }
        }
        delay(10)
        assertNotNull(state.forgetOffline(target, catalog, pending))
        delay(20)
        assertEquals(8, started)
        assertNull(state.forgetOffline(target, catalog, pending))
        scan.cancel()
    }

    @Test fun cancelledScanCannotRestoreItsOldCatalogAfterRemoval() = runTest {
        var saved = catalog
        val scan = launch {
            probeConcurrently(listOf("unrelated"), { _, _ ->
                withContext(NonCancellable) { delay(100) }
                catalog
            }) { _, old -> saved = old }
        }
        delay(10)
        val removal = requireNotNull(state.forgetOffline(target, saved, emptyList()))
        scan.cancel()
        saved = removal.catalog
        scan.join()
        assertTrue(saved.isEmpty())
    }
}
