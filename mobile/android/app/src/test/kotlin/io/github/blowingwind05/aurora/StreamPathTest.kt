// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.model.RouteKindLabel
import io.github.blowingwind05.aurora.ui.screens.streamPathBadge
import io.github.blowingwind05.aurora.viewmodel.sampleStreamPath
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.delay
import kotlinx.coroutines.test.currentTime
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class StreamPathTest {
    @Test fun directLabelsNeverUseTailnetHistory() {
        for (host in listOf("192.168.0.1", "fe80::1", "fd00::1")) {
            assertEquals("局域网", streamPathBadge(RouteKindLabel.LanDirect, host) { error(host) })
        }
        assertEquals("IPv6", streamPathBadge(RouteKindLabel.LanDirect, "[2001:db8::1]"))
        assertEquals("IPv6", streamPathBadge(RouteKindLabel.PublicIpv6, "host"))
        for (label in listOf("Tailscale · P2P", "Tailscale · DERP", "Tailscale · Peer Relay", "Tailscale")) {
            assertEquals(label, streamPathBadge(RouteKindLabel.TailnetRelay, "127.0.0.1") { label })
        }
        assertEquals("Tailscale", streamPathBadge(RouteKindLabel.TailnetRelay, "127.0.0.1"))
        if (!AuroraNative.isJniLoaded) assertEquals("Tailscale", AuroraNative.pathLabel(null, 0, 1))
    }

    @Test fun samplesMediaLeaseAndRejectsLateReplyAfterRestartWithSameLease() = runTest {
        var epoch = 1
        val samples = mutableListOf<String>()
        val replies = listOf("derp", "direct", "peer-relay", "unknown", "derp").iterator()
        sampleStreamPath("media", current = { epoch == 1 }, query = {
            assertEquals("media", it)
            delay(120)
            replies.next().also { if (!replies.hasNext()) epoch++ }
        }, clock = { currentTime }, observe = { value, start, end ->
            assertEquals(120L, end - start)
            samples += "$start:$value"
        })
        assertEquals(listOf("0:derp", "3000:direct", "6000:peer-relay", "9000:unknown"), samples)
    }
}
