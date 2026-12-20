// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.AuroraNative.Unlock
import io.github.blowingwind05.aurora.core.AuroraNative.Unlock.Action
import io.github.blowingwind05.aurora.core.AuroraNative.Unlock.Event
import io.github.blowingwind05.aurora.core.AuroraNative.Unlock.Mode
import io.github.blowingwind05.aurora.core.AuroraNative.Unlock.Status
import io.github.blowingwind05.aurora.core.AuroraUnlockController
import io.github.blowingwind05.aurora.core.DeviceSecretKey
import io.github.blowingwind05.aurora.core.InMemoryUnlockSecretStore
import io.github.blowingwind05.aurora.protocol.AuroraAgentClient
import io.github.blowingwind05.aurora.protocol.AuroraAgentClient.LockState
import io.github.blowingwind05.aurora.protocol.AuroraAgentClient.LockStateSnapshot
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.delay
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonObject
import org.junit.Assert.*
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class UnlockControllerTest {
    private val curtain = LockStateSnapshot(locked = true, sessionStateKnown = true)
    private val focused = LockStateSnapshot(locked = true, supported = true, focusSupported = true,
        passwordFocused = true, sessionStateKnown = true)
    private val legacy = LockStateSnapshot(locked = true, supported = true, sessionStateKnown = true)
    private val unlocked = LockStateSnapshot(supported = true, sessionStateKnown = true)

    @Test fun nativeValidationUsesPrintableStandardUtf8AndByteLimit() {
        assertTrue(Unlock.validSecret(" PIN 密码 🙂 "))
        assertTrue(Unlock.validSecret("a".repeat(512)))
        assertTrue(Unlock.validSecret("🙂".repeat(128)))
        assertFalse(Unlock.validSecret("🙂".repeat(129)))
        for (invalid in listOf("", "a\n", "\u0000", "\u007f", "\u0085", "\u2028", "\u2029", "\uD800"))
            assertFalse(Unlock.validSecret(invalid))
        assertFalse(Unlock.validSecret(byteArrayOf(0xC0.toByte(), 0xAF.toByte())))
        assertFalse(Unlock.validSecret(byteArrayOf(0xF0.toByte(), 0x9F.toByte())))
    }

    @Test fun nativeCurtainTransitionsAndDeadlines() {
        Unlock(verifyDelayMs = 30, focusPollMs = 10, maxFocusPolls = 3).use { machine ->
            assertTrue(machine.isIdle)
            assertEquals(Action.QUERY_LOCK, machine.step(Event.START_AUTO).action)
            assertTrue(machine.isBusy)
            val wake = machine.step(Event.LOCK_REPLY, locked = true, sessionStateKnown = true)
            assertEquals(Action.SEND_WAKE, wake.action)
            assertEquals(1600, wake.deadlineMs)
            assertEquals(Action.NONE, machine.step(Event.WAKE_SENT, delivered = true).action)
            val wait = machine.step(Event.WAKE_ACK, delivered = true)
            assertEquals(Action.WAIT_TIMER, wait.action)
            assertEquals(10, wait.delayMs)
            assertEquals(1630, wait.deadlineMs)
            assertEquals(Action.QUERY_LOCK, machine.step(Event.TIMER).action)
            val direct = machine.step(Event.LOCK_REPLY, locked = true, supported = true,
                focusSupported = true, passwordFocused = true, sessionStateKnown = true)
            assertEquals(Mode.DIRECT, direct.mode)
            assertEquals(Action.SEND_SECRET, direct.action)
            val verify = machine.step(Event.SECRET_SENT, delivered = true)
            assertEquals(30, verify.delayMs)
            assertEquals(1690, verify.deadlineMs)
            machine.step(Event.INPUT_ACK, delivered = true)
            assertEquals(Action.QUERY_LOCK, machine.step(Event.TIMER).action)
            val done = machine.step(Event.LOCK_REPLY, supported = true, sessionStateKnown = true)
            assertTrue(done.finished)
            assertEquals(Status.UNLOCKED, done.status)
            assertFalse(machine.isBusy)
            assertEquals(Action.NONE, machine.step(Event.START_AUTO).action)
            assertEquals(Action.QUERY_LOCK, machine.step(Event.START_MANUAL).action)
            machine.setRemoteWindows(false)
            assertEquals(Mode.GENERIC, machine.step(Event.LOCK_REPLY, locked = true, supported = true).mode)
            machine.step(Event.RESET)
            assertTrue(machine.isIdle)
        }
    }

    private inner class Fixture(
        scope: TestScope,
        windows: Boolean = true,
        query: suspend () -> LockStateSnapshot,
        acceptKeys: Boolean = true,
    ) {
        val store = InMemoryUnlockSecretStore()
        val key = DeviceSecretKey("network", "owner", "host")
        val events = mutableListOf<Pair<Long, String>>()
        val states = mutableListOf<Pair<Boolean, Status>>()
        val samples = mutableListOf<LockStateSnapshot>()
        val sentBuffers = mutableListOf<ByteArray>()
        var ready = true
        val controller = AuroraUnlockController(scope, store, key, windows, { ready }, query,
            sendKey = { vk, down ->
                events += scope.testScheduler.currentTime to "${vk.toString(16)}${if (down) "+" else "-"}"
                acceptKeys
            },
            sendUtf8Text = {
                events += scope.testScheduler.currentTime to "text:${it.decodeToString()}"
                sentBuffers += it
                true
            },
            onSnapshot = { samples += it },
            onState = { busy, status -> states += busy to status },
            verifyDelayMs = 30, focusPollMs = 10, maxFocusPolls = 3)

        init { store.savePassword(key, "密🙂", autoUnlockEnabled = true) }
        fun assertFinished(status: Status) {
            assertFalse(controller.isBusy)
            assertEquals(false to status, states.last())
            assertTrue(sentBuffers.all { bytes -> bytes.all { it == 0.toByte() } })
        }
    }

    @Test fun windowsCurtainWakesOncePollsForFocusAndSubmitsDirectly() = runTest {
        val replies = ArrayDeque(listOf(curtain, curtain, focused, unlocked))
        val f = Fixture(this, query = { replies.removeFirst() })
        assertTrue(f.controller.triggerAutoUnlock())
        assertFalse(f.controller.triggerAutoUnlock())
        advanceUntilIdle()
        assertEquals(listOf(0L to "20+", 0L to "20-", 20L to "text:密🙂",
            100L to "d+", 100L to "d-"), f.events)
        assertEquals(listOf(curtain, curtain, focused, unlocked), f.samples)
        f.assertFinished(Status.UNLOCKED)
        f.controller.close()
    }

    @Test fun curtainTimeoutNeverSendsSecret() = runTest {
        val f = Fixture(this, query = { curtain })
        f.controller.triggerAutoUnlock()
        advanceUntilIdle()
        assertEquals(listOf(0L to "20+", 0L to "20-"), f.events)
        assertEquals(4, f.samples.size)
        f.assertFinished(Status.NO_FOCUS)
        f.controller.close()
    }

    @Test fun stalledFocusQueryExpiresPhaseDeadline() = runTest {
        var reads = 0
        val f = Fixture(this, query = {
            if (++reads > 1) delay(10_000L)
            curtain
        })
        f.controller.triggerAutoUnlock()
        advanceUntilIdle()
        assertEquals(1630L, testScheduler.currentTime)
        assertEquals(listOf(0L to "20+", 0L to "20-"), f.events)
        f.assertFinished(Status.UNSUPPORTED)
        f.controller.close()
    }

    @Test fun windowsLegacyFallbackUsesLeftControlAndExactDelays() = runTest {
        val replies = ArrayDeque(listOf(legacy, unlocked))
        val f = Fixture(this, query = { replies.removeFirst() })
        f.controller.triggerManualUnlock()
        advanceUntilIdle()
        assertEquals(listOf(0L to "20+", 0L to "20-", 480L to "a2+", 480L to "41+",
            480L to "41-", 480L to "a2-", 480L to "8+", 480L to "8-",
            540L to "text:密🙂", 620L to "d+", 620L to "d-"), f.events)
        f.assertFinished(Status.UNLOCKED)
        f.controller.close()
    }

    @Test fun genericFallbackUsesBackspaceAndExactDelays() = runTest {
        val replies = ArrayDeque(listOf(legacy, unlocked))
        val f = Fixture(this, windows = false, query = { replies.removeFirst() })
        f.controller.triggerManualUnlock()
        advanceUntilIdle()
        assertEquals(listOf(0L to "8+", 0L to "8-", 450L to "text:密🙂",
            530L to "d+", 530L to "d-"), f.events)
        f.assertFinished(Status.UNLOCKED)
        f.controller.close()
    }

    @Test fun manualAttemptCanFollowAnAlreadyFinishedAutoAttempt() = runTest {
        val replies = ArrayDeque(listOf(unlocked, focused, unlocked))
        val f = Fixture(this, query = { replies.removeFirst() })
        assertTrue(f.controller.triggerAutoUnlock())
        advanceUntilIdle()
        f.assertFinished(Status.NONE)
        assertTrue(f.events.isEmpty())
        assertFalse(f.controller.triggerAutoUnlock())
        assertTrue(f.controller.triggerManualUnlock())
        advanceUntilIdle()
        assertEquals(listOf(0L to "text:密🙂", 80L to "d+", 80L to "d-"), f.events)
        f.assertFinished(Status.UNLOCKED)
        f.controller.close()
    }

    @Test fun autoRequiresReadinessAndEnabledPreferenceAndSavedSecret() = runTest {
        val f = Fixture(this, query = { unlocked })
        f.ready = false
        assertFalse(f.controller.triggerAutoUnlock())
        f.ready = true
        f.store.setAutoUnlockEnabled(f.key, false)
        assertFalse(f.controller.triggerAutoUnlock())
        f.store.clearPassword(f.key)
        assertFalse(f.controller.triggerManualUnlock())
        f.store.savePassword(f.key, "1234", true)
        assertTrue(f.controller.triggerAutoUnlock())
        advanceUntilIdle()
        f.assertFinished(Status.NONE)
        f.controller.close()
    }

    @Test fun cancelDuringFallbackPreventsRemainingKeystrokes() = runTest {
        val f = Fixture(this, query = { legacy })
        f.controller.triggerAutoUnlock()
        runCurrent()
        advanceTimeBy(200)
        f.controller.cancelAttempt()
        advanceUntilIdle()
        assertEquals(listOf(0L to "20+", 0L to "20-"), f.events)
        f.assertFinished(Status.NONE)
        f.controller.close()
    }

    @Test fun rejectedWakeNeverReachesSecretSubmission() = runTest {
        val f = Fixture(this, query = { curtain }, acceptKeys = false)
        f.controller.triggerAutoUnlock()
        advanceUntilIdle()
        f.assertFinished(Status.REJECTED)
        assertTrue(f.sentBuffers.isEmpty())
        f.controller.close()
    }

    @Test fun lockSnapshotParsesOptionalFieldsAndSafelyRejectsMalformedBooleans() {
        fun parse(json: String) = AuroraAgentClient.parseLockStateSnapshot(Json.parseToJsonElement(json).jsonObject)
        assertEquals(curtain, parse("""{"locked":true,"supported":false,"sessionStateKnown":true}"""))
        assertEquals(focused, parse("""{"locked":true,"supported":true,"focusSupported":true,"passwordFocused":true,"sessionStateKnown":true}"""))
        assertEquals(unlocked, parse("""{"locked":false,"supported":true,"sessionStateKnown":true}"""))
        assertEquals(LockStateSnapshot(), parse("{}"))
        assertEquals(LockState.Locked, curtain.reportedLockState)
        assertEquals(LockState.Unlocked, unlocked.reportedLockState)
        assertEquals(LockState.Unknown, parse("""{"locked":"false","sessionStateKnown":true}""").reportedLockState)
        assertEquals(LockState.Unknown, LockStateSnapshot(queryFailed = true).reportedLockState)
    }

    @Test fun secretStorageIsolatesAccountsHostsAndNormalizesBlankScope() {
        val store = InMemoryUnlockSecretStore()
        val key = DeviceSecretKey("t", "o", "h")
        val otherKeys = listOf(DeviceSecretKey("t2", "o", "h"), DeviceSecretKey("t", "o2", "h"),
            DeviceSecretKey("t", "o", "h2"), DeviceSecretKey("to", "", "h"))
        assertFalse(store.hasSavedPassword(key))
        assertFalse(store.autoUnlockEnabled(key))
        store.savePassword(key, "密码", true)
        assertTrue(store.hasSavedPassword(key))
        assertTrue(store.autoUnlockEnabled(key))
        assertEquals("密码", store.loadPassword(key)!!.decodeToString())
        val copy = store.loadPassword(key)!!
        copy.fill(0)
        assertEquals("密码", store.loadPassword(key)!!.decodeToString())
        for (other in otherKeys) {
            assertNull(store.loadPassword(other))
            assertFalse(store.autoUnlockEnabled(other))
            store.savePassword(other, "different")
        }
        assertThrows(IllegalArgumentException::class.java) { store.savePassword(key, "\n", true) }
        assertEquals("密码", store.loadPassword(key)!!.decodeToString())
        store.setAutoUnlockEnabled(key, false)
        assertTrue(store.hasSavedPassword(key))
        assertFalse(store.autoUnlockEnabled(key))
        store.clearPassword(key)
        assertNull(store.loadPassword(key))
        assertFalse(store.autoUnlockEnabled(key))
        otherKeys.forEach { assertEquals("different", store.loadPassword(it)!!.decodeToString()) }
        store.savePassword(DeviceSecretKey(null, " ", "h"), "blank")
        assertEquals("blank", store.loadPassword(DeviceSecretKey("", null, "h"))!!.decodeToString())
    }
}
