// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.model

import java.security.MessageDigest
import kotlinx.serialization.Serializable
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json

internal fun displayHash(value: String) = MessageDigest.getInstance("SHA-256")
    .digest(value.toByteArray()).joinToString("") { "%02x".format(it) }

// Deliberately no addresses, profile objects, endpoints, capabilities or online flags.
@Serializable
data class DevicePreview(val name: String, val wallpaper: String, val coverKey: String? = null, val serverKey: String? = null)

@Serializable
data class HomePreview(
    val owner: String,
    val name: String,
    val login: String,
    val avatarKey: String,
    val devices: List<DevicePreview>,
) {
    fun encode() = Json.encodeToString(this)

    companion object {
        fun read(raw: String?): HomePreview? = runCatching {
            if (raw == null || raw.length > 131072) return null
            Json.decodeFromString<HomePreview>(raw).takeIf { preview ->
                preview.devices.size <= 128 && preview.devices.all { device ->
                    (device.coverKey == null || device.coverKey.matches(Regex("[A-F0-9]{64}"))) &&
                        WallpaperChoice.BuiltInPresets.any { it.id == device.wallpaper }
                }
            }
        }.getOrNull()
    }
}

enum class HomePhase { Checking, Reconnecting, Approval, Discovering, SignedOut, Ready }

data class StartupDisplay(
    val phase: HomePhase = HomePhase.Ready,
    val preview: HomePreview? = null,
    val coverKeys: Map<String, String> = emptyMap(),
    // Live LAN responses only. Never restored from the preview.
    val earlyLanIds: Set<String> = emptySet(),
) {
    val pendingIdentity get() = phase == HomePhase.Checking || phase == HomePhase.Reconnecting ||
        phase == HomePhase.Approval

    internal fun withLanResults(devices: List<AuroraDevice>, owner: String?,
                                coverKey: (AuroraDevice) -> String? = { null },
                                pin: (String) -> String?): StartupDisplay {
        if (phase != HomePhase.Checking && phase != HomePhase.Reconnecting) return copy(earlyLanIds = emptySet())
        if (owner == null || (preview != null && preview.owner != owner)) return copy(earlyLanIds = emptySet())
        val ids = devices.mapNotNullTo(mutableSetOf()) { device ->
            val uuid = device.serverUuid?.takeIf { it.isNotBlank() } ?: return@mapNotNullTo null
            if (device.online && device.canStream && !device.lanAddress.isNullOrBlank() &&
                device.tailscaleAddress == null && device.certSha256Hex != null &&
                device.certSha256Hex.equals(pin(uuid), true)) device.id else null
        }
        // A LAN reply may replace the preview before the first tailnet snapshot.
        val keys = devices.filter { it.id in ids }.mapNotNull { device ->
            coverKey(device)?.let { device.id to it }
        }.toMap()
        return copy(earlyLanIds = ids, coverKeys = keys)
    }

    internal fun remainingCards(live: List<AuroraDevice>): List<DevicePreview> {
        val cards = preview?.devices.orEmpty()
        if (live.isEmpty() || cards.isEmpty()) return cards
        val servers = live.mapNotNull { it.serverUuid?.let(::displayHash) }.toSet()
        return cards.filterNot { card ->
            if (card.serverKey != null) card.serverKey in servers
            else live.any { it.name == card.name }
        }
    }

    // A missing preview is normal after an upgrade. Only an explicit login requirement
    // or a completed logout can establish the signed-out view.
    fun observe(backend: String?, account: AccountProfile? = null, owner: String? = null,
                refresh: Boolean = false): StartupDisplay = when {
        backend == "NeedsLogin" -> StartupDisplay(HomePhase.SignedOut)
        backend == "NeedsMachineAuth" -> StartupDisplay(HomePhase.Approval)
        backend == "Running" && account != null && owner != null && account.login.isNotBlank() ->
            verified(account, owner, refresh)
        phase == HomePhase.SignedOut && backend != "Running" -> this
        else -> StartupDisplay(
            if ((backend == "Starting" || backend == "NoState") && phase == HomePhase.Checking)
                HomePhase.Checking else HomePhase.Reconnecting,
            preview?.takeIf { owner == null || it.owner == owner },
            coverKeys = if (owner != null && (preview == null || preview.owner == owner))
                coverKeys.filterKeys { it in earlyLanIds } else emptyMap(),
            earlyLanIds = if (owner != null && (preview == null || preview.owner == owner))
                earlyLanIds else emptySet(),
        )
    }

    private fun verified(account: AccountProfile, owner: String, refresh: Boolean): StartupDisplay {
        val prior = preview?.takeIf { it.owner == owner }
        val next = HomePreview(owner, account.name.take(256), account.login.take(256),
            account.avatarUrl.takeIf { it.isNotBlank() }?.let(::displayHash).orEmpty(),
            prior?.devices.orEmpty())
        return StartupDisplay(if (refresh || phase != HomePhase.Ready || prior == null)
            HomePhase.Discovering else HomePhase.Ready, next, if (prior == null) emptyMap() else coverKeys,
            if (prior != null) earlyLanIds else emptySet())
    }

    fun discovered(results: List<AuroraDevice>, warming: Boolean): StartupDisplay {
        if (pendingIdentity || preview == null || (warming && results.isEmpty())) return this
        val cards = results.take(128).map { device ->
            val presets = WallpaperChoice.BuiltInPresets
            DevicePreview(device.name.take(256), presets.firstOrNull { it.id == device.wallpaperId }?.id
                ?: presets.first().id, coverKeys[device.id], device.serverUuid?.let(::displayHash))
        }
        return copy(phase = HomePhase.Ready, preview = preview.copy(devices = cards), earlyLanIds = emptySet())
    }
}

