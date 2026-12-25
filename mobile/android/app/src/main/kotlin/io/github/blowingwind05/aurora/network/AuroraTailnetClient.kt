// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.network

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.os.Build
import android.util.Log
import io.github.blowingwind05.aurora.diagnostics.TraceLog
import io.github.blowingwind05.aurora.BuildConfig
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.model.AccountProfile
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import android.net.NetworkCapabilities
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.decodeFromJsonElement
import kotlinx.coroutines.launch
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.buildJsonArray
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.intOrNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.longOrNull
import kotlinx.serialization.json.put
import java.io.File
import java.util.Base64
import java.util.concurrent.atomic.AtomicLong

/**
 * Client for the embedded in-process Go `libauroratailnet.so` (`tsnet` userspace node).
 * Requires zero Android `VpnService` permissions and coexists with system Tailscale.
 */
class AuroraTailnetClient private constructor(private val appContext: Context) {
    companion object {
        private var instance: AuroraTailnetClient? = null

        @Synchronized
        fun get(context: Context): AuroraTailnetClient =
            instance ?: AuroraTailnetClient(context.applicationContext).also { instance = it }
    }

    private val tailnetRootDir = File(appContext.filesDir, "tailnet")
    private val nextId = AtomicLong(1L)
    private val firstPaths = FirstPaths()
    private val json = Json { ignoreUnknownKeys = true }
    private val initMutex = Mutex()
    private val netScope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    @Volatile private var initialized = false
    private val routeChanges = Channel<Unit>(Channel.CONFLATED)
    @Volatile var networkRevision: Long = 0
        private set
    private var lastDefaultNetwork: Network? = null

    suspend fun awaitNetworkChange(timeoutMs: Long): Boolean =
        withTimeoutOrNull(timeoutMs) { routeChanges.receive(); true } ?: false

    private var lastNetworkSnapshot: JsonObject? = null
    private val networkUpdates = Channel<Unit>(Channel.CONFLATED)
    private val watch = AndroidNetworkWatch { networkUpdates.trySend(Unit) }
    private var lastDecision: DirectDecision? = null
    private val udpEgress = UdpEgressLog()

    @Serializable
    data class PeerNode(
        val id: String,
        val hostname: String,
        val ipv4: String,
        val online: Boolean,
        val os: String,
    )

    @Serializable
    data class TailnetStatusSnapshot(
        val backendState: String,
        val authUrl: String,
        val activeId: String,
        val profiles: List<AccountProfile>,
        val peers: List<PeerNode>,
    ) {
        val nodeState get() = AuroraNative.tailnetState(backendState)
        val running get() = nodeState == AuroraNative.NODE_CONNECTED
    }

    data class StreamRelayLease(
        val leaseId: String,
        val localBasePort: Int,
    )

    data class PairBridgeLease(
        val leaseId: String,
        val localPort: Int,
        val scope: ByteArray,
    )

    data class PortForwardStatus(
        val id: String,
        val label: String,
        val deviceName: String,
        val targetHost: String,
        val remotePort: Int,
        val localPort: Int,
        val viaTailnet: Boolean,
        val activeConnections: Int = 0,
        val bytesTransferred: Long = 0L,
    )

    suspend fun startPortForward(id: String, label: String, deviceName: String, targetHost: String, remotePort: Int, localPort: Int = 0): PortForwardStatus? = forwardOperation {
        require(remotePort in 1..65535 && localPort in 0..65535)
        if (!ensureInitialized()) return@forwardOperation null
        rpc("port-forward-start", buildJsonObject {
            put("id", id); put("label", label); put("deviceName", deviceName)
            put("targetHost", targetHost); put("remotePort", remotePort); put("localPort", localPort)
        })?.jsonObject?.toPortForwardStatus()
    }

    suspend fun stopPortForward(id: String): Boolean = forwardOperation {
        if (!ensureInitialized()) return@forwardOperation false
        rpc("port-forward-stop", buildJsonObject { put("id", id) })?.jsonObject
            ?.get("stopped")?.jsonPrimitive?.booleanOrNull == true
    } ?: false

    suspend fun listPortForwards(): List<PortForwardStatus> = forwardOperation {
        if (!ensureInitialized()) return@forwardOperation emptyList()
        rpc("port-forward-list", buildJsonObject {})?.jsonObject?.get("forwards")
            ?.jsonArray?.map { it.jsonObject.toPortForwardStatus() }.orEmpty()
    }.orEmpty()

