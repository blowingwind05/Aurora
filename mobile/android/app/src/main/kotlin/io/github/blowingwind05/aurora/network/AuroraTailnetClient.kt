// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.network

import android.os.Build
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.model.AccountProfile
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.buildJsonObject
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
class AuroraTailnetClient(
    private val tailnetRootDir: File,
) {
    private val nextId = AtomicLong(1L)
    private val json = Json { ignoreUnknownKeys = true }
    @Volatile private var initialized = false

    data class PeerNode(
        val stableId: String,
        val hostName: String,
        val ipv4: String?,
        val ipv6: String?,
        val online: Boolean,
        val os: String,
    )

    data class TailnetStatusSnapshot(
        val backendState: String,
        val running: Boolean,
        val authUrl: String?,
        val selfNodeId: String?,
        val ownerUserId: Long,
        val displayName: String?,
        val loginName: String?,
        val tailnetName: String?,
        val selfIpv4: String?,
        val peers: List<PeerNode>,
    )

    data class StreamRelayLease(
        val leaseId: String,
        val localBasePort: Int,
    )

    data class PairBridgeLease(
        val leaseId: String,
        val localPort: Int,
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

    suspend fun ensureInitialized(): Boolean = withContext(Dispatchers.IO) {
        if (initialized) return@withContext true
        if (!AuroraNative.isTailnetAvailable()) return@withContext false
        tailnetRootDir.mkdirs()
        val raw = AuroraNative.tailnetInit(tailnetRootDir.absolutePath, Build.MODEL ?: "Android")
        val ok = runCatching {
            json.parseToJsonElement(raw).jsonObject["ok"]?.jsonPrimitive?.booleanOrNull == true
        }.getOrDefault(false)
        initialized = ok
        ok
    }

    suspend fun readStatus(): TailnetStatusSnapshot? = withContext(Dispatchers.IO) {
        if (!ensureInitialized()) return@withContext null
        val res = rpc("status", buildJsonObject {})?.jsonObject ?: return@withContext null
        val backendState = res["BackendState"]?.jsonPrimitive?.content.orEmpty()
        val authUrl = res["AuthURL"]?.jsonPrimitive?.content?.takeIf { it.isNotBlank() }

        val selfObj = res["Self"]?.takeIf { it is JsonObject }?.jsonObject
        val selfId = selfObj?.get("ID")?.jsonPrimitive?.content
        val ownerId = selfObj?.get("UserID")?.jsonPrimitive?.longOrNull ?: 0L

        val tailscaleIps = res["TailscaleIPs"]?.takeIf { it !is kotlinx.serialization.json.JsonNull }
            ?.jsonArray?.map { it.jsonPrimitive.content }.orEmpty()
        val selfIpv4 = tailscaleIps.firstOrNull { !it.contains(':') } ?: tailscaleIps.firstOrNull()

        val tailnetName = res["CurrentTailnet"]?.takeIf { it is JsonObject }
            ?.jsonObject?.get("Name")?.jsonPrimitive?.content

        var displayName: String? = null
        var loginName: String? = null
        val userMap = res["User"]?.takeIf { it is JsonObject }?.jsonObject
        if (userMap != null && ownerId > 0) {
            val u = userMap[ownerId.toString()]?.takeIf { it is JsonObject }?.jsonObject
            displayName = u?.get("DisplayName")?.jsonPrimitive?.content
            loginName = u?.get("LoginName")?.jsonPrimitive?.content
        }

        val peers = mutableListOf<PeerNode>()
        val peerMap = res["Peer"]?.takeIf { it is JsonObject }?.jsonObject
        if (peerMap != null && ownerId > 0) {
            for ((_, pEl) in peerMap) {
                val p = pEl.takeIf { it is JsonObject }?.jsonObject ?: continue
                val peerOwner = p["UserID"]?.jsonPrimitive?.longOrNull ?: continue
                if (peerOwner != ownerId) continue // Strict same-account personal device rule
                val tags = p["Tags"]?.takeIf { it !is kotlinx.serialization.json.JsonNull }?.jsonArray
                if (!tags.isNullOrEmpty()) continue // Exclude tagged server nodes

                val ips = p["TailscaleIPs"]?.takeIf { it !is kotlinx.serialization.json.JsonNull }
                    ?.jsonArray?.map { it.jsonPrimitive.content }.orEmpty()
                val v4 = ips.firstOrNull { !it.contains(':') && !isServiceIp(it) }
                val v6 = ips.firstOrNull { it.contains(':') }
                if (v4 == null && v6 == null) continue

                peers.add(
                    PeerNode(
                        stableId = p["ID"]?.jsonPrimitive?.content.orEmpty(),
                        hostName = p["HostName"]?.jsonPrimitive?.content.orEmpty(),
                        ipv4 = v4,
                        ipv6 = v6,
                        online = p["Online"]?.jsonPrimitive?.booleanOrNull == true,
                        os = p["OS"]?.jsonPrimitive?.content.orEmpty(),
                    )
                )
            }
        }

        TailnetStatusSnapshot(
            backendState = backendState,
            running = backendState == "Running",
            authUrl = authUrl,
            selfNodeId = selfId,
            ownerUserId = ownerId,
            displayName = displayName,
            loginName = loginName,
            tailnetName = tailnetName,
            selfIpv4 = selfIpv4,
            peers = peers,
        )
    }

    suspend fun startLogin(): Boolean = withContext(Dispatchers.IO) {
        if (!ensureInitialized()) return@withContext false
        rpc("login", buildJsonObject {}) != null
    }

    suspend fun logout(): Boolean = withContext(Dispatchers.IO) {
        if (!ensureInitialized()) return@withContext false
        rpc("logout", buildJsonObject {}) != null
    }

    suspend fun listProfiles(): Pair<String, List<AccountProfile>>? = withContext(Dispatchers.IO) {
        if (!ensureInitialized()) return@withContext null
        val obj = rpc("profiles", buildJsonObject {})?.jsonObject ?: return@withContext null
        val activeId = obj["activeId"]?.jsonPrimitive?.content.orEmpty()
        val list = obj["profiles"]?.jsonArray?.map { el ->
            val p = el.jsonObject
            AccountProfile(
                id = p["id"]?.jsonPrimitive?.content.orEmpty(),
                name = p["name"]?.jsonPrimitive?.content.orEmpty().ifEmpty { "Tailscale 账户" },
                login = p["login"]?.jsonPrimitive?.content.orEmpty(),
                network = p["network"]?.jsonPrimitive?.content.orEmpty(),
                address = p["address"]?.jsonPrimitive?.content.orEmpty(),
            )
        }.orEmpty()
        activeId to list
    }

    suspend fun switchProfile(profileId: String): Boolean = withContext(Dispatchers.IO) {
        if (!ensureInitialized()) return@withContext false
        rpc("switch-profile", buildJsonObject { put("profileId", profileId) }) != null
    }

    suspend fun addProfile(name: String): String? = withContext(Dispatchers.IO) {
        if (!ensureInitialized()) return@withContext null
        val obj = rpc("add-profile", buildJsonObject { put("name", name) })?.jsonObject
        obj?.get("profileId")?.jsonPrimitive?.content
    }

    suspend fun probePeerPresence(peerId: String, peerIp: String, requestPacket192: ByteArray): ByteArray? =
        withContext(Dispatchers.IO) {
            if (!ensureInitialized()) return@withContext null
            val b64 = Base64.getEncoder().encodeToString(requestPacket192)
            val res = rpc("presence", buildJsonObject {
                put("peerId", peerId)
                put("address", peerIp)
                put("packet", b64)
            }) ?: return@withContext null
            val encoded = res.jsonPrimitive.content
            runCatching { Base64.getDecoder().decode(encoded) }.getOrNull()
        }

    suspend fun openStreamRelay(peerIpv4: String, remotePort: Int = AuroraNative.GAMESTREAM_HTTP_PORT): StreamRelayLease? =
        withContext(Dispatchers.IO) {
            if (!ensureInitialized()) return@withContext null
            val obj = rpc("open", buildJsonObject {
                put("address", peerIpv4)
                put("port", remotePort)
            })?.jsonObject ?: return@withContext null
            val lease = obj["lease"]?.jsonPrimitive?.content ?: return@withContext null
            val port = obj["port"]?.jsonPrimitive?.intOrNull ?: return@withContext null
            StreamRelayLease(lease, port)
        }

    suspend fun openPairBridge(peerId: String, peerIpv4: String, key32: ByteArray): PairBridgeLease? =
        withContext(Dispatchers.IO) {
            if (!ensureInitialized()) return@withContext null
            val b64 = Base64.getEncoder().encodeToString(key32)
            val obj = rpc("pair-open", buildJsonObject {
                put("peerId", peerId)
                put("address", peerIpv4)
                put("key", b64)
            })?.jsonObject ?: return@withContext null
            val leaseId = obj["leaseId"]?.jsonPrimitive?.content ?: return@withContext null
            val localPort = obj["localPort"]?.jsonPrimitive?.intOrNull ?: return@withContext null
            PairBridgeLease(leaseId, localPort)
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
        val id = nextId.getAndIncrement()
        val req = buildJsonObject {
            put("id", id)
            put("method", method)
            put("params", params)
        }.toString()
        val raw = AuroraNative.tailnetCall(req)
        return runCatching {
            val envelope = json.parseToJsonElement(raw).jsonObject
            if (envelope["ok"]?.jsonPrimitive?.booleanOrNull == true) {
                envelope["result"]
            } else {
                null
            }
        }.getOrNull()
    }

    private fun isServiceIp(ip: String): Boolean =
        ip == "100.100.100.100" || ip == "100.101.102.103" ||
            ip.startsWith("100.115.92.") || ip.startsWith("100.115.93.")
}
