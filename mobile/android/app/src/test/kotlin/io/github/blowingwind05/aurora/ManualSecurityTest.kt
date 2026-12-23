// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import android.view.KeyEvent
import io.github.blowingwind05.aurora.media.PhysicalKeyboard
import io.github.blowingwind05.aurora.model.*
import io.github.blowingwind05.aurora.protocol.*
import io.github.blowingwind05.aurora.ui.screens.ShortcutHost
import java.io.IOException
import java.security.SecureRandom
import kotlinx.coroutines.*
import kotlinx.coroutines.test.*
import org.junit.Assert.*
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ManualSecurityTest {
    private val owner = SafetyOwner("account", "pc", "ab".repeat(32), "client")
    private val safety = SafetySession(owner, SecureRandom())
    private val device = AuroraDevice("host", "PC", online = true, serverUuid = owner.uuid, certSha256Hex = owner.pin)
    private val bound = ActiveStreamSession(device, HostStreamProfile("host"), "127.0.0.1", 49984,
        streamEpoch = 7, safetySessionId = safety.id, extendedKeyboardVisible = true)
    private val state = AuroraUiState(currentView = MobileView.Stream, activeSession = bound,
        activeAccount = AccountProfile("account", "name", "user", "network", "100.64.1.2"))

    @Test fun requiresBoundWindowsControlAndCorrectInputSurface() {
        fun allowed(active: ActiveStreamSession) = state.copy(activeSession = active).canRequestSas(bound, safety, false)
        assertTrue(allowed(bound))
        assertFalse(state.canRequestSas(bound, safety, true))
        assertTrue(state.copy(activeSession = bound.copy(extendedKeyboardVisible = false))
            .canRequestSas(bound, safety, true))
        for (invalid in listOf(bound.copy(watchOnly = true), bound.copy(streamEpoch = 8),
            bound.copy(safetySessionId = null), bound.copy(switchingDisplay = true), bound.copy(controlPort = 49985), bound.copy(remoteLocked = true),
            bound.copy(unlockBusy = true), bound.copy(connectionError = "offline"),
            bound.copy(device = device.copy(platform = "macOS")), bound.copy(device = device.copy(id = "other")),
            bound.copy(device = device.copy(serverUuid = "other")), bound.copy(device = device.copy(certSha256Hex = null))))
            assertFalse(allowed(invalid))
        assertFalse(state.copy(activeAccount = null).canRequestSas(bound, safety, false))
        assertFalse(state.copy(activeSheet = SheetKind.AddAccount).canRequestSas(bound, safety, false))
        assertFalse(state.copy(currentView = MobileView.Devices).canRequestSas(bound, safety, false))
    }

    @Test fun onlyTheExactReceiptIsSilent() {
        assertEquals("session=${safety.id}&action=sas", SafetyWire.query(safety.id, "sas"))
        assertThrows(IllegalArgumentException::class.java) { SafetyWire.query(safety.id + "&x=1", "sas") }
        assertThrows(IllegalArgumentException::class.java) { SafetyWire.query(safety.id, "sas&action=sas") }
        assertNull(SasResult.parse(200, "requested").message)
        for (code in listOf(0, 201, 202, 301, 400, 401, 403, 404, 409, 500, 503))
            assertNotNull(SasResult.parse(code, "requested").message)
        for (body in listOf(null, "", "requested\n", " requested", "REQUESTED", "pending", "unavailable", "failed"))
            assertNotNull(SasResult.parse(200, body).message)
    }

    @Test fun onlyExactSasPolicyReplyGetsThePolicyNotice() {
        val message = "被控电脑的系统策略未允许发送 Ctrl+Alt+Del。"
        val token = "policy-disabled"
        assertEquals(message, SasResult.parse(200, token).message)
        for (code in listOf(202, 400, 403, 404, 409, 500, 503))
            assertNotEquals(message, SasResult.parse(code, token).message)
        for (bad in listOf("$token\n", token.uppercase(), " $token"))
            assertEquals(SasResult.Unknown, SasResult.parse(200, bad))
        for (action in listOf("status", "gain-status", "finish", "mute-on", "lock-on"))
            assertEquals(SafetyReply.Result.Unknown, SafetyWire.parse(action, 200, token.toByteArray()))
    }

    @Test fun manualRequestNeverQueuesRetriesRestoresOrPersists() = runTest {
        val sent = mutableListOf<String>()
        val notices = mutableListOf<String>()
        var live = true
        val receipt = CompletableDeferred<SasResult>()
        val controller = SessionSafetyController(safety, this, post = { query ->
            assertFalse(query.contains("action=sas"))
            200 to (if (query.endsWith("gain-status")) "gain 80" else "ok 0 1 0 1 1 1").toByteArray()
        }, publish = {}, saved = { null }, persist = { _, _ -> fail() }, postSas = { id, valid ->
            assertTrue(valid())
            sent.add(id)
            if (sent.size == 2) throw IOException()
            receipt.await()
        })
        fun request() = controller.requestSas({ live }, { notices.add(it) })
        request()
        assertTrue(sent.isEmpty())
        controller.start()
        advanceUntilIdle()
        assertTrue(sent.isEmpty())
        notices.clear()
        request()
        request()
        assertEquals(listOf(safety.id), sent)
        assertEquals(1, notices.size)
        receipt.complete(SasResult.Requested)
        advanceUntilIdle()
        assertEquals(1, notices.size)
        assertEquals(1, sent.size)
        request()
        advanceUntilIdle()
        assertEquals(2, sent.size)
        assertEquals(SasResult.Unknown.message, notices.last())
        live = false
        request()
        live = true
        controller.retire()
        request()
        advanceUntilIdle()
        assertEquals(2, sent.size)
    }

    @Test fun retiringTheTransportCancelsInFlightAction() = runTest {
        val controller = SessionSafetyController(safety, this, post = { query ->
            200 to (if (query.endsWith("gain-status")) "gain 80" else "ok 0 1 0 1 1 1").toByteArray()
        }, publish = {}, saved = { null }, persist = { _, _ -> fail() }, postSas = { _, _ -> awaitCancellation() })
        controller.start()
        advanceUntilIdle()
        controller.requestSas({ true }) { fail(it) }
        controller.retire()
        advanceUntilIdle()
    }

    @Test fun physicalChordOnlyFiresOnceAndNeverBecomesOrdinaryDelete() {
        val ordinary = mutableListOf<Int>()
        val hardware = PhysicalKeyboard { vk, _, _ -> ordinary.add(vk); true }
        var actions = 0
        fun press(code: Int, flags: Int, down: Boolean = true, repeat: Int = 0) =
            hardware.handle(1, code, flags, down, repeat) { actions++ }
        val del = KeyEvent.KEYCODE_FORWARD_DEL
        assertTrue(press(del, 6))
        assertTrue(press(del, 6, repeat = 1))
        assertTrue(press(del, 6))
        assertTrue(press(del, 0, false))
        assertFalse(press(del, 7))
        assertFalse(hardware.handle(1, del, 6, true, 0))
        assertTrue(ordinary.isEmpty())
        assertTrue(press(del, 0))
        assertTrue(press(del, 0, false))
        assertTrue(press(KeyEvent.KEYCODE_DEL, 0))
        assertEquals(listOf(46, 46, 8), ordinary)
        assertEquals(1, actions)
    }

    @Test fun hostDeterminesTheShortcutBoardWithoutAnOptionalLayout() {
        for (platform in listOf("mac", "MacOS", "DARWIN", "macOS")) {
            val active = bound.copy(device = device.copy(platform = platform))
            assertEquals(HostPlatform.Mac, active.device.hostPlatform)
            assertFalse(active.windowsHost)
        }
        val mac = ShortcutHost.Mac.defaults().associateBy { it.name }
        assertEquals("Cmd+Shift+3", mac.getValue("截屏").chord)
        assertEquals("Cmd+Tab", mac.getValue("切换应用").chord)
        assertEquals("Cmd+Opt+Esc", mac.getValue("强制退出").chord)
        assertFalse("安全选项" in mac)
        assertEquals("PrtSc", ShortcutHost.Windows.defaults().single { it.name == "截屏" }.chord)
    }
}
