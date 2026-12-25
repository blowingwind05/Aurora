// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.RoutePolicy
import io.github.blowingwind05.aurora.network.AuroraTailnetClient.StreamRelayLease
import io.github.blowingwind05.aurora.network.DirectSockets
import io.github.blowingwind05.aurora.protocol.AuroraProtocolClient
import io.github.blowingwind05.aurora.protocol.PlaybackRoute
import io.github.blowingwind05.aurora.protocol.LaunchTls
import io.github.blowingwind05.aurora.protocol.PlaybackRoutes
import kotlinx.coroutines.*
import org.junit.Assert.*
import org.junit.Test
import org.junit.Rule
import org.junit.rules.TemporaryFolder
import io.github.blowingwind05.aurora.protocol.AuroraIdentityStore
import java.net.InetAddress
import java.security.KeyStore
import javax.net.ssl.*

class PlaybackRoutesTest {
    private val mesh = PlaybackRoute(2, "100.78.12.34")
    private val lan = PlaybackRoute(1, "192.168.1.9")
    private val public = PlaybackRoute(3, "2001:db8::2")
    private val calls = mutableListOf<String>()
    private val closed = mutableListOf<String>()
    private var live = true
    private var clock = 0L
    private var revision = 0L
    private var ipv6 = true
    private val ok = AuroraProtocolClient.ServerInfoSnapshot("Host", "", paired = true,
        encoderProbing = false, supportsPower = false, supportsSessionPrivacy = false,
        supportsSessionDisplays = false, displayWidth = 0, displayHeight = 0, rttMs = 10, currentGame = 42)

    private fun routes(
        local: String? = lan.address,
        acquire: suspend () -> Unit = {},
        reply: suspend (String) -> AuroraProtocolClient.ServerInfoSnapshot?,
    ) = PlaybackRoutes("host", 42, local, mesh.address, listOf("::1", "fd00::1", public.address),
        48984, probe = { host, port -> calls += "$host/$port"; reply(host) },
        open = { assertEquals(mesh.address, it); acquire(); StreamRelayLease("owned", 50000) },
        close = { closed += it }, networkRevision = { revision }, hasIpv6Route = { ipv6 }, now = { clock },
        waitTick = { clock += 500; check(clock <= 95000) })

    @Test fun portableTimingAndBounds() {
        fun flags(elapsed: Long, changed: Boolean, cooling: Boolean) =
            RoutePolicy.checkFlags(2, true, true, changed, elapsed, false, cooling)
        assertTrue(RoutePolicy.transportLost(-105))
        for (code in listOf(0, -100, -101, -102, -103, -104)) assertFalse(RoutePolicy.transportLost(code))
        assertEquals(0, flags(29999, false, false))
        assertEquals(5, flags(30000, false, false))
        assertEquals(5, flags(0, true, false))
        assertEquals(0, flags(29999, false, true))
        assertEquals(5, flags(0, true, true))
        assertEquals(5, flags(30000, false, true))
        assertEquals(0, RoutePolicy.pick(IntArray(44), true))
        assertEquals(0, RoutePolicy.pick(IntArray(9), true))
    }

    @Test fun changedNetworkWakesHandoffOnce() = runBlocking {
        val starts = mutableListOf<Long>()
        val routes = routes(null) { ok }
        revision++
        routes.awaitBetter(mesh, 52000, false, { live }) {
            starts += clock
            if (starts.size == 2) live = false
            emptyList()
        }
        assertEquals(2, starts.size)
        assertTrue(starts.first() < 1000)
        assertTrue(starts.last() - starts.first() >= 30000)
    }

    @Test fun currentThenDynamicLanStopsBeforePublic() = runBlocking {
        val routes = routes(null) { if (it == "127.0.0.1") ok.copy(rttMs = 140) else ok }
        assertEquals(lan, routes.awaitBetter(mesh, 52000, true, { live }) {
            assertEquals(3, calls.size)
            listOf("localhost", mesh.address, "127.0.0.1", lan.address, lan.address)
        })
        assertEquals(30000L, clock)
        assertEquals(List(3) { "127.0.0.1/51995" } + List(3) { lan.address + "/48984" }, calls)
        assertTrue(closed.isEmpty())
    }

    @Test fun healthyTailnetRechecksPublicAfterCooldown() = runBlocking {
        val routes = routes(null) { host ->
            if (host == public.address) clock += 100
            if (clock >= 60000 && host != public.address) ok.copy(rttMs = 120) else ok
        }
        assertEquals(public, routes.awaitBetter(mesh, 52000, true, { live }))
        assertEquals(60600L, clock)
        assertEquals(6, calls.count { it.startsWith(public.address) })
    }

