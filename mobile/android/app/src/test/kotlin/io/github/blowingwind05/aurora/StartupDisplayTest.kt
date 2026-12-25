// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.model.*
import io.github.blowingwind05.aurora.viewmodel.accountBinding
import io.github.blowingwind05.aurora.viewmodel.mergedDevice
import io.github.blowingwind05.aurora.core.AuroraNative
import org.junit.Assert.*
import org.junit.Test

class StartupDisplayTest {
    @Test fun emptyInitialMapIsDifferentFromRemoval() {
        val map = FirstPeerList()
        assertFalse(map.pending(null, false, 0))
        assertTrue(map.pending("a", false, 400))
        assertTrue(map.pending("a", false, 14_625))
        assertFalse(map.pending("a", true, 17_751))
        assertFalse(map.pending("a", false, 18_000))
        assertTrue(map.pending("b", false, 18_001))
        assertFalse(map.pending("b", false, 48_001))
    }

    private val account = AccountProfile("local-profile", "Alex", "alex@example.org", "work",
        "100.64.0.1", avatarUrl = "https://avatars.githubusercontent.com/u/123")
    private val owner = displayHash(accountBinding(account)!!)
    private val host = AuroraDevice("private-id", "Desktop", online = true, lanAddress = "192.168.0.1",
        certSha256Hex = "private-pin", supportsClipboard = true)
    private val cold = StartupDisplay(HomePhase.Checking, HomePreview.read(null))
    private val saved = cold.observe("Running", account, owner).discovered(listOf(host), false)

    @Test fun knownDesktopSurvivesMissedRepliesAndRestartButNotNetworkRemoval() {
        val known = KnownDesktop("desktop-uuid", "Studio", "windows", host.wallpaperId, "F".repeat(64))
        val encoded = KnownDesktop.encode(mapOf("peer" to known))
        val catalog = KnownDesktop.read(encoded)
        val offline = catalog.missingDesktops(listOf("peer", "unrelated"), emptyList()).single()
        assertEquals("Studio", offline.name)
        assertEquals(known, catalog["peer"])
        assertFalse(offline.online)
        assertFalse(offline.canStream)
        assertNull(offline.tailscaleAddress)
        assertNull(offline.certSha256Hex)
        assertTrue(catalog.missingDesktops(listOf("other"), emptyList()).isEmpty())
        assertTrue(catalog.missingDesktops(listOf("peer"), listOf(host.copy(id = "peer"))).isEmpty())
        assertTrue(catalog.missingDesktops(listOf("peer"), listOf(host.copy(hostUuid = "DESKTOP-UUID"))).isEmpty())
        assertTrue(KnownDesktop.read(null).missingDesktops(listOf("peer"), emptyList()).isEmpty())
    }

    @Test fun knownPeerMergesWithLiveLanAndRecoversWithoutDuplicates() {
        val saved = KnownDesktop("pc", "Studio", "windows", host.wallpaperId, null).offline("node")
        val live = saved.copy(online = true, canStream = true, tailscaleAddress = "100.64.0.2")
        fun merge(vararg devices: AuroraDevice): AuroraDevice {
            val candidates = devices.map {
                AuroraNative.PresenceCandidate("presence:pc", null, it.tailnetPeerId != null, it.online, it.canStream)
            }
            return mergedDevice(devices.toList(), candidates, AuroraNative.mergePresence(candidates).single())
        }
        assertFalse(merge(saved).online)
        val local = merge(host, saved)
        assertTrue(local.online && local.canStream)
        assertEquals("node", local.tailnetPeerId)
        assertNull(local.tailscaleAddress)
        assertEquals(host.lanAddress, local.lanAddress)
        assertEquals(live.tailscaleAddress, merge(host, live).tailscaleAddress)
    }

    @Test fun upgradeWithoutPreviewWaitsForIdentityAndDiscovery() {
        var display = cold
        for (status in listOf("NoState", "Starting", null, "Starting", "Running")) {
            display = display.observe(status)
            assertTrue(display.pendingIdentity)
            assertNull(display.preview)
        }
        display = display.observe("Running", account, owner)
        assertEquals(HomePhase.Discovering, display.phase)
        assertEquals(display, display.discovered(emptyList(), warming = true))
        assertEquals(HomePhase.Ready, display.discovered(emptyList(), warming = false).phase)
        assertEquals(saved, display.discovered(listOf(host), warming = true))
    }