    private suspend fun <T> forwardOperation(block: suspend () -> T): T? = withContext(Dispatchers.IO) {
        try {
            block()
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            null
        }
    }

    private fun JsonObject.toPortForwardStatus() = PortForwardStatus(
        id = requireNotNull(get("id")?.jsonPrimitive?.content),
        label = get("label")?.jsonPrimitive?.content.orEmpty(),
        deviceName = get("deviceName")?.jsonPrimitive?.content.orEmpty(),
        targetHost = requireNotNull(get("targetHost")?.jsonPrimitive?.content),
        remotePort = requireNotNull(get("remotePort")?.jsonPrimitive?.intOrNull),
        localPort = requireNotNull(get("localPort")?.jsonPrimitive?.intOrNull),
        viaTailnet = get("viaTailnet")?.jsonPrimitive?.booleanOrNull == true,
        activeConnections = get("activeConnections")?.jsonPrimitive?.intOrNull ?: 0,
        bytesTransferred = get("bytesTransferred")?.jsonPrimitive?.longOrNull ?: 0L,
    )

    fun prewarm() {
        netScope.launch {
            runCatching { ensureInitialized() }.onFailure { TraceLog.event("network", "prewarm_failed") }
        }
    }

    @Volatile var cellularOnly = false
        private set

    suspend fun ensureInitialized(): Boolean = withContext(Dispatchers.IO) {
        if (initialized) return@withContext true
        initMutex.withLock {
            if (initialized) return@withLock true
            if (!AuroraNative.isTailnetAvailable()) {
                logWarn("ensureInitialized failed: libauroratailnet.so unavailable")
                return@withLock false
            }
            tailnetRootDir.mkdirs()
            val raw = AuroraNative.tailnetInit(tailnetRootDir.absolutePath, Build.MODEL ?: "Android")
            val parsed = runCatching { json.parseToJsonElement(raw).jsonObject }.getOrNull()
            val ok = parsed?.get("ok")?.jsonPrimitive?.booleanOrNull == true
            if (!ok) {
                logWarn("tailnetInit failed")
                return@withLock false
            }
            TraceLog.event("network", "initialized")
            initialized = true
            pushAndroidNetworkSnapshot()
            registerAndroidNetworkCallback()
            true
        }
    }

    fun releaseViewModelLeases(agentForward: String?, streamLease: String?) {
        netScope.launch {
            agentForward?.let { stopPortForward(it) }
            streamLease?.let { closeStreamLease(it) }
        }
    }

    private fun registerAndroidNetworkCallback() {
        val cm = appContext.getSystemService(ConnectivityManager::class.java) ?: return
        netScope.launch {
            for (event in networkUpdates) {
                runCatching { pushAndroidNetworkSnapshot() }.onFailure {
                    TraceLog.fault("network", "snapshot_failed", it)
                }
            }
        }
        runCatching { watch.register(cm) }.onFailure { TraceLog.fault("network", "watch_failed", it) }
    }