    @Test fun ipv6CanDisappearAndComeBackInTheSameSession() = runBlocking {
        val routes = routes(null) { if (it == public.address) ok else ok.copy(rttMs = 120) }
        ipv6 = false
        assertNull(routes.survey(mesh, 52000, { live }, recovery = false, sinceLastMs = 30000))
        assertEquals(0, calls.count { it.startsWith(public.address) })
        assertEquals(mesh, routes.survey(public, 0, { live }, recovery = false, sinceLastMs = 30000))
        assertEquals(0, calls.count { it.startsWith(public.address) })
        ipv6 = true
        assertEquals(public, routes.survey(mesh, 52000, { live }, recovery = false, sinceLastMs = 30000))
    }

    @Test fun unreachablePublicIsTemporarilySkipped() = runBlocking {
        val routes = routes(null) { if (it == public.address && clock < 60000) null else if (it == public.address) ok else ok.copy(rttMs = 100) }
        assertNull(routes.survey(mesh, 52000, { live }, recovery = false, sinceLastMs = 30000))
        clock = 30000
        assertNull(routes.survey(mesh, 52000, { live }, recovery = false, sinceLastMs = 30000))
        assertEquals(3, calls.count { it.startsWith(public.address) })
        clock = 60000
        assertEquals(public, routes.survey(mesh, 52000, { live }, recovery = false, sinceLastMs = 30000))
    }

    @Test fun healthyPublicRechecksTailnet() = runBlocking {
        val routes = routes(null) { if (it == public.address) ok.copy(rttMs = 120) else ok }
        assertEquals(mesh, routes.survey(public, 0, { live }, recovery = false, sinceLastMs = 30000))
    }

    @Test fun renewedCandidatesReachAnAlreadyRunningComparison() = runBlocking {
        val next = PlaybackRoute(3, "2001:db8::3")
        lateinit var routes: PlaybackRoutes
        routes = routes(null) { host ->
            if (host == "127.0.0.1" && clock >= 60000) {
                routes.replacePublic(listOf("::1", next.address, next.address), null)
            }
            if (host == next.address) ok else ok.copy(rttMs = 120)
        }
        // The first round already evaluated the old address. A renewal during
        // the next round makes the new address eligible at the next policy tick.
        assertEquals(next, routes.awaitBetter(mesh, 52000, true, { live }))
        assertEquals(3, calls.count { it.startsWith(public.address) })
        assertEquals(3, calls.count { it.startsWith(next.address) })
        assertFalse(routes.stillAdvertised(public))
    }

    @Test fun withdrawalDiscardsAnInflightWinnerButKeepsCurrentPublicTransport() = runBlocking {
        val next = PlaybackRoute(3, "2001:db8::3")
        lateinit var routes: PlaybackRoutes
        routes = routes(null) { host ->
            if (host == public.address) routes.replacePublic(listOf(next.address), null)
            if (host == "127.0.0.1") null else ok
        }
        assertNull(routes.survey(mesh, 0, { live }))
        assertEquals(1, calls.size)
        routes.replacePublic(listOf(next.address), public.address)
        assertEquals(next, routes.survey(public, 0, { live }))
        routes.replacePublic(emptyList(), public.address)
        assertNull(routes.survey(public, 0, { live }))
        assertEquals(3, calls.count { it.startsWith(next.address) })
        assertEquals(2, closed.size)
    }

    @Test fun healthyCurrentLanStopsBeforePublic() = runBlocking {
        val routes = routes { ok }
        assertNull(routes.survey(lan, 0, { live }, recovery = false, sinceLastMs = 30000))
        assertEquals(List(3) { lan.address + "/48984" }, calls)
    }

    @Test fun recoverySkipsDeadRouteAndReleasesTemporaryRelay() = runBlocking {
        val routes = routes { if (it == "127.0.0.1") ok else null }
        assertEquals(mesh, routes.survey(lan, 0, { live }, recovery = true))
        assertEquals(List(3) { "127.0.0.1/49995" } + List(3) { public.address + "/48984" }, calls)
        assertEquals(listOf("owned"), closed)
    }

    @Test fun contradictoryOrLateResponseCannotWin() = runBlocking {
        for (bad in listOf(ok.copy(uniqueId = "other"), ok.copy(paired = false), ok.copy(currentGame = 0))) {
            calls.clear()
            val routes = routes { if (it != lan.address) null else if (calls.size < 3) ok else bad }
            assertNull(routes.survey(mesh, 0, { live }))
        }
        val deadline = RoutePolicy.timeoutMs(false)
        val late = routes { clock += deadline; ok }
        assertNull(late.survey(mesh, 0, { live }))
        val inTime = routes { clock += deadline - 1; ok }
        assertEquals(lan, inTime.survey(mesh, 0, { live }))
    }