    @Test fun pairedLanCanReplaceOnlyItsOwnPreviewWhileStarting() {
        val live = host.copy(serverUuid = "server-a")
        val other = live.copy(id = "other", serverUuid = "server-b")
        val cache = saved.discovered(listOf(live, other), false).preview!!
        assertFalse(cache.encode().contains("server-a"))
        val initial = cold.copy(preview = cache)
        val key = "A".repeat(64)
        val ready = initial.withLanResults(listOf(live, other), owner, coverKey = { key }) {
            if (it == "server-a") "private-pin" else null
        }
        assertEquals(mapOf(live.id to key), ready.coverKeys)
        assertEquals(ready.coverKeys, ready.observe("Starting", account, owner).coverKeys)
        assertEquals(ready.coverKeys, ready.observe("Running", account, owner, true).coverKeys)
        assertTrue(ready.observe("Starting", account, "other").coverKeys.isEmpty())
        assertEquals(setOf(live.id), ready.earlyLanIds)
        assertEquals(listOf(cache.devices.last()), ready.remainingCards(listOf(live.copy(name = "Renamed"))))
        assertEquals(ready.earlyLanIds, ready.observe("Starting", account, owner).earlyLanIds)
        assertEquals(ready.earlyLanIds, ready.observe("Running", account, owner, true).earlyLanIds)
        assertTrue(ready.observe("NeedsLogin").earlyLanIds.isEmpty())
        assertTrue(ready.observe("Starting", account, "other").earlyLanIds.isEmpty())
        assertTrue(ready.withLanResults(emptyList(), owner) { "private-pin" }.earlyLanIds.isEmpty())
        assertTrue(initial.withLanResults(listOf(live), owner) { "wrong" }.earlyLanIds.isEmpty())
        assertTrue(initial.withLanResults(listOf(host), owner) { "private-pin" }.earlyLanIds.isEmpty())
    }

    @Test fun previewCannotSupplyAuthorizationOrActionTargets() {
        val raw = saved.preview!!.encode()
        for (value in listOf(account.address, account.id, account.avatarUrl, host.id, host.lanAddress!!,
            host.certSha256Hex!!, "online", "Clipboard", "canStream")) assertFalse(raw.contains(value))
        val restored = cold.copy(preview = HomePreview.read(raw))
        assertEquals(saved.preview, restored.preview)
        val ui = AuroraUiState(startup = restored)
        assertFalse(ui.signedIn)
        assertNull(ui.activeAccount)
        assertTrue(ui.devices.isEmpty())
        assertNull(ui.selectedDevice)
        assertNull(HomePreview.read(raw.dropLast(3)))
    }

    @Test fun onlyOpaqueCoverNamesSurviveDiskRestore() {
        val key = "A1".repeat(32)
        val display = saved.copy(coverKeys = mapOf(host.id to key)).discovered(listOf(host), false)
        val raw = display.preview!!.encode()
        assertEquals(key, HomePreview.read(raw)?.devices?.single()?.coverKey)
        assertFalse(raw.contains(host.id))
        assertNull(HomePreview.read(raw.replace(key, "../other.jpg")))
        assertTrue(display.observe("Running", account, "other").coverKeys.isEmpty())
    }

    @Test fun disconnectKeepsOnlyPreviewAndReconnectWaitsForNewResults() {
        val lost = saved.observe(null)
        assertEquals(HomePhase.Reconnecting, lost.phase)
        assertEquals(saved.preview, lost.preview)
        assertEquals(lost, lost.discovered(emptyList(), false))
        val reconnect = lost.observe("Running", account, owner)
        assertEquals(HomePhase.Discovering, reconnect.phase)
        assertEquals(saved.preview, reconnect.discovered(emptyList(), true).preview)
        assertTrue(reconnect.discovered(emptyList(), false).preview!!.devices.isEmpty())
    }

    @Test fun freshInstallAndLogoutReachLoginAndOwnerChangeDropsDevices() {
        for (start in listOf(cold, saved)) {
            val out = start.observe("NeedsLogin")
            assertEquals(HomePhase.SignedOut, out.phase)
            assertFalse(out.pendingIdentity)
            assertNull(out.preview)
        }
        for (other in listOf(account.copy(id = "other"), account.copy(login = "other"),
            account.copy(network = "other"))) {
            val nextOwner = displayHash(accountBinding(other)!!)
            assertNull(saved.observe("Starting", other, nextOwner).preview)
            assertTrue(saved.observe("Running", other, nextOwner).preview!!.devices.isEmpty())
        }
    }
}