// A known peer contributes a non-live candidate to the same merge as a fresh
// announcement. Never restore an address, certificate or capability from disk.
@Serializable
internal data class KnownDesktop(
    val presence: String, val name: String, val platform: String,
    val wallpaper: String, val coverKey: String?,
    // For local alias removal only. Never restore this as a launch or pairing target.
    val trustedHost: String? = null,
) {
    fun offline(peer: String) = AuroraDevice(
        id = peer, name = name, platform = platform, online = false, canStream = false,
        tailnetPeerId = peer, hostUuid = presence, presenceUuid = presence, wallpaperId = wallpaper,
    )

    companion object {
        // Only a merged Aurora reply with a bound peer can create history.
        fun fromReply(device: AuroraDevice, coverKey: String?, previous: KnownDesktop?): KnownDesktop? {
            if (!device.online || device.tailnetPeerId.isNullOrBlank() || device.presenceUuid.isBlank()) return null
            val same = previous?.takeIf { it.presence.equals(device.presenceUuid, true) }
            return KnownDesktop(device.presenceUuid, device.name, device.platform, device.wallpaperId,
                coverKey ?: same?.coverKey, same?.trustedHost)
        }

        fun read(raw: String?): Map<String, KnownDesktop> =
            if (raw == null) emptyMap() else runCatching {
                Json.decodeFromString<Map<String, KnownDesktop>>(raw)
            }.getOrDefault(emptyMap())

        fun encode(entries: Map<String, KnownDesktop>) = Json.encodeToString(entries)
    }
}

// An empty first snapshot is common before tsnet supplies its first peer list.
// Never infer a mesh address or a new grant from a LAN announcement.
internal class FirstPeerList {
    private var owner: String? = null
    private var until = 0L

    fun pending(account: String?, hasPeers: Boolean, now: Long): Boolean {
        if (account != owner) {
            owner = account
            until = now + 30_000L
        }
        if (hasPeers) until = 0L
        return account != null && now < until
    }
}

internal fun Map<String, KnownDesktop>.missingDesktops(
    members: Collection<String>, replies: Collection<AuroraDevice>,
): List<AuroraDevice> {
    val answered = replies.mapTo(hashSetOf()) { it.id }
    val liveIds = replies.mapTo(hashSetOf()) { it.hostUuid.lowercase() }
    return members.mapNotNull { peer ->
        val known = get(peer) ?: return@mapNotNull null
        if (peer in answered || known.presence.lowercase() in liveIds) null else known.offline(peer)
    }
}