    @Test fun accountRetirementCancelsAndNetworkChangeWakesSurvey() = runBlocking {
        val retired = routes { if (calls.size == 3) live = false; ok }
        assertNull(retired.survey(mesh, 0, { live }))
        assertEquals(3, calls.size)
        live = true
        val recovered = routes { ok }
        revision++
        assertEquals(lan, recovered.awaitBetter(public, 0, true, { live }))
        assertEquals(9, calls.size)
    }

    @Test fun cancellationDuringOpenStillReleasesOwnedLease() = runBlocking {
        val started = CompletableDeferred<Unit>()
        val release = CompletableDeferred<Unit>()
        val routes = routes(acquire = { started.complete(Unit); release.await() }) { ok }
        val task = launch { routes.survey(lan, 0, { live }) }
        started.await()
        task.cancel()
        release.complete(Unit)
        task.join()
        assertTrue(task.isCancelled)
        assertTrue(calls.isEmpty())
        assertEquals(listOf("owned"), closed)
    }

    @get:Rule val files = TemporaryFolder()

    @Test fun launchReusesOnlyTheCurrentNetworkAndRejectsWrongPin() = runBlocking {
        val identity = AuroraIdentityStore(files.newFolder("original")).loadOrCreate()
        val other = files.newFolder("after-switch")
        val client = AuroraProtocolClient(AuroraIdentityStore(other))
        val host = AuroraIdentityStore(files.newFolder("server")).loadOrCreate()
        val pin = host.certificateSha256.joinToString("") { "%02x".format(it) }
        val id = identity.certificateSha256.take(8).joinToString("") { "%02X".format(it) }
        val keys = KeyStore.getInstance(KeyStore.getDefaultType()).apply {
            load(null)
            setKeyEntry("host", host.privateKey, charArrayOf(), arrayOf(host.certificate))
        }
        val paired = KeyStore.getInstance(KeyStore.getDefaultType()).apply {
            load(null)
            setCertificateEntry("allowed", identity.certificate)
        }
        val km = KeyManagerFactory.getInstance(KeyManagerFactory.getDefaultAlgorithm())
        km.init(keys, charArrayOf())
        val tm = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm())
        tm.init(paired)
        val tls = SSLContext.getInstance("TLS").apply { init(km.keyManagers, tm.trustManagers, null) }
        val listener = tls.serverSocketFactory.createServerSocket(0, 2, InetAddress.getByName("127.0.0.1"))
        (listener as SSLServerSocket).use { server ->
            server.needClientAuth = true
            server.soTimeout = 5000
            val pool = LaunchTls(identity, pin)
            val result = async(Dispatchers.IO) {
                var denied = false
                assertNull(client.probePairedServerInfo("127.0.0.1", server.localPort, pin,
                    boundIdentity = identity, launchTls = pool, onUnauthorized = { denied = true }))
                assertTrue(denied)
                client.probePairedServerInfo("127.0.0.1", server.localPort, pin,
                    boundIdentity = identity, launchTls = pool)
            }
            (server.accept() as SSLSocket).use { socket ->
                socket.soTimeout = 5000
                socket.startHandshake()
                assertEquals(identity.certificate, socket.session.peerCertificates.first())
                val input = socket.inputStream.bufferedReader()
                for (body in listOf("<root status_code='401'/>",
                    "<root status_code='200'><uniqueid>Host</uniqueid><PairStatus>1</PairStatus><hostname>Aurora</hostname><appversion/></root>")) {
                    assertTrue(input.readLine().startsWith("GET /serverinfo?uniqueid=$id&uuid="))
                    while (!input.readLine().isNullOrEmpty()) Unit
                    socket.outputStream.write(("HTTP/1.1 200 OK\r\nContent-Length: ${body.length}\r\n\r\n$body").encodeToByteArray())
                    socket.outputStream.flush()
                }
                assertEquals("Host", result.await()?.uniqueId)
                val before = DirectSockets.sockets("127.0.0.1")
                DirectSockets.publish(emptyMap(), null)
                assertSame(before, DirectSockets.sockets("127.0.0.1"))
                DirectSockets.invalidate()
                assertFalse(DirectSockets.isCurrent(before))
                // Hold the previous connection open. A pool keyed only by host, pin and port
                // would reuse it and the second accept would time out.
                val next = async(Dispatchers.IO) {
                    client.probePairedServerInfo("127.0.0.1", server.localPort, pin,
                        boundIdentity = identity, launchTls = pool)
                }
                (server.accept() as SSLSocket).use { fresh ->
                    fresh.soTimeout = 5000
                    fresh.startHandshake()
                    assertEquals(identity.certificate, fresh.session.peerCertificates.first())
                    val reader = fresh.inputStream.bufferedReader()
                    assertTrue(reader.readLine().startsWith("GET /serverinfo?uniqueid=$id&uuid="))
                    while (!reader.readLine().isNullOrEmpty()) Unit
                    val body = "<root status_code='200'><uniqueid>New</uniqueid><hostname>PC</hostname><PairStatus>1</PairStatus><appversion/></root>"
                    fresh.outputStream.write(("HTTP/1.1 200 OK\r\nContent-Length: ${body.length}\r\n\r\n$body").encodeToByteArray())
                    fresh.outputStream.flush()
                    assertEquals("New", next.await()?.uniqueId)
                }
                pool.close()
            }
            val bad = "00".repeat(32)
            val wrong = LaunchTls(identity, bad)
            val rejected = async(Dispatchers.IO) {
                client.probePairedServerInfo("127.0.0.1", server.localPort, bad,
                    boundIdentity = identity, launchTls = wrong)
            }
            (server.accept() as SSLSocket).use { socket ->
                socket.soTimeout = 5000
                runCatching { socket.startHandshake() }
            }
            assertNull(rejected.await())
            assertTrue(wrong.mismatch)
            wrong.close()
        }
    }

    @Test fun pinnedProbeUsesOriginalIdentityAndRejectsWrongPin() = runBlocking {
        val identity = AuroraIdentityStore(files.newFolder("original")).loadOrCreate()
        val other = files.newFolder("after-switch")
        val client = AuroraProtocolClient(AuroraIdentityStore(other))
        val host = AuroraIdentityStore(files.newFolder("server")).loadOrCreate()
        val pin = host.certificateSha256.joinToString("") { "%02x".format(it) }
        val id = identity.certificateSha256.take(8).joinToString("") { "%02X".format(it) }
        val keys = KeyStore.getInstance(KeyStore.getDefaultType()).apply {
            load(null)
            setKeyEntry("host", host.privateKey, charArrayOf(), arrayOf(host.certificate))
        }
        val paired = KeyStore.getInstance(KeyStore.getDefaultType()).apply {
            load(null)
            setCertificateEntry("allowed", identity.certificate)
        }
        val km = KeyManagerFactory.getInstance(KeyManagerFactory.getDefaultAlgorithm())
        km.init(keys, charArrayOf())
        val tm = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm())
        tm.init(paired)
        val tls = SSLContext.getInstance("TLS").apply { init(km.keyManagers, tm.trustManagers, null) }
        val listener = tls.serverSocketFactory.createServerSocket(0, 2, InetAddress.getByName("127.0.0.1"))
        (listener as SSLServerSocket).use { server ->
            server.needClientAuth = true
            server.soTimeout = 5000
            var mismatch = false
            fun query(digest: String) = async(Dispatchers.IO) {
                client.probePairedServerInfo("127.0.0.1", server.localPort, digest, boundIdentity = identity,
                    onPinMismatch = { mismatch = true })
            }
            val success = query(pin)
            (server.accept() as SSLSocket).use { socket ->
                socket.soTimeout = 5000
                socket.startHandshake()
                assertEquals(identity.certificate, socket.session.peerCertificates.first())
                val input = socket.inputStream.bufferedReader()
                assertTrue(input.readLine().startsWith("GET /serverinfo?uniqueid=$id&uuid="))
                while (!input.readLine().isNullOrEmpty()) Unit
                val body = "<root status_code='200'><uniqueid>Host</uniqueid><PairStatus>1</PairStatus>" +
                    "<hostname>Aurora</hostname><appversion/><state>MJOLNIR_SERVER_BUSY</state><currentgame>42</currentgame></root>"
                socket.outputStream.write(("HTTP/1.1 200 OK\r\nContent-Length: ${body.length}\r\n" +
                    "Connection: close\r\n\r\n$body").encodeToByteArray())
            }
            assertEquals(42, success.await()?.currentGame)
            assertFalse(mismatch)
            val wrong = query("00".repeat(32))
            (server.accept() as SSLSocket).use { socket ->
                socket.soTimeout = 5000
                assertThrows(java.io.IOException::class.java) { socket.startHandshake() }
            }
            assertNull(wrong.await())
            assertTrue(mismatch)
            assertTrue(other.listFiles().orEmpty().isEmpty())
        }
    }
}
