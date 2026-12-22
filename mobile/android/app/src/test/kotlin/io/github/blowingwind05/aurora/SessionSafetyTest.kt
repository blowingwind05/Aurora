// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.protocol.*
import java.security.SecureRandom
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.*
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class SessionSafetyTest {
    private val owner = SafetyOwner("account", "host", "pin", "client")
    private val session = SafetySession(owner, SecureRandom())
    private val ok = "ok 0 1 0 1 1 1"

    @Test fun canonicalRequestsAndExactReplies() {
        val id = session.id
        assertTrue(Regex("[0-9a-f]{32}").matches(id))
        assertNotEquals(id, SafetySession(owner, SecureRandom()).id)
        assertEquals("&auroraSafetySession=$id", SafetyWire.launchField(id))
        assertEquals("session=$id&action=lock-on", SafetyWire.query(id, "lock-on"))
        for (bad in listOf("", "A".repeat(32), id + "0", id + "&action=lock-on")) {
            assertThrows(IllegalArgumentException::class.java) { SafetyWire.query(bad, "status") }
        }
        for (bad in listOf("gain-01", "gain-101", "gain--1", "status&x=0", "lock")) {
            assertThrows(IllegalArgumentException::class.java) { SafetyWire.query(id, bad) }
        }
        fun parse(body: String, status: Int = 200, action: String = "status") =
            SafetyWire.parse(action, status, body.toByteArray())
        assertEquals(SafetyReply.Status(SafetySnapshot(false, true, false, true, true, true)), parse(ok))
        assertEquals(SafetyReply.Result.Pending, parse("pending", 202))
        assertEquals(SafetyReply.Result.Unsupported, parse("", 404))
        for (bad in listOf("$ok\n", "$ok ", "ok 0 1 0 0 0", "ok 1 1 1 1 1 2", "gain 42", "x".repeat(65))) {
            assertEquals(SafetyReply.Result.Unknown, parse(bad))
        }
        for (code in listOf(201, 202, 301, 403, 500)) assertEquals(SafetyReply.Result.Unknown, parse(ok, code))
        for (bad in listOf("gain 01", "gain 101", "gain -1", ok)) {
            assertEquals(SafetyReply.Result.Unknown, parse(bad, action = "gain-status"))
        }
        assertEquals(SafetyReply.Gain(0), parse("gain 0", action = "gain-0"))
        assertEquals(SafetyReply.Gain(100), parse("gain 100", action = "gain-status"))
    }

    @Test fun preferencesAreBoundToBothIdentitiesAndAccount() {
        for (other in listOf(owner.copy(account = "b"), owner.copy(uuid = "b"),
            owner.copy(pin = "b"), owner.copy(clientPin = "b"))) {
            assertNotEquals(owner.preferencePrefix, other.preferencePrefix)
        }
        assertNull(owner.copy(account = "").preferencePrefix)
    }

    private var state = SessionSafetyState()
    private val writes = mutableMapOf<SafetyOption, Int>()
    private val sent = mutableListOf<String>()
    private fun controller(scope: CoroutineScope, saved: Map<SafetyOption, Int> = emptyMap(),
        reply: suspend (String) -> String?) = SessionSafetyController(
        session, scope, post = { query ->
            assertTrue(query.startsWith("session=${session.id}&action="))
            val action = query.substringAfter("&action=")
            sent.add(action)
            reply(action)?.let { 200 to it.toByteArray() }
        }, publish = { state = it }, saved = saved::get, persist = { option, value -> writes[option] = value },
    )

    @Test fun waitsForAudioAndReadsBackPendingMuteWithoutResending() = runTest {
        var reads = 0
        val c = controller(this) {
            when (it) {
                "gain-status" -> "gain 80"
                "mute-on" -> "pending"
                "lock-on" -> "ok 1 1 1 1 1 1"
                "status" -> when (++reads) {
                    1 -> "starting 1 1 1 1 1 1"
                    2 -> "unavailable"
                    3 -> ok
                    4 -> "pending"
                    else -> "ok 1 1 0 1 1 1"
                }
                else -> error(it)
            }
        }
        c.start()
        runCurrent()
        assertNull(state.snapshot)
        assertEquals(listOf("status"), sent)
        advanceUntilIdle()
        c.change(SafetyOption.Mute, 1)
        runCurrent()
        assertEquals(false, state.snapshot?.muted)
        assertEquals(1, state.selected(SafetyOption.Mute))
        assertTrue(writes.isEmpty())
        c.change(SafetyOption.Lock, 1)
        advanceUntilIdle()
        assertEquals(true, state.snapshot?.muted)
        assertEquals(mapOf(SafetyOption.Mute to 1, SafetyOption.Lock to 1), writes)
        assertTrue(state.desired.isEmpty())
        assertEquals(1, sent.count { it == "mute-on" })
    }

    @Test fun reversalsCoalesceAndFailureRevealsLastConfirmedGain() = runTest {
        val mute = CompletableDeferred<String>()
        val gain = CompletableDeferred<String>()
        val last = CompletableDeferred<String>()
        val c = controller(this) {
            when (it) {
                "status", "mute-off" -> ok
                "gain-status" -> if (gain.isCompleted) "gain 30" else "gain 80"
                "mute-on" -> mute.await()
                "gain-30" -> gain.await()
                "gain-60" -> last.await()
                else -> error(it)
            }
        }
        c.start()
        advanceUntilIdle()
        c.change(SafetyOption.Mute, 1)
        c.change(SafetyOption.Gain, 30)
        runCurrent()
        for (value in listOf(0, 1, 0)) c.change(SafetyOption.Mute, value)
        for (value in listOf(40, 50, 60)) c.change(SafetyOption.Gain, value)
        assertEquals(0, state.selected(SafetyOption.Mute))
        assertEquals(60, state.selected(SafetyOption.Gain))
        assertEquals(80, state.gain)
        mute.complete("ok 1 1 0 1 1 1")
        gain.complete("gain 30")
        runCurrent()
        assertEquals(30, state.gain)
        assertEquals(60, state.selected(SafetyOption.Gain))
        last.complete("failed")
        advanceUntilIdle()
        assertEquals(30, state.selected(SafetyOption.Gain))
        assertEquals(30, writes[SafetyOption.Gain])
        assertEquals(0, writes[SafetyOption.Mute])
        assertEquals(listOf("mute-on", "mute-off"), sent.filter { it.startsWith("mute-") })
        assertEquals(listOf("gain-30", "gain-60"), sent.filter { it.matches(Regex("gain-[0-9]+")) })
        assertTrue(state.desired.isEmpty())
    }

    @Test fun restoreWaitsForCapabilityAndNeverPersistsAutomaticChanges() = runTest {
        val c = controller(this, mapOf(SafetyOption.Restore to 0, SafetyOption.Mute to 1,
            SafetyOption.Lock to 1, SafetyOption.Gain to 35)) {
            when (it) {
                "status" -> "ok 0 1 0 1 0 1"
                "lock-on" -> "ok 0 1 1 1 0 1"
                "mute-on" -> "ok 1 1 1 1 0 1"
                "gain-status" -> "gain 100"
                "gain-35" -> "gain 35"
                else -> error(it)
            }
        }
        c.start()
        advanceUntilIdle()
        assertEquals(true, state.snapshot?.lockOnEnd)
        assertEquals(true, state.snapshot?.muted)
        assertFalse(state.available(SafetyOption.Restore))
        assertEquals(35, state.gain)
        assertTrue(writes.isEmpty())
    }

    @Test fun wrongAcknowledgementAndRejectedWritesNeverCommit() = runTest {
        val c = controller(this) {
            when (it) {
                "status", "lock-on" -> ok
                "restore-off" -> "rejected"
                "mute-on" -> "failed"
                "gain-status" -> "gain 45"
                "gain-50" -> "gain 51"
                else -> error(it)
            }
        }
        c.start()
        advanceUntilIdle()
        for ((option, value) in mapOf(SafetyOption.Lock to 1, SafetyOption.Restore to 0,
            SafetyOption.Gain to 50, SafetyOption.Mute to 1)) {
            c.change(option, value)
            advanceUntilIdle()
        }
        assertFalse(state.snapshot!!.muted)
        assertFalse(state.snapshot!!.lockOnEnd)
        assertTrue(state.snapshot!!.restoreAudio)
        assertEquals(51, state.gain)
        assertTrue(writes.isEmpty())
    }

    @Test fun staleReplyCannotAffectReplacementAndFinishIsExplicit() = runTest {
        val gate = CompletableDeferred<String>()
        val c = controller(this) {
            when (it) {
                "status", "finish" -> ok
                "gain-status" -> "unsupported"
                "lock-on" -> gate.await()
                else -> error(it)
            }
        }
        c.start()
        runCurrent()
        c.change(SafetyOption.Lock, 1)
        runCurrent()
        c.change(SafetyOption.Mute, 1)
        c.retire()
        gate.complete("ok 0 1 1 1 1 1")
        advanceUntilIdle()
        assertTrue(writes.isEmpty())
        assertFalse(sent.contains("finish"))
        assertFalse(sent.contains("mute-on"))
        assertTrue(c.finish())
        assertFalse(c.finish())
        assertEquals(1, sent.count { it == "finish" })
    }

    @Test fun oldHostDoesNotAcquireControlsOrFakeFinish() = runTest {
        val c = controller(this) { "unsupported" }
        c.start()
        advanceUntilIdle()
        c.change(SafetyOption.Lock, 1)
        advanceUntilIdle()
        assertTrue(state.unsupported && state.gainUnsupported)
        assertNull(state.snapshot)
        assertFalse(sent.contains("lock-on"))
        assertFalse(c.finish())
        assertTrue(writes.isEmpty())
    }

    @Test fun lostReplyRequiresReadbackAndDeniedFeatureStaysDisabled() = runTest {
        var changed = false
        val c = controller(this) {
            when (it) {
                "status" -> if (changed) "ok 0 0 0 1 1 1" else ok
                "restore-off" -> { changed = true; null }
                "gain-status" -> "gain 100"
                "lock-on" -> "unsupported"
                else -> error(it)
            }
        }
        c.start()
        advanceUntilIdle()
        c.change(SafetyOption.Restore, 0)
        runCurrent()
        assertTrue(writes.isEmpty())
        advanceUntilIdle()
        assertEquals(mapOf(SafetyOption.Restore to 0), writes)
        assertEquals(1, sent.count { it == "restore-off" })
        repeat(2) {
            c.change(SafetyOption.Lock, 1)
            advanceUntilIdle()
        }
        assertFalse(state.available(SafetyOption.Lock))
        assertTrue(state.available(SafetyOption.Mute))
        assertEquals(1, sent.count { it == "lock-on" })
    }

    @Test fun exhaustedGainVerificationRefreshesWithoutSavingOrReplaying() = runTest {
        var reads = 0
        val c = controller(this) {
            when (it) {
                "status" -> ok
                "gain-status" -> when (++reads) {
                    1 -> "gain 80"
                    in 2..5 -> "pending"
                    else -> "gain 0"
                }
                "gain-0" -> null
                else -> error(it)
            }
        }
        c.start()
        advanceUntilIdle()
        c.change(SafetyOption.Gain, 0)
        advanceUntilIdle()
        assertEquals(6, reads)
        assertEquals(0, state.gain)
        assertTrue(writes.isEmpty())
        assertEquals(1, sent.count { it == "gain-0" })
    }

    @Test fun matchingValueWithoutCapabilityDoesNotSave() = runTest {
        val c = controller(this) {
            when (it) {
                "status" -> ok
                "gain-status" -> "gain 80"
                "lock-on" -> "ok 0 1 1 1 1 0"
                else -> error(it)
            }
        }
        c.start()
        advanceUntilIdle()
        c.change(SafetyOption.Lock, 1)
        advanceUntilIdle()
        assertEquals(1, state.value(SafetyOption.Lock))
        assertFalse(state.available(SafetyOption.Lock))
        assertTrue(writes.isEmpty())
    }

    @Test fun protectedHostCanConfirmGainWithoutGrantingDesktopControls() = runTest {
        val c = controller(this) {
            when (it) {
                "status" -> "ok 0 1 0 0 0 0"
                "gain-status" -> "gain 100"
                "gain-0" -> "gain 0"
                else -> error(it)
            }
        }
        c.start()
        advanceUntilIdle()
        c.change(SafetyOption.Mute, 1)
        c.change(SafetyOption.Lock, 1)
        c.change(SafetyOption.Restore, 0)
        c.change(SafetyOption.Gain, 101)
        c.change(SafetyOption.Gain, 0)
        advanceUntilIdle()
        assertEquals(mapOf(SafetyOption.Gain to 0), writes)
        assertEquals(listOf("status", "gain-status", "gain-0"), sent)
    }
}
