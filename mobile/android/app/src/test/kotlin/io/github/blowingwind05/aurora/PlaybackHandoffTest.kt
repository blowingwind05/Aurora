// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import io.github.blowingwind05.aurora.protocol.PlaybackRoute
import io.github.blowingwind05.aurora.model.*
import kotlinx.coroutines.*
import org.junit.Assert.*
import org.junit.Test

class PlaybackHandoffTest {
    private val lan = PlaybackEndpoint(PlaybackRoute(1, "192.168.0.5"), "192.168.0.5", 48984)
    private val mesh = PlaybackEndpoint(PlaybackRoute(2, "100.64.1.2"), "127.0.0.1", 52000, "relay")
    private val log = mutableListOf<String>()
    private var live = true
    private var ready = true

    private suspend fun move(
        from: PlaybackEndpoint = lan,
        to: PlaybackEndpoint = mesh,
        recovery: Boolean = false,
        check: (PlaybackEndpoint) -> Boolean = { true },
        render: suspend (PlaybackEndpoint) -> Boolean = { true },
    ) = handoffPlayback(from, { to }, { log += "close $it" }, { ready }, { live }, check,
        { log += "stop" }, { log += "resume ${it.host}"; it.takeIf { render(it) } },
        { endpoint, rendered -> assertEquals(endpoint, rendered); log += "commit ${endpoint.host}" },
        { log += "failed" }, recovery)

    @Test fun displayAndManualChangesPauseTransportReplacement() {
        val session = ActiveStreamSession(AuroraDevice("host", "Host", online = true),
            HostStreamProfile("host"), lan.host, lan.port, watchOnly = true)
        assertTrue(session.canHandoff())
        assertFalse(session.copy(switchingDisplay = true).canHandoff())
        assertFalse(session.copy(pendingFps = 60).canHandoff())
        assertFalse(session.copy(pendingResolution = session.hostProfile.resolutionMode).canHandoff())
        assertFalse(session.copy(pendingBitrateKbps = 10000).canHandoff())
        assertFalse(session.copy(privacyBusy = true).canHandoff())
        assertFalse(session.copy(privacyRestoring = true).canHandoff())
    }

    @Test fun holdOldRelayUntilPresentation() = runBlocking {
        move(mesh, lan)
        assertEquals(listOf("stop", "resume ${lan.host}", "commit ${lan.host}", "close relay"), log)
    }

    @Test fun firstFrameTimeoutFallsBackOnce() = runBlocking {
        move { it == lan }
        assertEquals(listOf("stop", "resume ${mesh.host}", "stop", "resume ${lan.host}",
            "commit ${lan.host}", "close relay"), log)
    }

    @Test fun lostTransportNeverRetriesDeadPath() = runBlocking {
        move(recovery = true) { false }
        assertEquals(listOf("stop", "resume ${mesh.host}", "stop", "failed", "close relay"), log)
    }

    @Test fun failureOnBothRoutesStopsPolling() = runBlocking {
        move { false }
        assertEquals(2, log.count { it.startsWith("resume") })
        assertEquals(listOf("stop", "failed", "close relay"), log.takeLast(3))
    }

    @Test fun changedAppAfterDetachDoesNotResumeCandidate() = runBlocking {
        move(check = { log.isEmpty() || it == lan })
        assertEquals(listOf("stop", "stop", "resume ${lan.host}", "commit ${lan.host}", "close relay"), log)
    }

    @Test fun recoveredOrBusyDuringVerificationKeepsOriginal() = runBlocking {
        move(check = { ready = false; true })
        assertEquals(listOf("close relay"), log)
    }

    @Test fun wrongIdentityKeepsOriginal() = runBlocking {
        move(check = { false })
        assertEquals(listOf("close relay"), log)
    }

    @Test fun cancelledDuringFirstFrameNeverRetries() = runBlocking {
        val waiting = CompletableDeferred<Unit>()
        val job = launch { move { waiting.complete(Unit); awaitCancellation() } }
        waiting.await()
        job.cancelAndJoin()
        assertEquals(listOf("stop", "resume ${mesh.host}", "close relay"), log)
    }

    @Test fun replacedAccountCannotCommitOrRetry() = runBlocking {
        move { live = false; true }
        assertEquals(listOf("stop", "resume ${mesh.host}", "close relay"), log)
    }
}
