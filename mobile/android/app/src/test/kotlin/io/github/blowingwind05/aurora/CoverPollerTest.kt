// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import io.github.blowingwind05.aurora.model.*
import io.github.blowingwind05.aurora.network.AuroraTailnetClient.PortForwardStatus
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.launch
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.delay
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.currentTime
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class CoverPollerTest {
    @Test fun authorizationSurvivesCoalescedDiscoveryExactlyOnce() = runTest {
        val triggers = mutableListOf<String?>()
        val poller = CoverPoller(backgroundScope, { currentTime }, 120_000) { id ->
            triggers += id
            delay(50)
        }
        poller.refresh()
        runCurrent()
        poller.refresh(firstImageFor = "pc")
        poller.refresh()
        advanceTimeBy(100)
        poller.refresh()
        runCurrent()
        assertEquals(listOf(null, "pc", null), triggers)
    }

    @Test fun matchingCacheSleepsUntilEvictionOrNewRevision() = runTest {
        var hint = "0123456789abcdef"
        var cached = hint.uppercase().padEnd(64, '0')
        val starts = mutableListOf<Long>()
        val poller = CoverPoller(backgroundScope, { currentTime }, 120_000) {
            if (due("host", hint, cached) && begin("host", hint)) {
                starts += currentTime
                cached = hint.uppercase().padEnd(64, '0')
                finish("host", cached)
            }
        }
        poller.refresh()
        advanceTimeBy(360_000)
        assertTrue(starts.isEmpty())
        cached = ""
        poller.refresh()
        advanceTimeBy(100)
        hint = "abcd".repeat(4)
        poller.refresh()
        advanceTimeBy(100)
        cached = ""
        poller.refresh()
        advanceTimeBy(360_000)
        assertEquals(listOf(360_000L, 360_100L, 360_200L), starts)
    }

    @Test fun mismatchBacksOffButNewDiscoveryDuringFetchRunsOnce() = runTest {
        var hint = "a".repeat(16)
        val starts = mutableListOf<Long>()
        val poller = CoverPoller(backgroundScope, { currentTime }, 120_000) {
            if (begin("pc", hint)) {
                starts += currentTime
                delay(1000)
                finish("pc", "C".repeat(64)) // 204 or stale JPEG
            }
        }
        poller.refresh()
        runCurrent()
        hint = "b".repeat(16)
        repeat(17) {
            poller.refresh()
            advanceTimeBy(1000)
        }
        assertEquals(listOf(0L, 1000L), starts)
        runCurrent()
        assertEquals(listOf(0L, 1000L, 17000L), starts)
    }

    @Test fun periodicWithoutDiscoveryOrForegroundEvents() = runTest {
        val starts = mutableListOf<Long>()
        val poller = CoverPoller(backgroundScope, { currentTime }, 120_000) {
            if (begin("host")) {
                starts += currentTime
                delay(3500) // unsuccessful request
            }
        }
        poller.refresh()
        advanceTimeBy(240_001)
        assertEquals(listOf(0L, 120_000L, 240_000L), starts)
    }

    @Test fun disappearanceAndRepeatedSignalsDoNotResetDeadlines() = runTest {
        val starts = mutableListOf<String>()
        var targets = listOf("a", "a")
        val poller = CoverPoller(backgroundScope, { currentTime }, 120_000) {
            targets.forEach { if (due(it) && begin(it)) starts += "$it@$currentTime" }
        }
        poller.refresh()
        advanceTimeBy(5000)
        targets = emptyList()
        poller.refresh()
        runCurrent()
        targets = listOf("a", "b")
        repeat(23) {
            poller.refresh()
            advanceTimeBy(5000)
        }
        assertEquals(listOf("a@0", "b@5000"), starts)
        advanceTimeBy(5001)
        assertEquals(listOf("a@0", "b@5000", "a@120000", "b@125000"), starts)
    }

    @Test fun discoveryDuringFetchQueuesNewTargetsWithoutRestartingTheFirst() = runTest {
        var targets = listOf("a")
        val starts = mutableListOf<String>()
        val poller = CoverPoller(backgroundScope, { currentTime }, 120_000) {
            for (key in targets) {
                if (!begin(key)) continue
                starts += key
                delay(1000)
            }
        }
        poller.refresh()
        runCurrent()
        targets = listOf("a", "b")
        repeat(3) { poller.refresh() }
        runCurrent()
        assertEquals(listOf("a"), starts)
        advanceTimeBy(2001)
        assertEquals(listOf("a", "b"), starts)
    }

    @Test fun resumeAfterSleepCoalescesMissedIntervals() = runTest {
        var sleep = 0L
        var calls = 0
        val poller = CoverPoller(backgroundScope, { sleep + currentTime }, 120_000) {
            if (begin("host")) calls++
        }
        poller.refresh()
        advanceTimeBy(1000)
        sleep = 600_000
        repeat(4) { poller.refresh() }
        advanceTimeBy(120_000)
        assertEquals(2, calls)
        runCurrent()
        assertEquals(3, calls)
    }

    @Test fun accountCancellationPreservesAttemptAndDefersOverdueWork() = runTest {
        var calls = 0
        val poller = CoverPoller(backgroundScope, { currentTime }, 120_000) {
            if (begin("host") && ++calls == 1) awaitCancellation()
        }
        poller.refresh()
        runCurrent()
        poller.pause()
        poller.refresh()
        advanceTimeBy(5000)
        assertEquals(1, calls)
        poller.pause()
        advanceTimeBy(300_000)
        assertEquals(1, calls)
        poller.refresh()
        runCurrent()
        assertEquals(2, calls)
    }

    @Test fun launchPlaybackAndDisconnectKeepTheSameCadence() = runTest {
        val account = AccountProfile("owner", "User", "user", "net", "100.64.0.1")
        val pc = AuroraDevice("host", "Host", online = true)
        val idle = AuroraUiState(signedIn = true, activeAccount = account, devices = listOf(pc))
        var state = idle
        val starts = mutableListOf<Long>()
        val poller = CoverPoller(backgroundScope, { currentTime }, 120_000) {
            if (state.coverAccount(false) == account && begin("host")) starts += currentTime
        }
        poller.refresh()
        advanceTimeBy(110_000)
        state = idle.copy(connectingDesktop = ConnectingDesktop(pc.name))
        advanceTimeBy(20_000)
        state = idle.copy(currentView = MobileView.Stream, activeSession =
            ActiveStreamSession(pc, HostStreamProfile(pc.id), "127.0.0.1", 49984))
        poller.refresh()
        advanceTimeBy(240_000)
        state = idle
        poller.refresh()
        advanceTimeBy(110_001)
        assertEquals(listOf(0L, 120_000L, 240_000L, 360_000L, 480_000L), starts)
        assertNull(idle.coverAccount(true))
        assertNull(idle.copy(signedIn = false).coverAccount(false))
    }

    @Test fun privateHttpsForwardCannotReplaceOrClosePlayback() = runTest {
        val peer = "100.64.0.2"
        val active = mutableSetOf("playback")
        val opened = mutableSetOf<String>()
        val open: suspend (String, Int) -> PortForwardStatus = { id, port ->
            assertEquals(48984, port)
            assertTrue(opened.add(id))
            assertTrue(active.add(id))
            PortForwardStatus(id, "", "", peer, port, 50001, true)
        }
        val close: suspend (String) -> Boolean = { active.remove(it) }
        val request = launch {
            withCoverForward(peer, open, close) {
                assertEquals(50001, it)
                awaitCancellation()
            }
        }
        runCurrent()
        assertEquals(2, active.size)
        request.cancelAndJoin()
        assertEquals(setOf("playback"), active)
        assertNull(withCoverForward(peer, { id, port -> open(id, port).copy(id = "playback") }, close) {
            error("foreign forward")
        })
        assertEquals(setOf("playback"), active)
    }
}
