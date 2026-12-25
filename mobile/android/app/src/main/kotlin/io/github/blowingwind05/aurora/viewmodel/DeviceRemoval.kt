// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.model.AuroraUiState
import io.github.blowingwind05.aurora.model.HomePhase
import io.github.blowingwind05.aurora.model.KnownDesktop
import io.github.blowingwind05.aurora.model.SheetKind
import io.github.blowingwind05.aurora.model.displayHash

// Bind confirmation to the original account and announcement, never the list's fallback selection.
data class DeviceRemoval(
    val owner: String, val id: String, val presence: String, val name: String,
)

internal fun AuroraUiState.removalTarget(): DeviceRemoval? {
    if (activeSheet != SheetKind.DeviceMore || activeSession != null || connectingDesktop != null ||
        !signedIn || switchingAccountId != null || startup.phase != HomePhase.Ready) return null
    val device = devices.singleOrNull { it.id == selectedDeviceId } ?: return null
    if (device.online || device.canStream || device.presenceUuid.isBlank()) return null
    val owner = accountBinding(activeAccount)?.let(::displayHash) ?: return null
    if (owner != startup.preview?.owner) return null
    return DeviceRemoval(owner, device.id, device.presenceUuid, device.name)
}

internal data class DiscoveryReply(val presence: String, val peer: String? = null)

internal data class ForgottenDevices(
    val ids: Set<String>, val catalog: Map<String, KnownDesktop>, val state: AuroraUiState,
)

internal fun AuroraUiState.forgetOffline(
    target: DeviceRemoval, catalog: Map<String, KnownDesktop>, pending: List<DiscoveryReply>,
): ForgottenDevices? {
    if (removalTarget() != target || !catalog[target.id]?.presence.equals(target.presence, true)) return null

    // Include peers outside the current map, plus replies that have not reached the cards yet.
    // A public serverinfo UUID, IP address or mesh online flag is never an identity here.
    val peers = catalog.keys.toList()
    val candidates = catalog.values.mapTo(mutableListOf()) {
        AuroraNative.PresenceCandidate(it.presence, it.trustedHost, true, false, false)
    }
    fun live(presence: String, peer: String?, online: Boolean, stream: Boolean) {
        val host = catalog[peer]?.takeIf { it.presence.equals(presence, true) }?.trustedHost
        candidates += AuroraNative.PresenceCandidate(presence, host, peer != null, online, stream)
    }
    for (device in devices) if (device.online || device.canStream) {
        live(device.presenceUuid, device.tailnetPeerId, device.online, device.canStream)
    }
    for (reply in pending) live(reply.presence, reply.peer, true, false)
    val indices = AuroraNative.forgetPresence(candidates, peers.indexOf(target.id))
    if (indices.isEmpty()) return null
    val removed = indices.mapTo(mutableSetOf()) { peers[it] }
    // A peer may have been reassigned to a new announcement during this scan.
    if (pending.any { it.peer in removed } ||
        devices.any { (it.online || it.canStream) && (it.id in removed || it.tailnetPeerId in removed) }) return null

    val remaining = devices.filterNot { it.id in removed }
    // Rebuild even when removing the last card during warmup. Old previews lack stable peer IDs.
    val next = startup.copy(coverKeys = startup.coverKeys - removed).discovered(remaining, warming = false)
    return ForgottenDevices(removed, catalog - removed, copy(
        devices = remaining, startup = next, devicesRefreshing = false, activeSheet = null,
        selectedDeviceId = remaining.firstOrNull()?.id.orEmpty(),
        deviceUnlockPreferences = deviceUnlockPreferences - removed,
    ))
}