    @Suppress("DEPRECATION")
    @Synchronized
    private fun pushAndroidNetworkSnapshot() {
        val ctx = appContext
        if (!initialized) return
        val cm = runCatching {
            ctx.getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager
        }.getOrNull() ?: return

        val access = watch.access()
        val activeNetwork = runCatching { cm.activeNetwork }.getOrNull()
        val activeCaps = activeNetwork?.let { runCatching { cm.getNetworkCapabilities(it) }.getOrNull() }
        val vpn = activeCaps?.hasTransport(NetworkCapabilities.TRANSPORT_VPN) == true
        val activeLp = activeNetwork?.let { runCatching { cm.getLinkProperties(it) }.getOrNull() }
        val defaultIf = activeLp?.interfaceName.orEmpty()
        val defaultGateway = activeLp?.gatewayV4().orEmpty()

        val networks = LinkedHashSet<Network>().apply {
            if (activeNetwork != null) add(activeNetwork)
            runCatching { cm.allNetworks }.getOrNull()?.forEach { add(it) }
            addAll(access.physical)
        }

        // A cellular default alone does not rule out a concurrent local Wi-Fi link.
        val systemCellular = activeNetwork != null && runCatching {
            networks.all { net ->
                val caps = cm.getNetworkCapabilities(net) ?: return@all false
                caps.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR) &&
                    !caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) &&
                    !caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET) &&
                    !caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)
            }
        }.getOrDefault(false)

        val byName = LinkedHashMap<String, Pair<Int, MutableList<String>>>()
        val physical = mutableMapOf<DirectLink, Network>()
        var hasLan = false
        for (net in networks) {
            val lp = runCatching { cm.getLinkProperties(net) }.getOrNull() ?: continue
            val name = lp.interfaceName?.trim().orEmpty()
            if (name.isEmpty()) continue
            if (vpn && net != activeNetwork && net in access.physical) {
                val caps = runCatching { cm.getNetworkCapabilities(net) }.getOrNull()
                if (caps != null) {
                    if (caps.hasLan(lp)) hasLan = true
                    net.physicalLink(caps, lp)?.let { physical[it] = net }
                }
            }
            val mtu = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q && lp.mtu > 0) lp.mtu else 1500
            val addrs = byName.getOrPut(name) { mtu to mutableListOf() }.second
            for (la in lp.linkAddresses) {
                val host = la.address.hostAddress?.substringBefore('%') ?: continue
                val cidr = "$host/${la.prefixLength}"
                if (cidr !in addrs) addrs.add(cidr)
            }
        }

        val interfacesJson = buildJsonArray {
            var idx = 1
            add(
                buildJsonObject {
                    put("index", idx++)
                    put("name", "lo")
                    put("mtu", 65536)
                    put("up", true)
                    put("loopback", true)
                    put("addresses", buildJsonArray {
                        add(kotlinx.serialization.json.JsonPrimitive("127.0.0.1/8"))
                        add(kotlinx.serialization.json.JsonPrimitive("::1/128"))
                    })
                }
            )
            for ((name, info) in byName) {
                val (mtu, addrs) = info
                if (addrs.isEmpty()) continue
                add(
                    buildJsonObject {
                        put("index", idx++)
                        put("name", name)
                        put("mtu", mtu)
                        put("up", true)
                        put("loopback", false)
                        put("addresses", buildJsonArray {
                            addrs.forEach { add(kotlinx.serialization.json.JsonPrimitive(it)) }
                        })
                    }
                )
            }
        }

        val direct = selectDirectNetwork(vpn, activeNetwork != null && activeNetwork == access.default,
            activeCaps?.physicalTransports().orEmpty(), access.best?.networkHandle, physical.keys.toList()) {
            physical.getValue(it).canBindDirect(it)
        }
        if (!watch.publish(access, physical[direct.link], direct.link)) return
        val wasCellular = cellularOnly
        cellularOnly = cellularDiscovery(systemCellular, direct.link, hasLan)
        if (lastDecision != direct.decision || lastNetworkSnapshot == null ||
            lastNetworkSnapshot?.get("directNetworkHandle")?.jsonPrimitive?.longOrNull != (direct.link?.handle ?: 0L)) {
            TraceLog.event("network", "direct", "decision" to direct.decision, "type" to direct.link?.transport,
                "candidates" to physical.size, "v6" to direct.link?.publicV6)
            lastDecision = direct.decision
        }
        val snapshot = buildJsonObject {
            put("defaultInterface", defaultIf)
            put("defaultGateway", defaultGateway)
            put("interfaces", interfacesJson)
            direct.writeTo(this)
        }
        if ((snapshot != lastNetworkSnapshot || activeNetwork != lastDefaultNetwork || cellularOnly != wasCellular) &&
            rpc("update-network", snapshot) != null) {
            if (lastNetworkSnapshot != null) {
                networkRevision++
                routeChanges.trySend(Unit)
            }
            TraceLog.event("network", "snapshot", "revision" to networkRevision,
                "interfaces" to byName.size, "connected" to (activeNetwork != null), "cellularOnly" to cellularOnly)
            lastDefaultNetwork = activeNetwork
            lastNetworkSnapshot = snapshot
        }
    }

    suspend fun readStatus(): TailnetStatusSnapshot? = withContext(Dispatchers.IO) {
        if (!ensureInitialized()) return@withContext null
        rpc("account-status", buildJsonObject {})?.let { raw ->
            val status = json.decodeFromJsonElement<TailnetStatusSnapshot>(raw)
            udpEgress.change(raw.jsonObject["udpEgress"])?.let {
                TraceLog.event("network", "tsnet_udp", "binding" to it)
            }
            val events = raw.jsonObject["pathEvents"] as? kotlinx.serialization.json.JsonArray
            events?.forEach {
                val event = it.jsonObject
                val id = event["Peer"]?.jsonPrimitive?.contentOrNull
                val peer = status.peers.firstOrNull { p -> p.id == id }
                val step = event.getValue("Event").jsonPrimitive.content
                val age = event["AgeMs"]?.jsonPrimitive?.longOrNull
                val elapsed = event["ElapsedMs"]?.jsonPrimitive?.longOrNull
                if (elapsed != null) {
                    TraceLog.event("path", step, "ageMs" to age, "elapsedMs" to elapsed,
                        "durationMs" to event["DurationMs"]?.jsonPrimitive?.longOrNull)
                } else {
                    TraceLog.event("path", step, "peer" to peer?.let { p -> TraceLog.peer(p.ipv4) },
                        "ageMs" to age)
                }
            }
            status
        }
    }

    private suspend fun accountCall(method: String, params: JsonObject = buildJsonObject {}) =
        withContext(Dispatchers.IO) {
            check(ensureInitialized()) { "无法启动组网引擎" }
            call(method, params)
        }

    suspend fun startLogin() = accountCall("login")
    suspend fun logout() = accountCall("logout")
    suspend fun switchProfile(profileId: String) = accountCall("switch-profile", buildJsonObject { put("profileId", profileId) })
    suspend fun addProfile(name: String) = accountCall("add-profile", buildJsonObject { put("name", name) })

    suspend fun probePeerPresence(peerId: String, peerIp: String, requestPacket192: ByteArray, warm: Boolean = false): ByteArray? =
        withContext(Dispatchers.IO) {
            if (!ensureInitialized()) return@withContext null
            val b64 = Base64.getEncoder().encodeToString(requestPacket192)
            val started = TraceLog.now()
            val result = runCatching {
                val method = when {
                    !warm -> "presence"
                    firstPaths.claim(peerId, networkRevision) -> "presence-prime"
                    else -> "presence-warm"
                }
                val value = call(method, buildJsonObject {
                    put("peerId", peerId)
                    put("address", peerIp)
                    put("packet", b64)
                })
                val packet = if (value is JsonObject) {
                    TraceLog.event("path", "disco", "peer" to TraceLog.peer(peerIp),
                        "via" to value["path"]?.jsonPrimitive?.contentOrNull,
                        "ms" to value["ms"]?.jsonPrimitive?.longOrNull,
                        "trace" to presenceTrace(requestPacket192))
                    value["packet"]
                } else value
                packet?.jsonPrimitive?.contentOrNull?.let { Base64.getDecoder().decode(it) }
            }
            val reply = result.getOrNull()
            val status = presenceOutcome(result.exceptionOrNull()?.message, reply != null)
            TraceLog.event("discovery", "probe", "peer" to TraceLog.peer(peerIp),
                "warm" to warm, "trace" to presenceTrace(requestPacket192), "result" to status, "ms" to (TraceLog.now() - started))
            reply
        }

    // Read only connection timings and byte counts, never forwarded data.
    private fun drainRelayEvents() {
        runCatching {
            call("trace-relay", buildJsonObject {}).jsonArray.forEach { raw ->
                val event = raw.jsonObject
                TraceLog.event("relay", event.getValue("Event").jsonPrimitive.content,
                    "flow" to event["ID"]?.jsonPrimitive?.longOrNull,
                    "port" to event["Port"]?.jsonPrimitive?.intOrNull,
                    "ms" to event["Millis"]?.jsonPrimitive?.longOrNull,
                    "bytes" to event["Bytes"]?.jsonPrimitive?.intOrNull)
            }
        }.onFailure { TraceLog.fault("relay", "trace_failed", it) }
    }

    private var traceWindow: kotlinx.coroutines.Job? = null
    @Synchronized private fun traceNextConnection() {
        if (!BuildConfig.DIAGNOSTICS) return
        traceWindow?.cancel()
        drainRelayEvents()
        traceWindow = netScope.launch {
            repeat(120) {
                kotlinx.coroutines.delay(500)
                drainRelayEvents()
            }
        }
    }

    suspend fun openStreamRelay(peerIpv4: String, remotePort: Int = AuroraNative.GAMESTREAM_HTTP_PORT): StreamRelayLease? =
        withContext(Dispatchers.IO) {
            if (!ensureInitialized()) return@withContext null
            traceNextConnection()
            val obj = rpc("open", buildJsonObject {
                put("address", peerIpv4)
                put("port", remotePort)
            })?.jsonObject ?: return@withContext null
            val lease = obj["lease"]?.jsonPrimitive?.content ?: return@withContext null
            val port = obj["port"]?.jsonPrimitive?.intOrNull ?: return@withContext null
            StreamRelayLease(lease, port)
        }

    suspend fun streamPath(lease: String): String = withContext(Dispatchers.IO) {
        val result = rpc("stream-path", buildJsonObject { put("lease", lease) })
        (result as? kotlinx.serialization.json.JsonPrimitive)?.contentOrNull ?: "unknown"
    }

    suspend fun openPairBridge(peerId: String, peerIpv4: String, key32: ByteArray): PairBridgeLease? =
        withContext(Dispatchers.IO) {
            if (!ensureInitialized()) return@withContext null
            val b64 = Base64.getEncoder().encodeToString(key32)
            val obj = rpc("pair-open", buildJsonObject {
                put("includeScope", true)
                put("peerId", peerId)
                put("address", peerIpv4)
                put("key", b64)
            })?.jsonObject ?: return@withContext null
            val leaseId = obj["leaseId"]?.jsonPrimitive?.content ?: return@withContext null
            val localPort = obj["localPort"]?.jsonPrimitive?.intOrNull
            val owner = obj["owner"]?.jsonPrimitive?.contentOrNull?.toLongOrNull()
            val scope = if (owner != null && obj["host"]?.jsonPrimitive?.contentOrNull == peerId)
                AuroraNative.grantScope(owner, obj["tailnet"]?.jsonPrimitive?.contentOrNull.orEmpty().encodeToByteArray(),
                    peerId.encodeToByteArray(), obj["client"]?.jsonPrimitive?.contentOrNull.orEmpty().encodeToByteArray())
                else null
            if (localPort == null || localPort !in 1..65535 || scope == null) {
                closePairLease(leaseId)
                return@withContext null
            }
            PairBridgeLease(leaseId, localPort, java.security.MessageDigest.getInstance("SHA-256").digest(scope))
        }

    suspend fun closeStreamLease(lease: String) = withContext(Dispatchers.IO) {
        if (initialized) {
            rpc("close", buildJsonObject { put("lease", lease) })
        }
    }

    suspend fun closePairLease(leaseId: String) = withContext(Dispatchers.IO) {
        if (initialized) {
            rpc("close", buildJsonObject { put("leaseId", leaseId) })
        }
    }

    private fun rpc(method: String, params: JsonObject): JsonElement? {
        val start = TraceLog.now()
        val result = runCatching { call(method, params) }
        result.exceptionOrNull()?.let { TraceLog.fault("tailnet", method, it) }
        TraceLog.event("tailnet", method, "ok" to result.isSuccess, "ms" to (TraceLog.now() - start))
        return result.getOrNull()
    }

    private fun call(method: String, params: JsonObject): JsonElement {
        val id = nextId.getAndIncrement()
        val req = buildJsonObject {
            put("id", id)
            put("method", method)
            put("params", params)
        }.toString()
        val raw = AuroraNative.tailnetCall(req)
        val envelope = json.parseToJsonElement(raw).jsonObject
        check(envelope["ok"]?.jsonPrimitive?.booleanOrNull == true) {
            envelope["error"]?.jsonPrimitive?.contentOrNull ?: "RPC $method 失败"
        }
        return envelope.getValue("result")
    }

    private fun logWarn(msg: String) {
        TraceLog.event("tailnet", "warning", "operation" to msg.substringBefore(" "))
        runCatching { Log.w("AuroraTailnet", msg) }
    }

}

// Match Windows UDP responder events without logging addresses, packets or account IDs.
// Only the first eligible cellular probe per peer and network may wait for Disco.
internal class FirstPaths {
    private val peers = mutableSetOf<String>()
    private var revision = -1L

    @Synchronized fun claim(peer: String, network: Long): Boolean {
        if (network < revision) return false
        if (network != revision) {
            peers.clear()
            revision = network
        }
        return peers.add(peer)
    }
}

internal fun presenceTrace(packet: ByteArray): String =
    java.security.MessageDigest.getInstance("SHA-256").digest(packet).take(6).joinToString("") { "%02x".format(it) }

internal fun presenceOutcome(error: String?, replied: Boolean): String = when {
    replied -> "reply"
    error == null -> "no_reply"
    error.contains("peer identity changed") -> "identity_changed"
    error.contains("not an untagged device") -> "identity_unconfirmed"
    error.startsWith("dial presence") -> "dial_failed"
    error.startsWith("write presence") -> "send_failed"
    error.startsWith("read presence") -> "receive_failed"
    else -> "rpc_failed"
}
