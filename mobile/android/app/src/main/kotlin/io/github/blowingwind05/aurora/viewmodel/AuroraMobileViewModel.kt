// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import android.app.Application
import android.content.ClipboardManager
import io.github.blowingwind05.aurora.protocol.sync
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.net.Uri
import android.os.SystemClock
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import io.github.blowingwind05.aurora.BuildConfig
import io.github.blowingwind05.aurora.diagnostics.TraceLog
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.core.AndroidUnlockSecretStore
import io.github.blowingwind05.aurora.core.AuroraUnlockController
import io.github.blowingwind05.aurora.core.DeviceSecretKey
import io.github.blowingwind05.aurora.core.PrivacySession
import io.github.blowingwind05.aurora.media.AuroraStreamEngine
import io.github.blowingwind05.aurora.media.DesktopKeyboard
import io.github.blowingwind05.aurora.media.canType
import io.github.blowingwind05.aurora.media.DockKey
import io.github.blowingwind05.aurora.media.DockResult
import io.github.blowingwind05.aurora.media.dispatchDock
import io.github.blowingwind05.aurora.model.AccountProfile
import io.github.blowingwind05.aurora.model.HomePhase
import io.github.blowingwind05.aurora.model.HomePreview
import io.github.blowingwind05.aurora.model.StartupDisplay
import io.github.blowingwind05.aurora.model.KnownDesktop
import io.github.blowingwind05.aurora.model.missingDesktops
import io.github.blowingwind05.aurora.model.displayHash
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.QualityChoices
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.AuroraUiState
import io.github.blowingwind05.aurora.model.AuroraVkPlanRepository
import io.github.blowingwind05.aurora.model.CursorState
import io.github.blowingwind05.aurora.model.DeviceUnlockPreferences
import io.github.blowingwind05.aurora.model.HostResolutionMode
import io.github.blowingwind05.aurora.model.HostStreamProfile
import io.github.blowingwind05.aurora.model.MobileView
import io.github.blowingwind05.aurora.model.PortForwardRuleItem
import io.github.blowingwind05.aurora.model.PowerActionKind
import io.github.blowingwind05.aurora.model.PrivacyProtectionMode
import io.github.blowingwind05.aurora.model.RemoteDisplay
import io.github.blowingwind05.aurora.model.RouteKindLabel
import io.github.blowingwind05.aurora.model.SheetKind
import io.github.blowingwind05.aurora.model.StreamMetrics
import io.github.blowingwind05.aurora.model.VideoDefaults
import io.github.blowingwind05.aurora.model.StreamPreferences
import io.github.blowingwind05.aurora.model.SunshineAppEntry
import io.github.blowingwind05.aurora.model.ConnectingDesktop
import io.github.blowingwind05.aurora.model.ConnectionPhase
import io.github.blowingwind05.aurora.model.TerminalLineItem
import io.github.blowingwind05.aurora.model.TouchInputMode
import io.github.blowingwind05.aurora.model.TransferQueueItem
import io.github.blowingwind05.aurora.media.VideoFormat
import io.github.blowingwind05.aurora.model.VkPlanPreset
import io.github.blowingwind05.aurora.model.WallpaperChoice
import io.github.blowingwind05.aurora.network.AuroraTailnetClient
import io.github.blowingwind05.aurora.update.AndroidUpdateController
import kotlinx.coroutines.flow.map
import io.github.blowingwind05.aurora.protocol.AuroraAgentClient
import io.github.blowingwind05.aurora.protocol.AuroraIdentityStore
import io.github.blowingwind05.aurora.protocol.AuroraProtocolClient
import io.github.blowingwind05.aurora.protocol.BitrateSession
import io.github.blowingwind05.aurora.protocol.DesktopCoverCache
import io.github.blowingwind05.aurora.protocol.DisplaySession
import io.github.blowingwind05.aurora.protocol.DisplayTransport
import io.github.blowingwind05.aurora.protocol.SafetyOption
import io.github.blowingwind05.aurora.protocol.SafetyOwner
import io.github.blowingwind05.aurora.protocol.SafetySession
import io.github.blowingwind05.aurora.protocol.canRequestSas
import io.github.blowingwind05.aurora.protocol.SessionSafetyController
import io.github.blowingwind05.aurora.protocol.SessionSafetyState
import io.github.blowingwind05.aurora.protocol.SessionSafetyTransport
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.channels.ReceiveChannel
import kotlinx.coroutines.Dispatchers
import io.github.blowingwind05.aurora.core.RoutePolicy
import io.github.blowingwind05.aurora.protocol.PlaybackRoute
import io.github.blowingwind05.aurora.protocol.LaunchTls
import io.github.blowingwind05.aurora.protocol.PlaybackRoutes
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import io.github.blowingwind05.aurora.protocol.PrivacyStyle
import java.io.File
import java.security.MessageDigest
import java.security.SecureRandom
import java.util.concurrent.atomic.AtomicLong

internal fun decodeCover(bytes: ByteArray): Bitmap? {
    val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
    BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
    if (bounds.outMimeType != "image/jpeg" ||
        !AuroraNative.wallpaperValid(bytes, bounds.outWidth, bounds.outHeight)) return null
    val image = BitmapFactory.decodeByteArray(bytes, 0, bytes.size) ?: return null
    return image.takeIf { it.width == bounds.outWidth && it.height == bounds.outHeight }
}

class AuroraMobileViewModel(application: Application) : AndroidViewModel(application) {

    private val prefs = application.getSharedPreferences("aurora_mobile_v2_prefs", Context.MODE_PRIVATE)
    private val library = PrivacyPictures(application, prefs)
    private val identityStore = AuroraIdentityStore(File(application.filesDir, "identity"))
    val protocolClient = AuroraProtocolClient(identityStore)
    private val agentClient = AuroraAgentClient(identityStore)
    val tailnetClient = AuroraTailnetClient.get(application)
    val streamEngine = AuroraStreamEngine(application)
    private val unlockSecrets = AndroidUnlockSecretStore(application)
    private var unlockController: AuroraUnlockController? = null
    private var unlockMonitor: Job? = null
    private var unlockNoticeJob: Job? = null
    private var autoUnlockAttempted = false

    private val random = SecureRandom()
    private val lineSeq = AtomicLong(1L)
    private var toastClearJob: Job? = null
    private var streamLaunchJob: Job? = null
    private var bitrateSession: BitrateSession? = null

    private fun closeBitrateSession() {
        bitrateSession?.close()
        bitrateSession = null
    }
    private var streamEpoch = 0L
    private val privacy = PrivacySession()
    private var privacyJob: Job? = null
    private var wallpaperFeedback: Job? = null

    private fun revokePrivacy() {
        privacyJob?.cancel()
        privacyJob = null
        privacy.revoke()
    }
    private var displaySession: DisplaySession? = null
    private var safetyController: SessionSafetyController? = null
    private var accountAction: Job? = null
    private var pendingSwitch: String? = null
    private var accountObserver: Job? = null
    private var discoveryJob: Job? = null
    private var discoveryReplies: List<DiscoveryReply> = emptyList()
    private var capabilityJob: Job? = null
    @Volatile private var resumed = false
    @Volatile private var streamWindowFocused = false
    private var loginLinkDeadline = 0L
    private var grantJob: Job? = null
    private var grantRenewal: Pair<String, GrantRenewal>? = null
    private var playbackRoutes: PlaybackRoutes? = null
    private var routeJob: Job? = null
    @Volatile private var handingOff = false
    private var settingsRevision = 0L

    private fun cancelRoutes() {
        grantJob?.cancel()
        grantJob = null
        routeJob?.cancel()
        routeJob = null
        playbackRoutes = null
        handingOff = false
    }

    private var pathJob: Job? = null
    private var activeRelayLease: String? = null
    private var terminalEndpointPin: String? = null
    private var terminalReadOffset: Long = 0L
    private var lastWheelMask: Int = 0

    private val homePrefs = application.getSharedPreferences("home_preview_v1", Context.MODE_PRIVATE)
    private val firstPeerList = io.github.blowingwind05.aurora.model.FirstPeerList()
    private var settleUntil = 0L
    private val _uiState = MutableStateFlow(loadInitialState(application).copy(
        pictures = library.list(),
        startup = StartupDisplay(HomePhase.Checking, HomePreview.read(homePrefs.getString("home", null)))
    ))

    private fun savePreview(next: StartupDisplay) {
        if (next.preview != _uiState.value.startup.preview)
            homePrefs.edit().putString("home", next.preview?.encode()).apply()
    }
    val uiState: StateFlow<AuroraUiState> = _uiState.asStateFlow()

    val updates = AndroidUpdateController(
        application, viewModelScope,
        uiState.map { it.activeSession != null || it.connectingDesktop != null },
        checking = { active -> _uiState.update { it.copy(checkingUpdate = active) } },
        notify = { showToast(it) },
    )

    class DeviceCover(
        private val account: AccountProfile, private val source: AuroraDevice, val bitmap: Bitmap,
        val revision: String,
    ) {
        fun matches(owner: AccountProfile?, device: AuroraDevice) = owner?.id == account.id &&
            owner.login == account.login && owner.network == account.network && source.id == device.id &&
            source.hostUuid == device.hostUuid && source.serverUuid == device.serverUuid &&
            source.certSha256Hex.equals(device.certSha256Hex, true)
    }

    private val covers = MutableStateFlow<Map<String, DeviceCover>>(emptyMap())
    val deviceCovers = covers.asStateFlow()
    private val coverPoller = CoverPoller(viewModelScope, SystemClock::elapsedRealtime,
        AuroraNative.wallpaperLimits[2].toLong()) { firstImageFor ->
        val state = _uiState.value
        val account = state.coverAccount(accountAction?.isActive == true) ?: return@CoverPoller
        val owner = accountBinding(account) ?: return@CoverPoller
        val devices = state.devices.associateBy { it.id }
        covers.update { old -> old.filter { (id, cover) -> devices[id]?.let { cover.matches(account, it) } == true } }
        withContext(Dispatchers.IO) { checkCovers(state, account, owner, this@CoverPoller, firstImageFor) }
    }

    private fun coverTarget(device: AuroraDevice, owner: String, saved: Map<String, *>): CoverTarget? {
        val pin = device.certSha256Hex?.takeIf { AuroraProtocolClient.isCertificatePin(it) } ?: return null
        // An address hint must resolve to a unique paired server.
        val uuid = device.serverUuid ?: saved.entries.singleOrNull {
            pin.equals(it.value as? String, true)
        }?.key?.removePrefix("paired_cert_uuid_") ?: return null
        if (uuid.isBlank() || !pin.equals(saved["paired_cert_uuid_$uuid"] as? String, true)) return null
        val directory = File(getApplication<Application>().cacheDir, "desktop-covers")
        return CoverTarget(device, uuid, pin, DesktopCoverCache(directory, owner, uuid, pin, ::decodeCover))
    }

    private data class CoverTarget(
        val device: AuroraDevice, val uuid: String, val pin: String, val cache: DesktopCoverCache<Bitmap>,
    )

    private suspend fun fetchCover(target: CoverTarget, owner: String, meshAvailable: Boolean): Bitmap? {
        val (device, uuid, pin, cache) = target
        val peer = GrantPeer.from(device, owner)
        val job = kotlin.coroutines.coroutineContext[Job]
        suspend fun renew(host: String, port: Int, http: Int): Boolean {
            val identity = identityStore.loadExisting() ?: return false
            if (peer == null || !prefs.getBoolean(peer.marker(uuid, pin, identity.certificateSha256), false))
                return false
            fun current(): Boolean {
                val state = _uiState.value
                // Only reached after failed authentication. Leave the stream's own grant to playback.
                return job?.isActive == true && state.signedIn && state.connectingDesktop == null &&
                    !state.activeSession?.device?.serverUuid.equals(uuid, true) &&
                    accountBinding(state.activeAccount) == owner &&
                    savedCertFor(uuid, null).equals(pin, true) && state.devices.any {
                        it.id == device.id && it.hostUuid == device.hostUuid && GrantPeer.from(it, owner) == peer
                    }
            }
            if (!current()) return false
            return requestGrant(tailnetClient, protocolClient, random, peer, identity, uuid, pin,
                host, port, http, ::current) is GrantResult.Verified && current()
        }
        val routes = mutableListOf<suspend (String) -> ByteArray?>()
        device.lanAddress?.takeIf { it.isNotBlank() && device.httpsPort in 1..65535 }?.let { host ->
            routes.add { revision ->
                protocolClient.fetchAuroraWallpaper(host, device.httpsPort, pin, uuid, revision) {
                    renew(host, device.httpsPort, device.httpPort)
                }
            }
        }
        device.tailscaleAddress?.takeIf { meshAvailable }?.let { peer ->
            routes.add { revision ->
                withCoverForward(peer, open = { id, port ->
                    tailnetClient.startPortForward(id, "Aurora", device.name, peer, port, localPort = 0)
                }, close = tailnetClient::stopPortForward) { port ->
                    protocolClient.fetchAuroraWallpaper("127.0.0.1", port, pin, uuid, revision) {
                        renew("127.0.0.1", port, AuroraNative.GAMESTREAM_HTTP_PORT)
                    }
                }
            }
        }
        return cache.refresh(routes)
    }

    private suspend fun checkCovers(
        state: AuroraUiState, account: AccountProfile, owner: String, poller: CoverPoller, firstImageFor: String?,
    ) {
        val context = kotlin.coroutines.coroutineContext
        fun publish(target: CoverTarget, image: Bitmap) {
            val device = target.device
            val cover = DeviceCover(account, device, image, target.cache.revision)
            val current = _uiState.value
            if (!current.signedIn || current.devices.none { cover.matches(current.activeAccount, it) }) return
            covers.update {
                context.ensureActive()
                it + (device.id to cover)
            }
        }

        val saved = prefs.all.filterKeys { it.startsWith("paired_cert_uuid_") }
        val pending = linkedMapOf<String, CoverTarget>()
        // Load all available covers before spending time on any network request.
        for (device in state.devices) {
            context.ensureActive()
            val target = coverTarget(device, owner, saved) ?: continue
            val existing = covers.value[device.id]
            val reachable = device.online && device.canStream &&
                ((!device.lanAddress.isNullOrBlank() && device.httpsPort in 1..65535) ||
                    GrantPeer.from(device, owner) != null)
            val needed = poller.needsFetch(target.cache, device.wallpaperRevision, existing?.revision, reachable,
                afterAuthorization = device.id == firstImageFor) {
                publish(target, it)
            }
            if (needed) pending.putIfAbsent(target.cache.key, target)
        }
        if (pending.isEmpty() || runCatching { identityStore.loadExisting() }.getOrNull() == null) return
        // The foreground account observer may be stopped. Check the local node once per due batch.
        val node = try {
            tailnetClient.readStatus()?.takeIf { status ->
                status.running && accountBinding(status.profiles.singleOrNull { it.id == status.activeId }) == owner
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            TraceLog.fault("cover", "status_failed", e)
            null
        }
        // Download first covers before refreshing devices that already have an image.
        for (target in pending.values.sortedBy { if (it.device.id == firstImageFor) 0 else if (it.cache.revision.isEmpty()) 1 else 2 }) {
            context.ensureActive()
            val device = target.device
            val current = _uiState.value
            // Discovery may have merged LAN and mesh while we waited. Its queued pass owns the new route.
            if (!current.signedIn || accountBinding(current.activeAccount) != owner ||
                !savedCertFor(target.uuid, null).equals(target.pin, true) ||
                current.devices.none { it.sameCoverTarget(device) }) continue
            if (!poller.begin(target.cache.key, device.wallpaperRevision)) continue
            try {
                if (node == null) continue
                val mesh = GrantPeer.from(device, owner)?.let { it.unavailable(node) == null } == true
                fetchCover(target, owner, mesh)?.let { publish(target, it) }
                TraceLog.event("cover", "complete", "ok" to target.cache.confirmed)
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                TraceLog.fault("cover", "fetch_failed", e)
            } finally {
                poller.finish(target.cache.key, target.cache.revision)
            }
        }
    }

    private fun AuroraDevice.sameCoverTarget(other: AuroraDevice) =
        online && canStream && id == other.id && hostUuid == other.hostUuid && serverUuid == other.serverUuid &&
            certSha256Hex.equals(other.certSha256Hex, true) && lanAddress == other.lanAddress &&
            httpsPort == other.httpsPort && httpPort == other.httpPort && wallpaperRevision == other.wallpaperRevision &&
            tailnetPeerId == other.tailnetPeerId && tailscaleAddress == other.tailscaleAddress

    private fun loadInitialState(app: Application): AuroraUiState {
        val defaultInput = TouchInputMode.fromLabel(prefs.getString("default_input_mode", null))
        val lowLatencyDecode = prefs.getBoolean("low_latency_hw_decode", true)

        val vkPresets = AuroraVkPlanRepository.loadBuiltInPresets(app)

        return AuroraUiState(
            defaultInputMode = defaultInput,
            lowLatencyHwDecode = lowLatencyDecode,
            vkPresets = vkPresets,
            defaultVideo = VideoDefaults(
                hdr = prefs.getBoolean("default_hdr", StreamPreferences.defaultHdr),
            ),
        )
    }

    // =========================================================================
    // Per-Host Profile Persistence & Pairing Certificate Store
    // =========================================================================

    private fun hostProfileKey(device: AuroraDevice): String =
        device.hostUuid.takeIf { it.isNotBlank() } ?: device.id

    private fun unlockKey(device: AuroraDevice, account: AccountProfile? = _uiState.value.activeAccount): DeviceSecretKey {
        val host = device.tailnetPeerId?.takeIf { it.isNotBlank() }?.let { "peer:$it" }
            ?: "host:${device.serverUuid?.takeIf { it.isNotBlank() } ?: hostProfileKey(device)}"
        return DeviceSecretKey(account?.network, accountBinding(account), host)
    }

    private fun withUnlockProfile(profile: HostStreamProfile, device: AuroraDevice,
                                  account: AccountProfile? = _uiState.value.activeAccount): HostStreamProfile {
        val unlock = unlockPreferences(device, account)
        return profile.copy(hasSavedPassword = unlock.hasSavedPassword, autoUnlockEnabled = unlock.autoUnlockEnabled)
    }

    private fun unlockPreferences(device: AuroraDevice, account: AccountProfile?): DeviceUnlockPreferences {
        val key = unlockKey(device, account)
        return DeviceUnlockPreferences(
            hasSavedPassword = unlockSecrets.hasSavedPassword(key),
            autoUnlockEnabled = unlockSecrets.autoUnlockEnabled(key),
        )
    }

    private fun refreshUnlockProfile(device: AuroraDevice) {
        _uiState.update { state ->
            state.copy(deviceUnlockPreferences = state.deviceUnlockPreferences +
                (device.id to unlockPreferences(device, state.activeAccount)),
                activeSession = state.activeSession?.let {
                    if (it.device.id == device.id) it.copy(hostProfile = withUnlockProfile(it.hostProfile, it.device, state.activeAccount))
                    else it
                })
        }
    }

    fun saveUnlockPassword(device: AuroraDevice, password: String, automatic: Boolean): Boolean {
        val target = (_uiState.value.activeSession?.device ?: _uiState.value.selectedDevice)
            ?.takeIf { it.id == device.id && unlockKey(it) == unlockKey(device) } ?: return false
        if (_uiState.value.activeSession?.watchOnly == true) return false
        val key = unlockKey(target)
        if (password.isNotEmpty() && !AuroraNative.Unlock.validSecret(password)) {
            showToast("请输入有效的锁屏密码或 PIN（最多 512 字节）")
            return false
        }
        return try {
            if (password.isNotEmpty()) unlockSecrets.savePassword(key, password, automatic)
            else unlockSecrets.setAutoUnlockEnabled(key, automatic)
            if (password.isNotEmpty() || !automatic) unlockController?.cancelAttempt()
            refreshUnlockProfile(target)
            true
        } catch (_: Exception) {
            showToast("无法保存解锁设置，请检查密码后重试")
            false
        }
    }

    fun clearUnlockPassword(device: AuroraDevice): Boolean {
        val target = (_uiState.value.activeSession?.device ?: _uiState.value.selectedDevice)
            ?.takeIf { it.id == device.id && unlockKey(it) == unlockKey(device) } ?: return false
        if (_uiState.value.activeSession?.watchOnly == true) return false
        return try {
            unlockSecrets.clearPassword(unlockKey(target))
            unlockController?.cancelAttempt()
            refreshUnlockProfile(target)
            true
        } catch (_: Exception) {
            showToast("无法清除已保存密码")
            false
        }
    }

    fun setStreamAutoUnlock(enabled: Boolean) {
        val session = _uiState.value.activeSession ?: return
        if (session.watchOnly) return
        if (enabled && !session.hostProfile.hasSavedPassword) {
            openSheet(SheetKind.UnlockPassword, session.device.id)
            _uiState.update { it.copy(unlockEnableAfterSave = true) }
        } else {
            saveUnlockPassword(session.device, "", enabled)
        }
    }

    fun triggerManualUnlock() {
        val session = _uiState.value.activeSession ?: return
        if (session.watchOnly || !session.hostProfile.hasSavedPassword || session.unlockBusy) return
        if (unlockController?.triggerManualUnlock() == true) {
            autoUnlockAttempted = true
            _uiState.update { it.copy(activeSession = it.activeSession?.copy(unlockRetryNeeded = true)) }
        } else {
            showToast("无法确认远端锁屏状态，请手动解锁")
        }
    }

    private fun loadHostProfile(hostKey: String, defaults: AuroraUiState = _uiState.value): HostStreamProfile {
        val prefix = "hp_${hostKey}_"
        val video = defaults.defaultVideo
        val defaultInput = defaults.defaultInputMode
        return prefs.readHostPicture(hostKey).copy(
            hdrEnabled = prefs.getBoolean("${prefix}hdr", video.hdr),
            playAudioOnPhone = prefs.getBoolean("${prefix}phone_audio", true),
            muteHostSpeakers = prefs.getBoolean("${prefix}mute_host", false),
            inputMode = TouchInputMode.fromLabel(prefs.getString("${prefix}input", defaultInput.label)),
            activeVkPresetId = prefs.getString("${prefix}vk", "fps-pro") ?: "fps-pro",
        )
    }

    private fun saveHostProfile(profile: HostStreamProfile, confirmedChroma: Int? = null) {
        val prefix = "hp_${profile.hostKey}_"
        prefs.edit()
            .writeHostPicture(profile, confirmedChroma)
            .putBoolean("${prefix}phone_audio", profile.playAudioOnPhone)
            .putBoolean("${prefix}mute_host", profile.muteHostSpeakers)
            .putString("${prefix}input", profile.inputMode.label)
            .putString("${prefix}vk", profile.activeVkPresetId)
            .apply()
        _uiState.update { st ->
            st.copy(
                hostProfiles = st.hostProfiles + (profile.hostKey to profile),
                activeSession = st.activeSession?.let { sess ->
                    if (hostProfileKey(sess.device) == profile.hostKey)
                        sess.copy(hostProfile = withUnlockProfile(profile, sess.device, st.activeAccount))
                    else sess
                },
            )
        }
    }

    private fun savedCertFor(hostUuid: String?, hostIp: String?): String? {
        if (!hostUuid.isNullOrBlank()) {
            prefs.getString("paired_cert_uuid_$hostUuid", null)?.let {
                return it.takeIf { pin -> AuroraProtocolClient.isCertificatePin(pin) }
            }
        }
        if (!hostIp.isNullOrBlank()) {
            return prefs.getString("paired_cert_ip_$hostIp", null)?.takeIf { AuroraProtocolClient.isCertificatePin(it) }
        }
        return null
    }

    private fun persistPairedCert(hostUuid: String?, hostIp: String?, certHex: String) {
        val editor = prefs.edit()
        if (!hostUuid.isNullOrBlank()) editor.putString("paired_cert_uuid_$hostUuid", certHex)
        if (!hostIp.isNullOrBlank()) editor.putString("paired_cert_ip_$hostIp", certHex)
        editor.apply()
    }

    // =========================================================================
    // Navigation & Sheets
    // =========================================================================

    fun navigate(view: MobileView, deviceId: String? = null) {
        TraceLog.event("ui", "navigate", "view" to view)
        if (!view.enabled) return
        _uiState.update { state ->
            state.copy(
                selectedDeviceId = deviceId ?: state.selectedDeviceId,
                currentView = view,
                activeSheet = null,
                toastMessage = null,
            )
        }
        when (view) {
            MobileView.Devices -> {
                if (discoveryJob?.isActive != true) observeAccount()
            }
            MobileView.Terminal -> connectOrResumeTerminal()
            MobileView.PortForward -> refreshPortForwards()
            MobileView.FileHub -> refreshRemoteFiles()
            else -> Unit
        }
    }

    fun openSheet(kind: SheetKind, deviceId: String? = null) {
        TraceLog.event("ui", "sheet", "kind" to kind)
        settingsRevision++
        _uiState.update { state ->
            val targetDevice = deviceId ?: state.selectedDeviceId
            val saved = if (kind == SheetKind.Screensaver) {
                (state.activeSession?.device ?: state.devices.find { it.id == targetDevice })?.let {
                    library.selection(hostProfileKey(it), state.pictures)
                }
            } else null
            state.copy(
                selectedDeviceId = targetDevice,
                activeSheet = kind,
                unlockEnableAfterSave = false,
                savedWallpaper = saved ?: state.savedWallpaper,
                draftWallpaper = saved?.previewChoice ?: state.draftWallpaper,
                wallpaperApplied = null,
            )
        }
    }

    fun closeSheet() {
        TraceLog.event("ui", "dismiss")
        _uiState.update { it.copy(activeSheet = null) }
    }

    fun showToast(message: String, durationMs: Long = 2200L) {
        toastClearJob?.cancel()
        val nextId = System.currentTimeMillis()
        _uiState.update { it.copy(toastMessage = message, toastId = nextId) }
        toastClearJob = viewModelScope.launch {
            delay(durationMs)
            _uiState.update { state ->
                if (state.toastId == nextId) state.copy(toastMessage = null) else state
            }
        }
    }

    // =========================================================================
    // Real Discovery: LAN Presence + Saved Direct Hosts + Tailscale Mesh
    // =========================================================================

    fun onLocalAccessGranted() = observeAccount()

    fun refreshDevices() {
        TraceLog.event("discovery", "refresh")
        if (_uiState.value.devicesRefreshing) return
        _uiState.update { it.copy(devicesRefreshing = true) }
        observeAccount()
    }

    fun confirmDeviceRemoval(target: DeviceRemoval) {
        val state = _uiState.value
        if (accountAction?.isActive == true || state.removalTarget() != target) return
        val key = "known:${target.owner}"
        val catalog = KnownDesktop.read(homePrefs.getString(key, null))
        val pending = if (discoveryJob?.isActive == true) discoveryReplies else emptyList()
        val forgotten = state.forgetOffline(target, catalog, pending)
        if (forgotten == null) {
            closeSheet()
            showToast("设备状态已变化，请刷新后重试")
            return
        }

        // Discovery publishes on Main. Invalidate its captured catalog before writing both
        // views of history in one edit. The next scan needs a new, nonce-checked reply.
        discoveryJob?.cancel()
        capabilityJob?.cancel()
        coverPoller.pause()
        homePrefs.edit()
            .putString(key, KnownDesktop.encode(forgotten.catalog))
            .putString("home", forgotten.state.startup.preview?.encode())
            .apply()
        _uiState.value = forgotten.state
        covers.update { it - forgotten.ids }
        coverPoller.refresh()
        observeAccount()
    }

    fun refreshAccountStatus() {
        TraceLog.event("login", "refresh")
        _uiState.update { it.copy(accountRefreshing = true) }
        observeAccount()
    }

    // Only a paired HTTPS response over this peer (or its verified grant) can bind
    // two different announcements to the same host for removal. Never infer it from IP.
    private fun rememberPairedHost(device: AuroraDevice, account: String?, route: LaunchRoute) {
        val peer = GrantPeer.from(device, account) ?: return
        if (route.endpoint.route.kind != 2 && route.authorization.grant == null) return
        if (peer.account != accountBinding(_uiState.value.activeAccount) || device.presenceUuid.isBlank()) return
        val key = "known:" + displayHash(peer.account)
        val catalog = KnownDesktop.read(homePrefs.getString(key, null))
        val known = catalog[peer.id]?.takeIf { it.presence.equals(device.presenceUuid, true) } ?: return
        val host = route.authorization.info.uniqueId
        if (known.trustedHost.equals(host, true)) return
        val next = catalog + (peer.id to known.copy(trustedHost = host))
        homePrefs.edit().putString(key, KnownDesktop.encode(next)).apply()
    }

    private suspend fun probeHostDevice(
        ip: String,
        fallbackName: String = ip,
        fallbackPlatform: String = "",
        fallbackUuid: String? = null,
        wallpaperIdx: Int = 0,
    ): AuroraDevice? {
        val info = protocolClient.probeServerInfo(ip)
        val resolvedUuid = info?.uniqueId ?: fallbackUuid ?: "host-$ip"
        val pin = savedCertFor(resolvedUuid, ip)
        if (info == null) return null
        val hostName = info.hostname.takeIf { it.isNotBlank() } ?: fallbackName
        val platform = fallbackPlatform
        val wallpapers = WallpaperChoice.BuiltInPresets
        val wpId = wallpapers[wallpaperIdx % wallpapers.size].id
        val displays = listOf(
            RemoteDisplay(
                id = "primary",
                name = "主显示器",
                width = info.displayWidth,
                height = info.displayHeight,
                refreshRate = 60.0,
                wallpaperId = wpId,
            )
        )

        return AuroraDevice(
            id = "host-$resolvedUuid",
            name = hostName,
            platform = platform,
            online = true,
            canStream = true,
            lanAddress = ip,
            httpPort = info.httpPort,
            httpsPort = info.httpsPort,
            macAddress = info.macAddress,
            hostUuid = resolvedUuid,
            serverUuid = info.uniqueId,
            certSha256Hex = pin,
            serverCodecModeSupport = info.serverCodecModeSupport,
            rttMs = info.rttMs,
            supportsPrivacy = info.supportsSessionPrivacy == true,
            supportsVirtualDisplay = info.supportsSessionDisplays == true,
            supportsCustomScreensaver = info.supportsSessionPrivacy == true,
            wallpaperId = wpId,
            displays = displays,
        )
    }

    private fun AuroraDevice.withDiscoveryCapabilities(agentCaps: AuroraAgentClient.AgentCapabilities): AuroraDevice {
        val enriched = withCapabilities(agentCaps)
        if (lanAddress == null) return enriched
        val wallpapers = WallpaperChoice.BuiltInPresets
        val wallpaperIdx = wallpapers.indexOfFirst { it.id == wallpaperId }.coerceAtLeast(0)
        val displays = agentCaps.displays.takeIf { it.isNotEmpty() }?.mapIndexed { dIdx, d ->
            RemoteDisplay(
                id = d.id,
                name = d.name,
                width = d.width,
                height = d.height,
                refreshRate = d.refreshRate,
                wallpaperId = wallpapers[(wallpaperIdx + dIdx) % wallpapers.size].id,
                isVirtual = d.virtual,
            )
        } ?: displays
        return enriched.copy(
            name = if (serverUuid == null) agentCaps.hostname.ifBlank { name } else name,
            platform = agentCaps.os.ifBlank { platform },
            displays = displays,
        )
    }

    private suspend fun scanLan(emit: suspend (AuroraProtocolClient.LanPresenceHit) -> Unit): Int {
        val seen = java.util.concurrent.ConcurrentHashMap.newKeySet<String>()
        return protocolClient.scanLanPresence(timeoutMs = 700) { hit ->
            if (seen.add(hit.address) && seen.size <= 128) emit(hit)
        }.size
    }

    private suspend fun discoverDevices(
        status: AuroraTailnetClient.TailnetStatusSnapshot?, silent: Boolean, warmUntil: Long,
        awaitingPeers: Boolean, firstLan: ReceiveChannel<AuroraProtocolClient.LanPresenceHit>? = null,
    ) {
        val scan = TraceLog.now()
        TraceLog.event("discovery", "begin", "scan" to scan, "onlinePeers" to status?.peers?.count { it.online })
        val context = kotlin.coroutines.coroutineContext
        val observed = mutableListOf<DiscoveryReply>()
        discoveryReplies = observed
        val lan = sortedMapOf<Int, AuroraDevice>()
        val mesh = sortedMapOf<Int, AuroraDevice>()
        val profile = _uiState.value.activeAccount
        val ownerKey = accountBinding(profile)?.takeIf { status?.running == true && status.activeId == profile?.id }
            ?.let { "known:" + displayHash(it) }
        val stored = ownerKey?.let { homePrefs.getString(it, null) }
        val catalog = KnownDesktop.read(stored)
        val members = status?.peers.orEmpty().mapTo(linkedSetOf()) { it.id }
        val departed = catalog.filterKeys { it !in members }.values.mapTo(hashSetOf()) { it.presence.lowercase() }
        val provisional = awaitingPeers && ownerKey != null && members.isEmpty() && catalog.isNotEmpty()
        val initial = _uiState.value.let { state ->
            state.startup.phase == HomePhase.Discovering || state.devices.none { it.online }
        }
        val cellular = tailnetClient.cellularOnly
        val warmPeers = if (SystemClock.elapsedRealtime() < warmUntil && initial && cellular) {
            status?.peers.orEmpty().asSequence().filter { it.online && it.id in catalog }.take(4).map { it.id }.toSet()
        } else emptySet()
        fun publish(final: Boolean): List<AuroraDevice> {
            context.ensureActive()
            if (accountBinding(_uiState.value.activeAccount) != accountBinding(profile)) throw CancellationException()
            val devices = mutableListOf<AuroraDevice>()
            val candidates = mutableListOf<AuroraNative.PresenceCandidate>()
            fun collect(device: AuroraDevice, viaMesh: Boolean) {
                devices += device
                val server = device.hostUuid.takeIf { !viaMesh && device.canStream }
                candidates += AuroraNative.PresenceCandidate(
                    "presence:${device.presenceUuid.lowercase()}", server, viaMesh, device.online, device.canStream,
                )
            }
            lan.values.forEach { entry ->
                // While the first map loads, only a saved server UUID pin qualifies.
                // The normal paired HTTPS check still runs before streaming.
                val visible = entry.presenceUuid.lowercase() !in departed ||
                    mesh.values.any { it.presenceUuid.equals(entry.presenceUuid, true) } ||
                    (provisional && entry.canStream && savedCertFor(entry.serverUuid, null) != null)
                if (visible) collect(entry, false)
            }
            mesh.values.forEach { collect(it, true) }
            catalog.missingDesktops(members, mesh.values).forEach {
                collect(it, true)
            }
            // Preserve other offline cards without creating any mesh candidates.
            val offline = if (provisional) catalog.filterValues { known ->
                candidates.none { it.identity == "presence:" + known.presence.lowercase() }
            }.map { (id, known) -> known.offline(id) } else emptyList()
            val state = _uiState.value
            val known = state.devices.associateBy { it.id }
            val results = AuroraNative.mergePresence(candidates).map { row ->
                val device = mergedDevice(devices, candidates, row)
                val prior = known[device.id]
                if (device.online && prior != null && prior.agentAvailable && prior.hostUuid == device.hostUuid &&
                    prior.certSha256Hex == device.certSha256Hex && prior.tailnetPeerId == device.tailnetPeerId) {
                    device.copy(agentAvailable = true, supportsPower = prior.supportsPower,
                        supportsClipboard = prior.supportsClipboard, supportsFiles = prior.supportsFiles,
                        supportsTerminal = prior.supportsTerminal, displays = prior.displays)
                } else device
            } + offline
            val profiles = state.hostProfiles.toMutableMap()
            results.forEach { device ->
                val key = hostProfileKey(device)
                profiles.getOrPut(key) { loadHostProfile(key) }
            }
            val selected = results.firstOrNull { it.id == state.selectedDeviceId }
                ?: results.firstOrNull { it.hostUuid == state.selectedDevice?.hostUuid }
                ?: results.firstOrNull()
            val startup = if (status?.running == true && state.signedIn &&
                status.activeId == state.activeAccount?.id) {
                val owner = accountBinding(state.activeAccount)
                val saved = prefs.all.filterKeys { it.startsWith("paired_cert_uuid_") }
                val next = catalog.toMutableMap()
                val keys = mutableMapOf<String, String>()
                for (device in results) {
                    val peer = device.tailnetPeerId
                    val previous = catalog[peer]?.takeIf { it.presence.equals(device.presenceUuid, true) }
                    val cover = owner?.let { coverTarget(device, it, saved)?.cache?.key }
                        ?: previous?.coverKey
                    if (cover != null) keys[device.id] = cover
                    if (peer != null) KnownDesktop.fromReply(device, cover, previous)?.let { next[peer] = it }
                }
                if (final && ownerKey != null && accountBinding(state.activeAccount) == accountBinding(profile) &&
                    next != catalog) {
                    homePrefs.edit().putString(ownerKey, KnownDesktop.encode(next)).apply()
                }
                val display = state.startup.copy(coverKeys = keys)
                if (final) display.discovered(results, SystemClock.elapsedRealtime() < settleUntil)
                else display.copy(phase = HomePhase.Ready)
            } else if (status?.nodeState == AuroraNative.NODE_STARTING && profile?.id == status.activeId) {
                val owner = accountBinding(profile)
                val saved = prefs.all.filterKeys { it.startsWith("paired_cert_uuid_") }
                state.startup.withLanResults(results, owner?.let(::displayHash), coverKey = { device ->
                    owner?.let { coverTarget(device, it, saved)?.cache?.key }
                }) { uuid ->
                    savedCertFor(uuid, null)
                }
            } else state.startup.copy(earlyLanIds = emptySet())
            if (startup.earlyLanIds.isNotEmpty() && state.startup.earlyLanIds.isEmpty()) {
                TraceLog.event("discovery", "lan_ready", "count" to startup.earlyLanIds.size,
                    "ms" to (TraceLog.now() - scan))
            }
            if (final) savePreview(startup)
            _uiState.update { it.copy(
                startup = startup,
                devices = results,
                hostProfiles = profiles,
                deviceUnlockPreferences = results.associate { device -> device.id to unlockPreferences(device, it.activeAccount) },
                selectedDeviceId = selected?.id.orEmpty(),
            ) }
            TraceLog.event("discovery", "publish", "scan" to scan, "lan" to lan.size, "mesh" to mesh.size,
                "count" to results.size, "online" to results.count { it.online },
                "awaitingPeers" to provisional, "ready" to (startup.phase == HomePhase.Ready && state.signedIn), "complete" to final, "ms" to (TraceLog.now() - scan))
            coverPoller.refresh()
            return results
        }
        // Publish first-login results immediately. A routine refresh keeps the
        // previous list intact until both discovery paths have settled.
        kotlinx.coroutines.coroutineScope {
            launch {
                if (cellular) return@launch
                probeAsReceived({ emit: suspend (AuroraProtocolClient.LanPresenceHit) -> Unit ->
                    var count = 0
                    if (firstLan != null) {
                        for (hit in firstLan) {
                            count++
                            emit(hit)
                        }
                    } else count = scanLan(emit)
                    TraceLog.event("discovery", "lanReplies", "scan" to scan, "count" to count, "ms" to (TraceLog.now() - scan))
                }, { idx, hit ->
                    val device = probeHostDevice(
                        ip = hit.address,
                        fallbackName = hit.name,
                        fallbackPlatform = hit.platform,
                        fallbackUuid = hit.presenceUuid,
                        wallpaperIdx = idx,
                    ) ?: AuroraDevice(
                        id = "lan-${hit.presenceUuid}",
                        name = hit.name,
                        platform = hit.platform,
                        online = true,
                        canStream = false,
                        lanAddress = hit.address,
                        hostUuid = hit.presenceUuid,
                        certSha256Hex = savedCertFor(hit.presenceUuid, hit.address),
                        wallpaperId = WallpaperChoice.BuiltInPresets[idx % WallpaperChoice.BuiltInPresets.size].id,
                    )
                    device.copy(wallpaperRevision = hit.wallpaperRevision, presenceUuid = hit.presenceUuid)
                }, onReceived = { observed += DiscoveryReply(it.presenceUuid) }) { idx, entry ->
                    lan[idx] = entry
                    if (initial) publish(false)
                }
            }
            if (status?.running == true) {
                probeConcurrently(status.peers.filter { it.online }, { idx, peer ->
                    var request = byteArrayOf()
                    val reply = probeWithFinalRetry(peer.id in warmPeers, warmUntil, SystemClock::elapsedRealtime) { warm ->
                        request = AuroraNative.encodePresenceRequest(ByteArray(16).also { random.nextBytes(it) })
                        tailnetClient.probePeerPresence(peer.id, peer.ipv4, request, warm)
                    }
                    TraceLog.event("discovery", "meshReply", "scan" to scan, "peer" to TraceLog.peer(peer.ipv4),
                        "replied" to (reply != null), "ms" to (TraceLog.now() - scan))
                    if (reply == null) return@probeConcurrently null
                    val hit = AuroraNative.decodePresenceReply(reply, request, "", peer.ipv4)
                    if (hit == null) {
                        TraceLog.event("discovery", "invalid_reply",
                            "trace" to io.github.blowingwind05.aurora.network.presenceTrace(request))
                        return@probeConcurrently null
                    }
                    observed += DiscoveryReply(hit.uuid, peer.id)
                    AuroraDevice(
                        id = peer.id, name = hit.name, platform = hit.platform,
                        online = true, canStream = hit.hosting,
                        wallpaperRevision = hit.wallpaperRevision, presenceUuid = hit.uuid,
                        tailscaleAddress = peer.ipv4, tailnetPeerId = peer.id,
                        hostUuid = hit.uuid, certSha256Hex = savedCertFor(hit.uuid, peer.ipv4),
                        wallpaperId = WallpaperChoice.BuiltInPresets[idx % WallpaperChoice.BuiltInPresets.size].id,
                    )
                }) { idx, entry ->
                    mesh[idx] = entry
                    if (initial) publish(false)
                }
            }
        }
        kotlin.coroutines.coroutineContext.ensureActive()
        val finalDevices = publish(true)
        if (!silent) {
            showToast(if (finalDevices.isEmpty()) "未发现在线电脑" else "已发现 ${finalDevices.count { it.online }} 台在线电脑")
        }
        // Keep slow paired companion requests off the critical discovery path.
        capabilityJob?.cancel()
        capabilityJob = viewModelScope.launch {
            val paired = finalDevices.filter { it.online && it.certSha256Hex != null }
            probeConcurrently(paired, { _, device -> device to companionCapabilities(device) }) { _, (device, caps) ->
                _uiState.update { state ->
                    state.copy(devices = state.devices.map { if (it != device) it else if (caps != null) it.withDiscoveryCapabilities(caps) else it.withCapabilities(null) })
                }
            }
        }
    }

    // =========================================================================
    // Tailscale Account Management (Zero Mock Accounts)
    // =========================================================================

    fun onAppResumed() {
        updates.resume()
        resumed = true
        coverPoller.refresh()
        refreshClipboard()
        observeAccount()
    }

    fun onStreamWindowFocus(focused: Boolean) {
        streamWindowFocused = focused
        if (!focused) {
            safetyController?.cancelSas()
            releaseDesktopKeys()
        }
    }

    fun onAppPaused() {
        updates.pause()
        onStreamWindowFocus(false)
        resumed = false
        stopClipboard()
        accountObserver?.cancel()
        discoveryJob?.cancel()
        capabilityJob?.cancel()
    }

    fun consumeBrowserLoginUrl() {
        _uiState.update { it.copy(browserLoginUrl = null) }
    }

    // One foreground observer owns account publication. Device probes can be slow
    // and are cancelled independently when a newer profile or peer list arrives.
    private fun observeAccount() {
        accountObserver?.cancel()
        if (!resumed || accountAction?.isActive == true) return
        accountObserver = viewModelScope.launch {
            // Buffer only this scan's announcements while the local account is loading.
            // A new observer owns a new channel, including after an account change.
            val cold = _uiState.value
            var firstLan = if (cold.startup.phase == HomePhase.Checking && cold.currentView == MobileView.Devices &&
                cold.activeSession == null && !tailnetClient.cellularOnly) {
                Channel<AuroraProtocolClient.LanPresenceHit>(128).also { channel ->
                    launch {
                        try {
                            scanLan { channel.trySend(it) }
                        } catch (failure: CancellationException) {
                            throw failure
                        } catch (failure: Exception) {
                            TraceLog.fault("discovery", "lan_start", failure)
                        } finally {
                            channel.close()
                        }
                    }
                }
            } else null
            var previous: AuroraTailnetClient.TailnetStatusSnapshot? = null
            var networkChanged = true
            var warmUntil = SystemClock.elapsedRealtime() + 8_000L
            while (true) {
                if (networkChanged) warmUntil = SystemClock.elapsedRealtime() + 8_000L
                val startedAt = TraceLog.now()
                val status = tailnetClient.readStatus()
                kotlin.coroutines.coroutineContext.ensureActive()
                if (status == null) TraceLog.event("login", "poll_failed", "ms" to (TraceLog.now() - startedAt))
                else TraceLog.event("login", "status", "ms" to (TraceLog.now() - startedAt), "state" to status.nodeState, "running" to status.running,
                    "peers" to status.peers.size, "online" to status.peers.count { it.online },
                    "profiles" to status.profiles.size, "networkChange" to networkChanged)
                if (status != null) {
                    val before = _uiState.value
                    val running = status.running
                    val profiles = status.profiles.map { it.copy(connected = running && it.id == status.activeId) }
                    val active = profiles.firstOrNull { it.id == status.activeId }
                    val changedAccount = accountBinding(before.activeAccount) != accountBinding(active)
                    val owner = accountBinding(active)?.let(::displayHash)
                    val prior = if (changedAccount) before.startup.copy(earlyLanIds = emptySet()) else before.startup
                    val startup = prior.observe(status.backendState, active, owner,
                        changedAccount || !before.signedIn)
                    if (startup.phase == HomePhase.Discovering &&
                        (prior.phase != HomePhase.Discovering || changedAccount)) {
                        settleUntil = SystemClock.elapsedRealtime() + 8_000L
                        networkChanged = true
                    }
                    savePreview(startup)
                    if (running && previous?.peers != status.peers) networkChanged = true
                    if (changedAccount || before.signedIn != running) {
                        if (running) warmUntil = SystemClock.elapsedRealtime() + 8_000L
                        networkChanged = true
                        discoveryJob?.cancel()
                        capabilityJob?.cancel()
                        if (changedAccount) grantJob?.cancel()
                        // Temporary loss of Tailnet must not end healthy LAN playback.
                        if (_uiState.value.activeSession != null &&
                            (handingOff || (active != null && changedAccount))) {
                            closeStream(finish = false)
                        } else if (changedAccount) {
                            stopUnlockMonitor()
                        }
                        invalidateClipboard()
                        coverPoller.pause()
                        covers.value = emptyMap()
                    }
                    val url = status.authUrl.takeIf { it.isNotBlank() && !running }
                    val openBrowser = loginLinkDeadline != 0L && url != null
                    val timedOut = loginLinkDeadline != 0L && SystemClock.elapsedRealtime() >= loginLinkDeadline
                    if (running || openBrowser || timedOut || status.nodeState == AuroraNative.NODE_APPROVAL) {
                        loginLinkDeadline = 0L
                    }
                    _uiState.update { state ->
                        state.copy(
                            signedIn = running,
                            startup = startup,
                            accounts = profiles,
                            activeAccount = active,
                            devices = if (changedAccount) emptyList() else state.devices,
                            hostProfiles = if (changedAccount) emptyMap() else state.hostProfiles,
                            deviceUnlockPreferences = if (changedAccount) emptyMap() else state.deviceUnlockPreferences,
                            activeSession = if (changedAccount) state.activeSession?.let {
                                it.copy(hostProfile = it.hostProfile.copy(autoUnlockEnabled = false, hasSavedPassword = false),
                                    remoteLocked = false)
                            } else state.activeSession,
                            activeSheet = if (changedAccount && (state.activeSheet == SheetKind.UnlockPassword ||
                                state.activeSheet == SheetKind.DeviceMore)) null else state.activeSheet,
                            authUrlPending = url,
                            signingInTailscale = loginLinkDeadline != 0L,
                            browserLoginUrl = if (openBrowser) url else state.browserLoginUrl?.takeIf { it == url },
                            accountRefreshing = false,
                        )
                    }
                    if (running && active != null && active.id == pendingSwitch) {
                        pendingSwitch = null
                        showToast("已切换至「${active.name}」")
                    }
                    if (timedOut && !running && url == null && status.nodeState == AuroraNative.NODE_LOGIN) {
                        showToast("暂未收到登录链接，请检查网络后重试")
                    }
                    if (status.nodeState == AuroraNative.NODE_APPROVAL && previous?.nodeState != status.nodeState) {
                        showToast("此设备正在等待 Tailscale 管理员批准")
                    }
                } else {
                    if (loginLinkDeadline != 0L && SystemClock.elapsedRealtime() >= loginLinkDeadline) {
                        loginLinkDeadline = 0L
                        _uiState.update { it.copy(signingInTailscale = false) }
                        showToast("暂时无法读取组网状态，请稍后刷新")
                    }
                    _uiState.update { it.copy(accountRefreshing = false,
                        startup = it.startup.observe(null)) }
                }
                val devicesVisible = _uiState.value.currentView == MobileView.Devices
                val onlinePeers = status?.peers.orEmpty().filter { it.online }.mapTo(hashSetOf()) { it.id }
                val awaitingPeers = status != null && firstPeerList.pending(
                    accountBinding(_uiState.value.activeAccount).takeIf { status.running },
                    status.peers.isNotEmpty(), SystemClock.elapsedRealtime())
                val retryEmpty = status?.running == true && needsDiscoveryWarmup(_uiState.value.devices, onlinePeers) &&
                    SystemClock.elapsedRealtime() < warmUntil
                if ((devicesVisible || retryEmpty || networkChanged || _uiState.value.devicesRefreshing) &&
                    _uiState.value.activeSession == null && streamLaunchJob?.isActive != true &&
                    (networkChanged || discoveryJob?.isActive != true)) {
                    if (networkChanged) {
                        discoveryJob?.cancel()
                        capabilityJob?.cancel()
                    }
                    val silent = !_uiState.value.devicesRefreshing
                    val buffered = firstLan
                    firstLan = null
                    discoveryJob = viewModelScope.launch {
                        discoverDevices(status, silent, warmUntil, awaitingPeers, buffered)
                        _uiState.update { it.copy(devicesRefreshing = false) }
                    }
                }
                if (status != null) previous = status
                val state = _uiState.value
                val warming = SystemClock.elapsedRealtime() < warmUntil &&
                    (status?.nodeState == AuroraNative.NODE_STARTING || needsDiscoveryWarmup(state.devices, onlinePeers)) &&
                    state.activeSession == null && streamLaunchJob?.isActive != true &&
                    (status?.running == true || status?.nodeState == AuroraNative.NODE_STARTING)
                val waiting = status == null || status.nodeState == AuroraNative.NODE_STARTING ||
                    status.nodeState == AuroraNative.NODE_APPROVAL || loginLinkDeadline != 0L || status.authUrl.isNotEmpty()
                val wait = if (awaitingPeers && !warming && devicesVisible && state.activeSession == null &&
                    streamLaunchJob?.isActive != true) 800L
                else discoveryPollDelay(warming, waiting, onlinePeers.isNotEmpty())
                networkChanged = tailnetClient.awaitNetworkChange(wait)
            }
        }
    }

    private fun changeAccount(expectLogin: Boolean = false, operation: suspend () -> Unit) {
        if (accountAction?.isActive == true) return
        if (_uiState.value.activeSession != null) closeStream(finish = false)
        streamLaunchJob?.cancel()
        invalidateClipboard()
        coverPoller.pause()
        covers.value = emptyMap()
        pendingSwitch = null
        accountObserver?.cancel()
        discoveryJob?.cancel()
        capabilityJob?.cancel()
        loginLinkDeadline = 0L
        homePrefs.edit().remove("home").apply()
        _uiState.update { it.copy(startup = StartupDisplay(HomePhase.Checking),
            browserLoginUrl = null, authUrlPending = null, signingInTailscale = expectLogin, activeSheet = null) }
        accountAction = viewModelScope.launch {
            try {
                operation()
                if (expectLogin) loginLinkDeadline = SystemClock.elapsedRealtime() + 15_000L
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (e: Exception) {
                showToast(e.message ?: "组网操作失败，请重试")
            } finally {
                accountAction = null
                _uiState.update { it.copy(switchingAccountId = null, signingInTailscale = loginLinkDeadline != 0L) }
                observeAccount()
            }
        }
    }

    fun signInTailscale() {
        TraceLog.event("login", "start")
        changeAccount(expectLogin = true) { tailnetClient.startLogin() }
    }

    private fun clearAccountDevices() {
        _uiState.update { state ->
            state.copy(signedIn = false, activeAccount = null, portForwards = emptyList(),
                devices = state.devices.filter { it.lanAddress != null }.map { it.copy(tailscaleAddress = null, tailnetPeerId = null) },
                currentView = MobileView.Account)
        }
    }

    fun confirmLogout() {
        TraceLog.event("login", "logout")
        changeAccount {
            tailnetClient.logout()
            clearAccountDevices()
            _uiState.update { it.copy(startup = StartupDisplay(HomePhase.SignedOut)) }
            showToast("已退出 Tailscale 登录")
        }
    }

    fun switchAccount(target: AccountProfile) {
        TraceLog.event("login", "switch")
        if (_uiState.value.activeAccount?.id == target.id) return
        changeAccount {
            _uiState.update { it.copy(switchingAccountId = target.id) }
            tailnetClient.switchProfile(target.id)
            pendingSwitch = target.id
            clearAccountDevices()
        }
    }

    fun confirmAddAccount() {
        changeAccount(expectLogin = true) {
            tailnetClient.addProfile("账户 ${_uiState.value.accounts.size + 1}")
            clearAccountDevices()
        }
    }

    // =========================================================================
    // Global Minimal Preferences & Per-Host Adaptive Settings
    // =========================================================================

    fun setDefaultInputMode(mode: TouchInputMode) {
        if (mode !in TouchInputMode.defaultModes) return
        prefs.edit().putString("default_input_mode", mode.label).apply()
        _uiState.update { it.copy(defaultInputMode = mode) }
    }

    fun setDefaultVideo(video: VideoDefaults) {
        val old = _uiState.value.defaultVideo
        prefs.edit().apply {
            if (video.hdr != old.hdr) putBoolean("default_hdr", video.hdr)
        }.apply()
        _uiState.update { state ->
            val next = state.copy(defaultVideo = video)
            next.copy(hostProfiles = state.hostProfiles.mapValues { loadHostProfile(it.key, next) })
        }
    }

    fun setLowLatencyHwDecode(enabled: Boolean) {
        prefs.edit().putBoolean("low_latency_hw_decode", enabled).apply()
        _uiState.update { it.copy(lowLatencyHwDecode = enabled) }
    }

    fun checkUpdates() = updates.check()

    fun updateHostVideoConfig(
        source: ActiveStreamSession,
        screenWidth: Int,
        screenHeight: Int,
        resolutionMode: HostResolutionMode? = null,
        fps: Int? = null,
        chroma: Int? = null,
        hdr: Boolean? = null,
    ) {
        val active = _uiState.value.activeSession ?: return
        if (source.streamEpoch != active.streamEpoch || source.activeDisplayId != active.activeDisplayId) return
        if (fps != null && fps == active.selectedFps) return
        val q = active.choices
        enqueueQuality(active, when {
            resolutionMode != null && active.canResize -> q.copy(resolution = resolutionMode,
                screenWidth = screenWidth, screenHeight = screenHeight)
            fps != null && active.canSetFps && fps in StreamPreferences.fpsOptions -> q.copy(fps = fps)
            chroma != null && active.canConfigureChroma && chroma in StreamPreferences.chromaOptions -> q.copy(chroma = chroma, hdrLast = false)
            hdr != null && active.canConfigureHdr -> q.copy(hdr = hdr, hdrLast = true)
            else -> return
        })
    }

    fun setAdaptiveBitrate(epoch: Long, enabled: Boolean) {
        val active = _uiState.value.activeSession ?: return
        if (epoch == active.streamEpoch && bitrateSession != null)
            enqueueQuality(active, active.choices.copy(adaptive = enabled))
    }

    fun updateHostBitrateKbps(epoch: Long, kbps: Int) {
        val active = _uiState.value.activeSession ?: return
        if (epoch == active.streamEpoch && bitrateSession != null && kbps in StreamPreferences.bitrateSteps)
            enqueueQuality(active, active.choices.copy(bitrate = kbps))
    }

    private fun enqueueQuality(active: ActiveStreamSession, choices: QualityChoices) {
        if (handingOff || active.watchOnly || active.streamEpoch != streamEpoch || !streamEngine.sessionRunning ||
            active.connectionError != null) return
        settingsRevision++
        _uiState.update { it.copy(activeSession = active.copy(choices = active.coalesce(choices))) }
        drainQuality()
    }

    // Finish publishing the receipt and persisting its confirmed profile before starting another job.
    private fun resumeQuality(epoch: Long) {
        if (_uiState.value.activeSession?.choices?.empty != false) return
        viewModelScope.launch {
            kotlinx.coroutines.yield()
            if (epoch == streamEpoch) drainQuality()
        }
    }

    private fun drainQuality() {
        while (!handingOff && streamEngine.sessionRunning) {
            val active = _uiState.value.activeSession ?: return
            val q = active.choices
            if (active.streamEpoch != streamEpoch || active.watchOnly || active.connectionError != null ||
                active.switchingDisplay || active.pendingFps != null || active.changingAdaptive ||
                active.pendingBitrateKbps != null || q.empty) return
            val remaining = when {
                q.resolution != null -> q.copy(resolution = null)
                q.fps != null -> q.copy(fps = null)
                q.chroma != null || q.hdr != null -> q.copy(chroma = null, hdr = null)
                q.bitrate != null -> q.copy(bitrate = null)
                else -> q.copy(adaptive = null)
            }
            val source = active.copy(choices = remaining)
            _uiState.update { it.copy(activeSession = source) }
            // Controllers validate again against the latest inventory. A no-op takes no slot.
            when {
                q.resolution != null -> displaySession?.resize(source, q.resolution, q.screenWidth, q.screenHeight)
                q.fps != null -> displaySession?.request(source, "cadence", fps = q.fps)
                q.chroma != null || q.hdr != null -> displaySession?.quality(source, q.hdr, q.chroma, q.hdrLast)
                q.bitrate != null -> sendBitrate(source, q.bitrate)
                q.adaptive != null -> sendAdaptive(source, q.adaptive)
            }
        }
    }

    private fun sendAdaptive(session: ActiveStreamSession, enabled: Boolean) {
        val controller = bitrateSession ?: return
        if (session.hostProfile.adaptiveBitrate == enabled) return
        _uiState.update { it.copy(activeSession = session.copy(changingAdaptive = true)) }
        controller.changeAdaptive(enabled) { active, success ->
            if (success) saveHostProfile(active.hostProfile.copy(adaptiveBitrate = enabled))
            else if (active.choices.adaptive == null) showToast("未能恢复手动码率，已保留自适应码率")
            _uiState.update { state ->
                state.copy(activeSession = state.activeSession?.copy(changingAdaptive = false))
            }
            resumeQuality(active.streamEpoch)
        }
    }

    private fun sendBitrate(sess: ActiveStreamSession, kbps: Int) {
        val controller = bitrateSession ?: return
        val target = AuroraNative.ratePreview(sess.metrics.bitrateKbps, 0, kbps)
        if (target == 0) return
        _uiState.update { it.copy(activeSession = it.activeSession?.copy(pendingBitrateKbps = target)) }
        controller.adjust(target) { current, applied ->
            if (applied != null) saveHostProfile(current.hostProfile.copy(bitrateOverrideKbps = applied))
            _uiState.update { it.copy(activeSession = it.activeSession?.copy(pendingBitrateKbps = null)) }
            resumeQuality(current.streamEpoch)
            if (applied == null) {
                if (current.choices.bitrate == null) showToast("码率调整失败，已恢复原设置")
                return@adjust
            }
            _uiState.update { st ->
                val s = st.activeSession ?: return@update st
                st.copy(activeSession = s.copy(metrics = s.metrics.copy(bitrateKbps = applied)))
            }
        }
    }

    fun updateHostInputMode(mode: TouchInputMode) {
        settingsRevision++
        releaseAllVkWheelKeys()
        val sess = _uiState.value.activeSession ?: return
        val native = streamEngine.pointer.ready.value?.let { it.epoch == sess.streamEpoch && it.nativeAvailable } == true
        if (sess.watchOnly || mode !in TouchInputMode.sessionModes(sess.nativeTouchEnabled(native))) return
        streamEngine.pointer.cancel()
        val updated = sess.hostProfile.copy(inputMode = mode)
        saveHostProfile(updated)
        showToast("已切换为「${mode.label}」")
    }

    fun updateHostPhoneAudio(enabled: Boolean) {
        settingsRevision++
        val sess = _uiState.value.activeSession ?: return
        streamEngine.setAudioMuted(!enabled)
        saveHostProfile(sess.hostProfile.copy(playAudioOnPhone = enabled))
    }

    // =========================================================================
    // Real Moonlight + Bundled Sunshine Stream Lifecycle
    // =========================================================================

    private data class LaunchRoute(
        val endpoint: PlaybackEndpoint, val authorization: LaunchAuthorization,
        val tls: LaunchTls, val publicCandidates: List<String>,
    )

    private suspend fun probeLaunchRoute(device: AuroraDevice, account: String?): LaunchRoute? {
        val mesh = device.tailscaleAddress?.takeIf { it.isNotBlank() }
        val lan = device.lanAddress?.takeIf { it.isNotBlank() && !(mesh != null && tailnetClient.cellularOnly) }
        if (lan == null && mesh == null) return null
        val uuid = device.serverUuid?.takeIf { it.isNotBlank() }
        val stored = savedCertFor(uuid, null)
        val pin = device.certSha256Hex ?: stored ?: savedCertFor(null, mesh) ?: savedCertFor(null, lan)
        if (stored != null && !stored.equals(pin, true)) return null
        val peer = GrantPeer.from(device, account)
        if (pin == null && peer == null) return null
        val identity = withContext(Dispatchers.IO) {
            if (pin == null) identityStore.loadOrCreate() else identityStore.loadExisting()
        } ?: return null
        fun current() = accountBinding(_uiState.value.activeAccount) == account &&
            identityStore.loadExisting() === identity && savedCertFor(uuid, null) == stored
        fun granting() = current() && _uiState.value.signedIn
        var public = listOfNotNull(device.publicIpv6).filter { uuid != null && device.certSha256Hex != null }
        var tls: LaunchTls? = null
        var relay: AuroraTailnetClient.StreamRelayLease? = null
        var selected: PlaybackEndpoint? = null
        var handedOff = false
        try {
            connectionStage(ConnectionPhase.Verify)
            val auth = authorizeLaunch(pin, uuid, ::current, { savedCertFor(it, null) }, exchange = {
                if (peer == null || !granting() || peer.unavailable(tailnetClient.readStatus()) != null ||
                    !granting()) return@authorizeLaunch null
                exchangeGrant(tailnetClient, protocolClient, random, peer, identity, pin, ::granting)
                    ?.also { public = it.publicIpv6Candidates }
            }, probe = { leaf ->
                val client = tls ?: LaunchTls(identity, leaf).also { tls = it }
                val candidates = mutableListOf<PlaybackEndpoint>()
                if (lan != null) candidates += PlaybackEndpoint(PlaybackRoute(1, lan), lan, device.httpsPort)
                val direct = withContext(Dispatchers.IO) {
                    public.distinct().take(4).firstOrNull { AuroraNative.isPublicIpv6(it) && RoutePolicy.hasIpv6Route(it) }
                }
                if (direct != null) candidates += PlaybackEndpoint(PlaybackRoute(3, direct), direct, device.httpsPort)
                if (mesh != null) candidates += PlaybackEndpoint(PlaybackRoute(2, mesh), "127.0.0.1", 0)
                val answer = raceLaunchRoutes(candidates.sortedByDescending { it.route == selected?.route }) { candidate ->
                    val tunnel = candidate.route.kind == 2
                    if (tunnel && relay == null) {
                        withContext(kotlinx.coroutines.NonCancellable) {
                            relay = tailnetClient.openStreamRelay(candidate.route.address)
                        }
                        kotlin.coroutines.coroutineContext.ensureActive()
                        if (relay == null) return@raceLaunchRoutes LaunchProbe.Unreachable
                    }
                    val http = if (tunnel) requireNotNull(relay).localBasePort else device.httpPort
                    val port = if (tunnel) http - 5 else candidate.port
                    var denied = false
                    val info = protocolClient.probePairedServerInfo(candidate.host, port, leaf, http,
                        timeoutMs = if (!tunnel && candidates.size > 1) 1300 else 2500,
                        boundIdentity = identity, launchTls = client, onUnauthorized = { denied = true })
                    TraceLog.event("route", "probe", "kind" to candidate.route.kind, "ok" to (info != null),
                        "mismatch" to client.mismatch, "denied" to denied)
                    when {
                        client.mismatch -> LaunchProbe.Mismatch
                        denied -> LaunchProbe.Unauthorized
                        info == null -> LaunchProbe.Unreachable
                        else -> LaunchProbe.Received(info.copy(httpPort = http, httpsPort = port))
                    }
                }
                selected = answer?.first
                if (client.mismatch) LaunchProbe.Mismatch else answer?.second ?: LaunchProbe.Unreachable
            }) ?: return null
            val winner = selected ?: return null
            val endpoint = if (winner.route.kind == 2) winner.copy(port = auth.info.httpsPort,
                lease = requireNotNull(relay).leaseId) else winner
            if (auth.grant != null) {
                if (peer == null || peer.unavailable(tailnetClient.readStatus()) != null || !granting()) return null
                val existing = savedCertFor(auth.info.uniqueId, null)
                if (existing != null && !existing.equals(auth.pin, true)) return null
                persistPairedCert(auth.info.uniqueId, endpoint.route.address, auth.pin)
                prefs.edit().putString("paired_cert_ip_${peer.address}", auth.pin).apply()
                val marker = peer.marker(auth.info.uniqueId, auth.pin, identity.certificateSha256)
                prefs.edit().putBoolean(marker, true).apply()
                grantRenewal = marker to GrantRenewal().apply { record(auth.grant, SystemClock.elapsedRealtime()) }
            }
            activeRelayLease = endpoint.lease
            handedOff = true
            return LaunchRoute(endpoint, auth, requireNotNull(tls), public)
        } finally {
            if (!handedOff) tls?.close()
            if (!handedOff || selected?.route?.kind != 2) relay?.let {
                withContext(kotlinx.coroutines.NonCancellable) { tailnetClient.closeStreamLease(it.leaseId) }
            }
        }
    }

    fun enterStream(
        device: AuroraDevice,
        watchOnly: Boolean = false,
        appEntry: SunshineAppEntry? = null,
        screenLandscapeW: Int = 2400,
        screenLandscapeH: Int = 1080,
    ) {
        if (_uiState.value.connectingDesktop != null) return
        TraceLog.beginAttempt()
        TraceLog.event("connect", "tap", "online" to device.online, "canStream" to device.canStream,
            "lan" to (device.lanAddress != null), "mesh" to (device.tailscaleAddress != null),
            "peerBound" to (device.tailnetPeerId != null), "watch" to watchOnly, "handoff" to handingOff)
        if (!device.online) {
            showToast("电脑当前不在线")
            return
        }
        if (handingOff) return
        cancelRoutes()
        grantRenewal = null
        streamLaunchJob?.cancel()
        activeRelayLease?.let { tailnetClient.releaseViewModelLeases(null, it) }
        activeRelayLease = null

        _uiState.update { it.copy(activeSheet = null, toastMessage = null,
            connectingDesktop = ConnectingDesktop(device.name)) }
        discoveryJob?.cancel()
        capabilityJob?.cancel()
        streamLaunchJob = viewModelScope.launch {
            val account = accountBinding(_uiState.value.activeAccount)
            val routeStarted = TraceLog.now()
            val route = try {
                probeLaunchRoute(device, account)
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                TraceLog.fault("connect", "authorization", error)
                null
            }
            if (route == null) {
                TraceLog.event("connect", "no_route")
                showToast("无法验证「${device.name}」的串流服务，请检查网络和设备授权")
                return@launch
            }
            val targetHost = route.endpoint.host
            val relayBasePort = route.endpoint.relayPort
            val effectiveProbed = route.authorization.info
            val certHex = route.authorization.pin
            val resolvedUuid = effectiveProbed.uniqueId
            rememberPairedHost(device, account, route)
            val publicCandidates = route.publicCandidates
            TraceLog.event("route", "selected", "ms" to (TraceLog.now() - routeStarted),
                "kind" to route.endpoint.route.kind, "relay" to (relayBasePort > 0))
            if (route.endpoint.route.kind == 1 && !effectiveProbed.macAddress.isNullOrBlank() && device.lanAddress != null) {
                prefs.edit().putString("host_mac_${device.lanAddress}", effectiveProbed.macAddress).apply()
            }
            val pairedDevice = if (device.certSha256Hex.equals(certHex, ignoreCase = true)) device
                else device.withCapabilities(null)
            val updatedDevice = pairedDevice.copy(
                publicIpv6 = publicCandidates.firstOrNull(),
                name = effectiveProbed.hostname.ifBlank { device.name },
                hostUuid = resolvedUuid,
                httpPort = if (relayBasePort > 0) device.httpPort else effectiveProbed.httpPort,
                httpsPort = if (relayBasePort > 0) device.httpsPort else effectiveProbed.httpsPort,
                macAddress = effectiveProbed.macAddress ?: device.macAddress,
                certSha256Hex = certHex,
                serverCodecModeSupport = effectiveProbed.serverCodecModeSupport,
                rttMs = effectiveProbed.rttMs,
            )
            connectionStage(ConnectionPhase.Launch)
            try {
                startPairedStreamSession(
                    launchTls = route.tls, routeKind = route.endpoint.label,
                    device = updatedDevice,
                    targetHost = targetHost,
                    httpsPort = effectiveProbed.httpsPort,
                    relayBasePort = relayBasePort,
                    probed = effectiveProbed,
                    publicCandidates = publicCandidates,
                    certHex = certHex,
                    watchOnly = watchOnly,
                    requestedApp = appEntry,
                    screenLandscapeW = screenLandscapeW,
                    screenLandscapeH = screenLandscapeH,
                )
            } finally {
                route.tls.close()
            }
        }
        val pending = streamLaunchJob
        pending?.invokeOnCompletion { cause ->
            TraceLog.event("connect", "preparation_end", "cancelled" to (cause is CancellationException),
                "session" to (_uiState.value.activeSession != null))
            if (streamLaunchJob === pending) {
                _uiState.update {
                    it.copy(connectingDesktop = it.connectingDesktop?.afterPreparation(
                        cause == null && it.activeSession != null), devicesRefreshing = false)
                }
                if (_uiState.value.activeSession == null) {
                    activeRelayLease?.let { lease -> tailnetClient.releaseViewModelLeases(null, lease) }
                    activeRelayLease = null
                }
            }
        }
    }

    private fun connectionStage(phase: ConnectionPhase) {
        _uiState.update { it.copy(connectingDesktop = it.connectingDesktop?.copy(phase = phase)) }
    }

    private suspend fun startPairedStreamSession(
        device: AuroraDevice,
        targetHost: String,
        httpsPort: Int,
        relayBasePort: Int,
        probed: AuroraProtocolClient.ServerInfoSnapshot,
        certHex: String,
        watchOnly: Boolean,
        requestedApp: SunshineAppEntry?,
        screenLandscapeW: Int,
        screenLandscapeH: Int,
        continuing: SafetySession? = null,
        launchTls: LaunchTls? = null,
        publicCandidates: List<String> = listOfNotNull(device.publicIpv6),
        routeKind: RouteKindLabel = if (relayBasePort > 0) RouteKindLabel.TailnetRelay else RouteKindLabel.LanDirect,
    ) {
        AuroraNative.touchpadReset(1.35f)
        releaseAllVkWheelKeys()

        // The session inventory is available only after playback starts.
        val liveDisplays = listOf(
            RemoteDisplay(
                id = "primary",
                name = "主显示器",
                width = probed.displayWidth,
                height = probed.displayHeight,
                refreshRate = 60.0,
                selectable = false,
            )
        )

        val targetApp = probed.launchApp(requestedApp)
        TraceLog.event("connect", "desktop", "appId" to targetApp.id, "port" to httpsPort, "relay" to (relayBasePort > 0))

        // Use the paired serverinfo UUID, never an address or the public discovery response.
        val identity = identityStore.loadExisting() ?: run {
            showToast("配对身份不可用，请重新连接")
            return
        }
        val owner = SafetyOwner(
            _uiState.value.activeAccount?.id.orEmpty(), probed.uniqueId, certHex.lowercase(),
            identity.certificateSha256.joinToString("") { "%02x".format(it) },
        )
        val eligible = !watchOnly && probed.paired && owner.uuid.isNotBlank() &&
            AuroraProtocolClient.isCertificatePin(certHex)
        if (continuing != null && (!eligible || owner != continuing.owner || targetApp.id != requestedApp?.id)) {
            showToast("会话身份已变化，无法沿用原来的安全设置")
            return
        }
        val safety = if (eligible) continuing ?: SafetySession(owner, random) else null
        val enrichedDevice = device.copy(
            serverUuid = probed.uniqueId,
            lanAddress = device.lanAddress.takeIf { relayBasePort == 0 },
            serverCodecModeSupport = probed.serverCodecModeSupport,
            displays = liveDisplays,
            supportsPower = if (device.agentAvailable) device.supportsPower else probed.supportsPower,
            supportsPrivacy = probed.supportsSessionPrivacy,
            supportsCustomScreensaver = probed.supportsSessionPrivacy,
        )
        val profileKey = hostProfileKey(enrichedDevice)
        val hostProfile = withUnlockProfile(loadHostProfile(profileKey), enrichedDevice)
        val wallpaper = library.selection(profileKey, _uiState.value.pictures)

        cancelRoutes()
        displaySession?.close()
        displaySession = null
        revokePrivacy()
        pathJob?.cancel()
        stopClipboard()
        stopUnlockMonitor()
        if (continuing == null) autoUnlockAttempted = false
        clipboardFocused = false
        val epoch = ++streamEpoch
        safetyController?.retire()
        if (continuing == null) safetyController = null
        closeBitrateSession()
        val primaryDisplay = liveDisplays.first()
        val (streamW, streamH) = hostProfile.resolutionMode.resolveDimensions(
            hostWidth = primaryDisplay.width,
            hostHeight = primaryDisplay.height,
            screenLandscapeW = screenLandscapeW,
            screenLandscapeH = screenLandscapeH,
        )

        val decoders = withContext(Dispatchers.IO) {
            streamEngine.decoderFormats(streamW, streamH, hostProfile.fps)
        }
        val selected = decoders.launch(probed.serverCodecModeSupport, hostProfile.hdrEnabled,
            if (hostProfile.yuv444Enabled) 444 else 420, prefs.getBoolean("hp_${hostProfile.hostKey}_hdr_last", true))
        if (selected == null) {
            showToast("当前分辨率和帧率没有可用的解码格式")
            return
        }
        val video = selected.plan
        streamEngine.prepareVideo(video)
        val effectiveHdr = video.hdr
        val effectiveYuv444 = video.yuv444
        val chosenCodecBadge = selected.label
        streamEngine.setAudioMuted(!hostProfile.playAudioOnPhone)

        clipboardKey = accountBinding(_uiState.value.activeAccount)?.takeIf { eligible }?.let {
            clipboardPreference(it, owner.uuid, certHex)
        }
        val initialSession = ActiveStreamSession(
            clipboardPaired = clipboardKey != null,
            clipboardEnabled = clipboardKey?.let { prefs.getBoolean(it, false) } == true,
            streamEpoch = epoch,
            privacyDisplayOff = probed.privacyDisplayOff,
            device = enrichedDevice,
            safetySessionId = safety?.id,
            safety = SessionSafetyState(unsupported = safety == null, gainUnsupported = safety == null),
            hostProfile = hostProfile,
            controlHost = targetHost,
            controlPort = httpsPort,
            activeApp = targetApp,
            watchOnly = watchOnly,
            activeDisplay = primaryDisplay,
            sessionDisplays = liveDisplays,
            metrics = StreamMetrics(
                width = streamW,
                height = streamH,
                fps = hostProfile.fps,
                bitrateKbps = hostProfile.bitrateKbps,
                codecLabel = chosenCodecBadge,
                chromaLabel = if (effectiveYuv444) "4:4:4" else "4:2:0",
                hdrActive = effectiveHdr,
                rttMs = probed.rttMs,
                routeKind = routeKind,
            ),
            cursor = CursorState(normalizedX = 0.5f, normalizedY = 0.5f, visible = !watchOnly),
        )

        _uiState.update { st ->
            st.copy(
                devices = st.devices.map { if (it.id == enrichedDevice.id) enrichedDevice else it },
                hostProfiles = st.hostProfiles + (profileKey to hostProfile),
                deviceUnlockPreferences = st.deviceUnlockPreferences +
                    (enrichedDevice.id to unlockPreferences(enrichedDevice, st.activeAccount)),
                selectedDeviceId = enrichedDevice.id,
                savedWallpaper = wallpaper,
                wallpaperApplied = null,
                draftWallpaper = wallpaper.previewChoice,
                savingWallpaper = false,
                activeSession = initialSession,
                currentView = MobileView.Stream,
                activeSheet = null,
            )
        }

        // Pairing can supply a new authenticated target while discovery is stopped.
        coverPoller.refresh(firstImageFor = enrichedDevice.id)

        // Do not delay playback while the authenticated companion advertises its tools.
        refreshPairedCapabilities(enrichedDevice, probed.supportsPower)

        TraceLog.event("connect", "launch", "width" to streamW, "height" to streamH, "fps" to hostProfile.fps,
            "kbps" to hostProfile.bitrateKbps, "hdr" to effectiveHdr, "route" to routeKind)
        val launch = protocolClient.launchOrResumeApp(
            launchTls = launchTls,
            rtspBatchAdvertised = probed.rtspBatch,
            host = targetHost,
            httpsPort = httpsPort,
            expectedCertSha256Hex = certHex,
            appId = targetApp.id,
            width = streamW,
            height = streamH,
            fps = hostProfile.fps,
            hdrEnabled = effectiveHdr,
            yuv444Enabled = effectiveYuv444,
            muteHostSpeakers = hostProfile.muteHostSpeakers,
            resume = probed.currentGame != 0 && probed.currentGame == targetApp.id,
            safetySessionId = safety?.id,
        )
        if (epoch != streamEpoch) return
        if (launch == null) {
            TraceLog.event("connect", "launch_failed")
            failStream(epoch, "未能启动远程桌面，请检查被控端状态")
            return
        }

        connectionStage(ConnectionPhase.Receive)
        // The capability is a hint. Only the validated session URL negotiates batching.
        TraceLog.event("connect", "rtsp", "batchAdvertised" to probed.rtspBatch,
            "batchConfirmed" to launch.sessionUrl0.endsWith("?auroraBatch=1"))
        streamEngine.startRealMoonlightConnection(
            platform = enrichedDevice.platform,
            address = targetHost,
            rtspUrl = launch.sessionUrl0,
            appVersion = probed.appVersion,
            serverCodecSupport = probed.serverCodecModeSupport,
            relayBasePort = relayBasePort,
            width = streamW,
            height = streamH,
            fps = hostProfile.fps,
            bitrateKbps = hostProfile.bitrateKbps,
            video = video,
            surround51 = false,
            watchOnly = watchOnly,
            riAesKey16 = launch.riKey16,
            riAesIv16 = launch.riIv16,
            mediaPath = launch.mediaPath,
            remoteStream = routeKind != RouteKindLabel.LanDirect,
            onFirstRendered = {
                _uiState.update { state ->
                    if (state.activeSession?.streamEpoch == epoch) state.copy(connectingDesktop = null)
                    else state
                }
            },
        )
        bindStreamControls(initialSession, identity, owner, launch, safety, continuing != null)
        if (probed.paired) monitorPlayback(initialSession, identity, owner, video, device.lanAddress, publicCandidates)
        // Some peers have no eligible route monitor. Native startup can fail asynchronously.
        if (routeJob == null) routeJob = viewModelScope.launch {
            while (epoch == streamEpoch && streamEngine.sessionRunning) delay(250)
            failStream(epoch, "串流连接已断开")
        }
    }

    private fun bindStreamControls(
        session: ActiveStreamSession,
        identity: AuroraIdentityStore.ClientIdentity,
        owner: SafetyOwner,
        launch: AuroraProtocolClient.StreamLaunchResult,
        safety: SafetySession?,
        continuing: Boolean,
    ) {
        val epoch = session.streamEpoch
        streamEngine.pointer.bind(epoch.takeUnless { session.watchOnly })
        streamEngine.gamepad.bind(epoch.takeUnless { session.watchOnly })
        val targetHost = session.controlHost
        val httpsPort = session.controlPort
        val certHex = owner.pin
        val enrichedDevice = session.device
        fun currentStream(): ActiveStreamSession? {
            val state = _uiState.value
            return state.activeSession?.takeIf {
                streamEngine.sessionRunning && epoch == streamEpoch && it.streamEpoch == epoch &&
                    state.activeAccount?.id.orEmpty() == owner.account &&
                    it.device.id == enrichedDevice.id && it.device.certSha256Hex.equals(certHex, true) &&
                    it.controlHost == targetHost && it.controlPort == httpsPort
            }
        }
        fun canSendInput() = currentStream()?.let {
            !it.watchOnly && !it.remoteLocked && !it.unlockBusy && it.connectionError == null
        } == true
        desktopKeyboard = if (session.watchOnly) null else DesktopKeyboard(epoch,
            send = { vk, down, mask ->
                if (canSendInput()) streamEngine.queueDesktopKey(vk, down, mask) else -2
            },
            sendText = { text -> if (canSendInput()) streamEngine.queueDesktopText(text) else -2 },
            failure = { stage, error -> TraceLog.event("keyboard", stage, "error" to error) },
        )
        renewStreamGrant(session, identity, owner, ::currentStream)
        if (session.metrics.routeKind == RouteKindLabel.TailnetRelay) activeRelayLease?.let { lease ->
            pathJob = viewModelScope.launch {
                var previousPath: String? = null
                var changedAt = SystemClock.elapsedRealtime()
                sampleStreamPath(lease, current = { activeRelayLease == lease && currentStream() != null },
                    query = tailnetClient::streamPath, clock = SystemClock::elapsedRealtime,
                    observe = { raw, start, now ->
                        AuroraNative.pathLabel(raw, start, now)
                        val path = when (raw) {
                            "direct", "derp", "peer-relay" -> raw
                            else -> "unknown"
                        }
                        if (path != previousPath) {
                            TraceLog.event("path", "media", "kind" to path,
                                "previous" to previousPath,
                                "previousMs" to previousPath?.let { now - changedAt },
                                "probeMs" to (now - start))
                            previousPath = path
                            changedAt = now
                        }
                    })
            }
        }
        if (safety != null) {
            bitrateSession = BitrateSession(
                viewModelScope, ::currentStream,
                post = { query -> protocolClient.postBitrate(identity, targetHost, httpsPort, certHex, query) },
            ).also { it.start() }
        }
        val displays = DisplayTransport(identity, targetHost, httpsPort, certHex)
        displaySession = DisplaySession(
            epoch, viewModelScope,
            current = ::currentStream,
            post = displays::post,
            publish = { next ->
                val previous = currentStream()
                if (previous != null) {
                    _uiState.update { state ->
                        if (state.activeSession?.streamEpoch == epoch) state.copy(activeSession = next) else state
                    }
                    if (previous.pendingChroma != next.pendingChroma)
                        bitrateSession?.chromaChanging(next.pendingChroma != null)
                }
            },
            confirm = { fps ->
                streamEngine.confirmCadence(fps)
                _uiState.value.activeSession?.let { saveHostProfile(it.hostProfile.copy(fps = fps)) }
            },
            present = streamEngine::armDisplaySwitchBarrier,
            localFormats = streamEngine::decoderFormats,
            prepareFormat = streamEngine::prepareFormat,
            formatFailed = streamEngine::formatFailed,
            rendered = { streamEngine.hasRenderedFrame },
            hasPresentedFormat = streamEngine::hasPresentedFormat,
            saveFormat = { format, hdrLast ->
                currentStream()?.let {
                    val profile = it.hostProfile.copy(hdrEnabled = format.hdr, yuv444Enabled = format.chroma == 444)
                    prefs.edit().putBoolean("hp_${profile.hostKey}_hdr", format.hdr)
                        .putBoolean("hp_${profile.hostKey}_hdr_last", hdrLast).apply()
                    saveHostProfile(profile, format.chroma)
                }
            },
            prepareResize = streamEngine::prepareResize,
            armResize = streamEngine::armResize,
            finishResize = streamEngine::finishResize,
            initialChroma = if (continuing) null else prefs.savedChroma(session.hostProfile.hostKey),
            initialHdrLast = prefs.getBoolean("hp_${session.hostProfile.hostKey}_hdr_last", true),
            supports444 = streamEngine::supports444,
            saveChroma = { value ->
                currentStream()?.let { saveHostProfile(it.hostProfile.copy(yuv444Enabled = value == 444), value) }
            },
            saveResolution = { mode ->
                currentStream()?.let { saveHostProfile(it.hostProfile.copy(resolutionMode = mode)) }
            },
            notice = { showToast(it) },
            onIdle = { resumeQuality(epoch) },
        ).also { it.start() }
        requestPrivacy(PrivacySession.STATUS)
        if (safety != null && launch.safetySessionId == safety.id) {
            val channel = SessionSafetyTransport(identity, targetHost, httpsPort, certHex)
            val prefix = owner.preferencePrefix
            fun current(): Boolean = epoch == streamEpoch &&
                _uiState.value.activeSession?.safetySessionId == safety.id &&
                _uiState.value.activeAccount?.id.orEmpty() == owner.account
            val controller = SessionSafetyController(
                session = safety,
                postSas = { id, live ->
                    channel.requestSas(id) {
                        live() && currentStream() != null && identityStore.loadExisting() === identity
                    }
                },
                scope = viewModelScope,
                post = { query ->
                    if (!current() && query != "session=${safety.id}&action=finish") {
                        throw CancellationException("Safety transport replaced")
                    }
                    channel.post(query)
                },
                publish = { next ->
                    if (current()) {
                        val previous = _uiState.value.activeSession?.safety
                        if (previous?.message != next.message) next.message?.let { showToast(it) }
                        if (previous?.gainMessage != next.gainMessage) next.gainMessage?.let { showToast(it) }
                    }
                    if (current()) _uiState.update { state ->
                        val active = state.activeSession ?: return@update state
                        if (active.safetySessionId == safety.id) state.copy(activeSession = active.copy(safety = next))
                        else state
                    }
                },
                saved = { option ->
                    if (prefix != null && !continuing && current())
                        prefs.getInt(prefix + option.wire, -1).takeIf { it >= 0 }
                    else null
                },
                persist = { option, value ->
                    if (current() && prefix != null) prefs.edit().putInt(prefix + option.wire, value).apply()
                },
            )
            safetyController = controller
            controller.start()
        } else {
            _uiState.update { state ->
                val active = state.activeSession ?: return@update state
                state.copy(activeSession = active.copy(safetySessionId = null,
                    safety = SessionSafetyState(unsupported = true, gainUnsupported = true)))
            }
        }
        startUnlockMonitor(session, owner)
    }

    private fun stopUnlockMonitor() {
        unlockController?.close()
        unlockController = null
        unlockMonitor?.cancel()
        unlockMonitor = null
        unlockNoticeJob?.cancel()
        unlockNoticeJob = null
        _uiState.update { it.copy(activeSession = it.activeSession?.copy(
            unlockReady = false, unlockBusy = false, unlockNotice = null)) }
    }

    private fun startUnlockMonitor(session: ActiveStreamSession, owner: SafetyOwner) {
        stopUnlockMonitor()
        if (session.watchOnly || owner.uuid.isBlank() || !AuroraProtocolClient.isCertificatePin(owner.pin)) return
        val key = unlockKey(session.device)
        fun active(): ActiveStreamSession? {
            val state = _uiState.value
            return state.activeSession?.takeIf {
                !handingOff && streamEngine.sessionRunning && streamEpoch == session.streamEpoch &&
                    it.streamEpoch == session.streamEpoch && !it.watchOnly &&
                    it.device.certSha256Hex.equals(owner.pin, true) &&
                    it.controlHost == session.controlHost && it.controlPort == session.controlPort &&
                    unlockKey(it.device, state.activeAccount) == key
            }
        }
        fun publish(transform: (ActiveStreamSession) -> ActiveStreamSession) {
            val current = active() ?: return
            _uiState.update { it.copy(activeSession = transform(current)) }
        }
        fun snapshot(sample: AuroraAgentClient.LockStateSnapshot) {
            when (sample.reportedLockState) {
                AuroraAgentClient.LockState.Locked -> publish { it.copy(remoteLocked = true) }
                AuroraAgentClient.LockState.Unlocked -> publish { it.copy(remoteLocked = false) }
                AuroraAgentClient.LockState.Unknown -> publish { it.copy(remoteLocked = false) }
            }
        }
        unlockMonitor = viewModelScope.launch {
            suspend fun monitor(endpoint: AuroraAgentClient.Endpoint) {
                if (active() == null) return
                val controller = AuroraUnlockController(
                    scope = viewModelScope, store = unlockSecrets, key = key,
                    remoteIsWindows = session.device.platform.startsWith("win", ignoreCase = true),
                    current = { active() != null && streamEngine.hasRenderedFrame && unlockSecrets.hasSavedPassword(key) },
                    query = { agentClient.queryLockStateSnapshot(endpoint) },
                    sendKey = streamEngine::sendKey, sendUtf8Text = streamEngine::sendUtf8Text,
                    onSnapshot = ::snapshot,
                    onState = { busy, status ->
                        val message = AuroraUnlockController.message(status)
                        unlockNoticeJob?.cancel()
                        publish { it.copy(unlockBusy = busy, unlockNotice = message,
                            remoteLocked = if (status == AuroraNative.Unlock.Status.UNLOCKED) false else it.remoteLocked,
                            unlockRetryNeeded = autoUnlockAttempted || (!busy && status != AuroraNative.Unlock.Status.NONE)) }
                        if (message != null && active() != null) {
                            showToast(message, 3000L)
                            unlockNoticeJob = viewModelScope.launch {
                                delay(3000L)
                                publish { it.copy(unlockNotice = null) }
                            }
                        }
                    },
                )
                unlockController = controller
                try {
                    while (active() != null) {
                        val videoReady = streamEngine.hasRenderedFrame
                        publish { it.copy(unlockReady = videoReady) }
                        if (!videoReady) {
                            if (controller.isBusy) controller.playbackLost()
                            delay(100)
                            continue
                        }
                        val profile = active()?.hostProfile ?: break
                        if (!autoUnlockAttempted && profile.autoUnlockEnabled && profile.hasSavedPassword) {
                            if (controller.triggerAutoUnlock()) {
                                autoUnlockAttempted = true
                                publish { it.copy(unlockRetryNeeded = true) }
                            }
                        }
                        if (!controller.isBusy && profile.hasSavedPassword) {
                            val sample = agentClient.queryLockStateSnapshot(endpoint)
                            if (active() != null && !controller.isBusy) snapshot(sample)
                            delay(1200)
                        } else {
                            delay(if (controller.isBusy) 100 else 1200)
                        }
                    }
                } finally {
                    if (unlockController === controller) {
                        controller.close()
                        unlockController = null
                        // The stream may have failed or been torn down during an RPC.
                        _uiState.update { state ->
                            if (state.activeSession?.streamEpoch == session.streamEpoch)
                                state.copy(activeSession = state.activeSession.copy(unlockReady = false, unlockBusy = false))
                            else state
                        }
                    }
                }
            }
            while (active() != null && !streamEngine.hasRenderedFrame) delay(100)
            while (active() != null) {
                try {
                    if (session.metrics.routeKind == RouteKindLabel.TailnetRelay ||
                        (session.metrics.routeKind == RouteKindLabel.PublicIpv6 && session.device.tailscaleAddress != null)) {
                        withAgentEndpoint(session.device.copy(lanAddress = null)) { monitor(it) }
                    } else {
                        monitor(AuroraAgentClient.Endpoint(session.controlHost, owner.pin))
                    }
                } catch (cancelled: CancellationException) {
                    throw cancelled
                } catch (_: Exception) {
                    publish { it.copy(unlockReady = false, unlockBusy = false, remoteLocked = false) }
                }
                if (active() != null) delay(1200)
            }
        }
    }

    private fun renewStreamGrant(
        session: ActiveStreamSession, identity: AuroraIdentityStore.ClientIdentity, owner: SafetyOwner,
        currentStream: () -> ActiveStreamSession?,
    ) {
        grantJob?.cancel()
        val peer = GrantPeer.from(session.device, accountBinding(_uiState.value.activeAccount)) ?: return
        val marker = peer.marker(owner.uuid, owner.pin, identity.certificateSha256)
        if (!prefs.getBoolean(marker, false)) return // A permanent PIN pairing needs no grant.
        val renewal = grantRenewal?.takeIf { it.first == marker }?.second ?: GrantRenewal()
        grantRenewal = marker to renewal
        fun current(): Boolean {
            val active = currentStream() ?: return false
            return active.connectionError == null && active.device.serverUuid.equals(owner.uuid, true) &&
                GrantPeer.from(active.device, accountBinding(_uiState.value.activeAccount)) == peer &&
                savedCertFor(owner.uuid, null).equals(owner.pin, true) &&
                identityStore.loadExisting() === identity
        }
        grantJob = viewModelScope.launch {
            renewal.run(::current, { streamEngine.hasRenderedFrame }, SystemClock::elapsedRealtime) {
                if (!_uiState.value.signedIn) return@run GrantResult.Retry
                val result = requestGrant(tailnetClient, protocolClient, random, peer, identity, owner.uuid,
                    owner.pin, session.controlHost, session.controlPort, session.device.httpPort, ::current)
                if (result is GrantResult.Verified && current()) {
                    playbackRoutes?.replacePublic(result.addresses,
                        session.controlHost.takeIf { session.metrics.routeKind == RouteKindLabel.PublicIpv6 })
                }
                result
            }
        }
    }

    private fun monitorPlayback(
        initial: ActiveStreamSession, identity: AuroraIdentityStore.ClientIdentity,
        owner: SafetyOwner, video: AuroraNative.VideoPlan, lan: String?, public: List<String>,
    ) {
        val account = accountBinding(_uiState.value.activeAccount) ?: return
        val device = initial.device
        val mesh = device.tailscaleAddress
        val active = when (initial.metrics.routeKind) {
            RouteKindLabel.TailnetRelay -> PlaybackRoute(2, mesh ?: return)
            RouteKindLabel.PublicIpv6 -> PlaybackRoute(3, initial.controlHost)
            else -> PlaybackRoute(1, initial.controlHost)
        }
        if (!device.certSha256Hex.equals(owner.pin, true) || !AuroraProtocolClient.isCertificatePin(owner.pin) ||
            owner.account.isBlank() || initial.activeApp.id <= 0 || !AuroraNative.isJniLoaded) return
        val routes = PlaybackRoutes(protocolClient, tailnetClient, identity, owner.uuid, owner.pin,
            initial.activeApp.id, lan, mesh, public, device.httpsPort)
        if (active.kind == 3) routes.replacePublic(public, initial.controlHost)
        playbackRoutes = routes
        var endpoint = PlaybackEndpoint(active, initial.controlHost, initial.controlPort, activeRelayLease)
        var epoch = initial.streamEpoch
        fun current(): Boolean {
            val state = _uiState.value
            val s = state.activeSession ?: return false
            return epoch == streamEpoch && epoch == s.streamEpoch && accountAction?.isActive != true &&
                accountBinding(state.activeAccount) == account &&
                s.device.id == device.id && s.device.serverUuid == owner.uuid &&
                s.device.certSha256Hex.equals(owner.pin, true) && s.activeApp.id == initial.activeApp.id &&
                s.watchOnly == initial.watchOnly && s.controlHost == endpoint.host && s.controlPort == endpoint.port &&
                activeRelayLease == endpoint.lease
        }
        fun ready(recovery: Boolean): Boolean {
            val state = _uiState.value
            return current() && state.signedIn && resumed && state.currentView == MobileView.Stream && state.activeSheet == null &&
                !state.savingWallpaper && state.activeSession?.canHandoff() == true &&
                streamLaunchJob?.isActive != true &&
                if (recovery) !streamEngine.sessionRunning && streamEngine.lostPlaybackTransport
                else streamEngine.sessionRunning && streamEngine.hasRenderedFrame
        }
        routeJob = viewModelScope.launch {
            var first = true
            var recoveredEpoch: Long? = null
            val discoverLan: suspend () -> List<String> = {
                protocolClient.scanLanPresence(600).map { it.address }
            }
            while (current()) {
                val recovery = !streamEngine.sessionRunning
                if (recovery && (!streamEngine.lostPlaybackTransport || recoveredEpoch == epoch)) {
                    failStream(epoch, if (recoveredEpoch == epoch) "未能恢复串流连接" else "串流连接已断开")
                    return@launch
                }
                if (!ready(recovery)) {
                    // A dead transport cannot acknowledge pending settings.
                    if (recovery && resumed && streamLaunchJob?.isActive != true && current()) {
                        failStream(epoch, "串流连接已断开")
                        return@launch
                    }
                    delay(250)
                    continue
                }
                val revision = settingsRevision
                fun stable() = ready(recovery) && settingsRevision == revision
                val winner = if (recovery) {
                    recoveredEpoch = epoch
                    routes.survey(endpoint.route, endpoint.relayPort, ::stable, discoverLan, recovery = true)
                } else {
                    routes.awaitBetter(endpoint.route, endpoint.relayPort, first, ::stable, discoverLan)
                }
                first = false
                TraceLog.event("route", "decision", "recovery" to recovery, "kind" to winner?.kind)
                if (winner == null) {
                    if (recovery && current()) {
                        failStream(epoch, "未能恢复串流连接")
                        return@launch
                    }
                    if (stable()) return@launch
                    continue
                }
                val before = _uiState.value.activeSession ?: return@launch
                val safety = safetyController?.session
                if (safety?.id != before.safetySessionId || (safety != null && safety.owner != owner)) {
                    if (recovery) failStream(epoch, "会话已失效")
                    return@launch
                }
                var transportStarted = true
                var info: AuroraProtocolClient.ServerInfoSnapshot? = null
                try {
                    handoffPlayback(
                        original = endpoint,
                        recovery = recovery,
                        acquire = {
                            if (winner.kind == 2) {
                                tailnetClient.openStreamRelay(winner.address)?.let {
                                    PlaybackEndpoint(winner, "127.0.0.1", it.localBasePort - 5, it.leaseId)
                                }
                            } else PlaybackEndpoint(winner, winner.address, device.httpsPort)
                        },
                        close = tailnetClient::closeStreamLease,
                        ready = { stable() && routes.stillAdvertised(winner) },
                        current = ::current,
                        verify = { target ->
                            info = protocolClient.probePairedServerInfo(target.host, target.port, owner.pin,
                                timeoutMs = 1500, boundIdentity = identity)
                            val status = tailnetClient.readStatus()
                            val profile = status?.profiles?.firstOrNull { it.id == status.activeId }
                            status?.running == true && accountBinding(profile) == account &&
                                identityStore.loadExisting() === identity &&
                                (target.lease == null || status.peers.any { it.ipv4 == mesh && it.online }) &&
                                info?.let { it.paired && it.uniqueId.equals(owner.uuid, true) &&
                                    it.currentGame == before.activeApp.id } == true
                        },
                        detach = {
                            if (!handingOff) {
                                retireDesktopKeyboard()
                                handingOff = true
                                streamEngine.pointer.reset()
                                streamEngine.gamepad.bind(null)
                                grantJob?.cancel()
                                releaseAllVkWheelKeys()
                                stopClipboard()
                                stopUnlockMonitor()
                                pathJob?.cancel()
                                revokePrivacy()
                                closeBitrateSession()
                                displaySession?.close()
                                displaySession = null
                                safetyController?.retire()
                            }
                            if (transportStarted) {
                                streamEngine.stopForHandoff()
                                transportStarted = false
                            }
                        },
                        resume = { target ->
                            val snapshot = requireNotNull(info)
                            val m = before.metrics
                            val resumeVideo = VideoFormat.of(before.videoFormat)?.plan ?: video
                            val launch = protocolClient.launchOrResumeApp(
                                target.host, target.port, owner.pin, before.activeApp.id,
                                m.width, m.height, m.fps, resumeVideo.hdr, resumeVideo.yuv444,
                                muteHostSpeakers = before.hostProfile.muteHostSpeakers,
                                resume = true, safetySessionId = safety?.id,
                                rtspBatchAdvertised = snapshot.rtspBatch,
                            )
                            if (launch == null || !current()) null else {
                                transportStarted = true
                                TraceLog.event("connect", "rtsp", "batchAdvertised" to snapshot.rtspBatch,
                                    "batchConfirmed" to launch.sessionUrl0.endsWith("?auroraBatch=1"))
                                streamEngine.startRealMoonlightConnection(
                                    target.host, launch.sessionUrl0, before.device.platform, snapshot.appVersion,
                                    snapshot.serverCodecModeSupport, target.relayPort, m.width, m.height,
                                    m.fps, m.bitrateKbps, resumeVideo, watchOnly = before.watchOnly,
                                    riAesKey16 = launch.riKey16, riAesIv16 = launch.riIv16,
                                mediaPath = launch.mediaPath,
                                    remoteStream = target.route.kind != 1,
                                )
                                withTimeoutOrNull(10_000L) {
                                    while (current() && streamEngine.sessionRunning && !streamEngine.hasRenderedFrame)
                                        delay(50)
                                    launch.takeIf { streamEngine.sessionRunning && streamEngine.hasRenderedFrame }
                                }
                            }
                        },
                        commit = { target, launch ->
                            activeRelayLease = target.lease
                            endpoint = target
                            epoch = ++streamEpoch
                            val next = requireNotNull(_uiState.value.activeSession).copy(
                                streamEpoch = epoch, controlHost = target.host, controlPort = target.port,
                                choices = QualityChoices(), desiredPrivacy = null, safety = SessionSafetyState(),
                                metrics = before.metrics.copy(routeKind = target.label, rttMs = requireNotNull(info).rttMs),
                            )
                            _uiState.update { it.copy(activeSession = next) }
                            handingOff = false
                            bindStreamControls(next, identity, owner, launch, safety, continuing = true)
                            refreshClipboard()
                        },
                        failed = {
                            failStream(epoch, "换路失败，未能恢复原串流")
                        },
                    )
                } finally {
                    if (epoch == streamEpoch) handingOff = false
                }
            }
        }
    }

    fun updateSessionSafety(epoch: Long, sessionId: String?, option: SafetyOption, value: Int) {
        if (handingOff) return
        settingsRevision++
        val active = _uiState.value.activeSession ?: return
        val controller = safetyController ?: return
        if (active.watchOnly || epoch != active.streamEpoch || sessionId != active.safetySessionId || sessionId != controller.session.id ||
            controller.session.owner.account != _uiState.value.activeAccount?.id.orEmpty()) return
        controller.change(option, value)
    }

    private fun failStream(epoch: Long, message: String) {
        if (epoch != streamEpoch || _uiState.value.activeSession?.streamEpoch != epoch) return
        closeStream(finish = false)
        showToast(message)
    }

    fun disconnectStream() = closeStream(finish = true)

    private fun closeStream(finish: Boolean) {
        retireDesktopKeyboard()
        TraceLog.event("stream", "close", "finish" to finish)
        cancelRoutes()
        grantRenewal = null
        stopClipboard()
        stopUnlockMonitor()
        autoUnlockAttempted = false
        clipboardKey = null
        ++streamEpoch
        pathJob?.cancel()
        pathJob = null
        revokePrivacy()
        displaySession?.close()
        displaySession = null
        val ending = safetyController
        val finishSupported = finish && _uiState.value.activeSession?.safety?.unsupported != true
        safetyController = null
        ending?.retire()
        closeBitrateSession()
        releaseAllVkWheelKeys()
        streamLaunchJob?.cancel()
        streamLaunchJob = null
        val leaseToClose = activeRelayLease
        activeRelayLease = null
        streamEngine.stopSession()
        streamEngine.releaseVideoDecoder()
        if (ending != null || leaseToClose != null) {
            viewModelScope.launch {
                try {
                    if (ending != null && finishSupported && !ending.finish() && _uiState.value.activeSession == null) {
                        showToast("连接已断开，电脑可能稍后恢复声音或锁屏")
                    }
                } finally {
                    if (leaseToClose != null) withContext(kotlinx.coroutines.NonCancellable) {
                        tailnetClient.closeStreamLease(leaseToClose)
                    }
                }
            }
        }
        _uiState.update { state ->
            state.copy(
                activeSession = null,
                connectingDesktop = null,
                devicesRefreshing = false,
                savingWallpaper = false,
                activeSheet = null,
                currentView = MobileView.Devices,
            )
        }
    }

    // =========================================================================
    // Host Display Switching, Privacy & Power
    // =========================================================================

    fun selectStreamDisplay(source: ActiveStreamSession, display: RemoteDisplay) {
        if (handingOff) return
        settingsRevision++
        displaySession?.request(source, "select", display.id)
    }

    fun addStreamDisplay(source: ActiveStreamSession) {
        if (handingOff) return
        settingsRevision++
        displaySession?.request(source, "create")
    }

    fun removeStreamDisplay(source: ActiveStreamSession, display: RemoteDisplay) {
        if (handingOff) return
        settingsRevision++
        displaySession?.request(source, "remove", display.id)
    }

    fun setPrivacyMode(epoch: Long, mode: PrivacyProtectionMode) {
        val s = _uiState.value.activeSession ?: return
        if (handingOff || epoch != streamEpoch || epoch != s.streamEpoch || !streamEngine.sessionRunning ||
            s.watchOnly || s.privacyUnsupported || !s.device.supportsPrivacy || s.device.certSha256Hex.isNullOrBlank() ||
            _uiState.value.savingWallpaper || (mode == PrivacyProtectionMode.DisplayOff && !s.privacyDisplayOff)) return
        if (s.desiredPrivacy == mode || (s.selectedPrivacy == mode && !s.privacyRestoring && !s.privacyBusy)) return
        settingsRevision++
        _uiState.update { it.copy(activeSession = s.copy(desiredPrivacy = mode)) }
        if (!s.privacyBusy) requestPrivacy(mode.protocolMode)
    }

    private fun requestPrivacy(action: Int) {
        if (handingOff) return
        settingsRevision++
        val session = _uiState.value.activeSession ?: return
        val cert = session.device.certSha256Hex ?: return
        val epoch = session.streamEpoch
        val account = _uiState.value.activeAccount?.id
        val writable = session.device.supportsPrivacy && !session.watchOnly && !_uiState.value.savingWallpaper &&
            epoch == streamEpoch && streamEngine.sessionRunning
        val ticket = privacy.begin(action, writable, session.privacyDisplayOff)
        if (ticket == 0L) {
            _uiState.update { it.copy(activeSession = session.copy(desiredPrivacy = null)) }
            return
        }
        privacyJob?.cancel()
        _uiState.update { it.copy(activeSession = session.copy(privacyBusy = true)) }
        privacyJob = viewModelScope.launch {
            val reply = protocolClient.sendAuroraPrivacy(session.controlHost, session.controlPort, cert, action)
            if (epoch != streamEpoch || _uiState.value.activeSession?.streamEpoch != epoch) return@launch
            if (!streamEngine.sessionRunning || account != _uiState.value.activeAccount?.id) {
                privacy.revoke()
                _uiState.update { it.copy(activeSession = it.activeSession?.copy(privacyBusy = false, privacyConfirmed = false, desiredPrivacy = null)) }
                return@launch
            }
            if (!privacy.finish(ticket, reply, android.os.SystemClock.elapsedRealtime())) return@launch
            val confirmed = PrivacyProtectionMode.entries.firstOrNull { it.protocolMode == privacy.mode }
            // A status poll during restoration belongs to the original selection.
            val sent = session.desiredPrivacy
            val current = _uiState.value.activeSession ?: return@launch
            val result = current.afterPrivacyReply(sent, confirmed,
                privacy.mode == PrivacySession.UNSUPPORTED, privacy.restoring)
            val next = result.desiredPrivacy?.takeUnless { it == sent }
            _uiState.update { it.copy(activeSession = result) }
            if (confirmed != null && (!session.privacyConfirmed || confirmed != session.privacyMode))
                displaySession?.privacyChanged(confirmed)
            if (next != null) {
                requestPrivacy(next.protocolMode)
                return@launch
            }
            if (privacy.mismatch) showToast(if (confirmed == null) "隐私模式切换失败" else "远端未应用此模式")
            if (privacy.retryMs > 0) {
                delay(privacy.retryMs)
                if (epoch == streamEpoch && account == _uiState.value.activeAccount?.id) requestPrivacy(PrivacySession.STATUS)
            }
        }
    }

    fun requestPowerConfirmation(action: PowerActionKind) {
        _uiState.update { state ->
            state.copy(
                pendingPowerAction = action,
                activeSheet = SheetKind.DevicePower,
            )
        }
    }

    fun confirmPowerAction() {
        val state = _uiState.value
        val device = state.activeSession?.device ?: state.selectedDevice ?: return
        val action = state.pendingPowerAction ?: return
        closeSheet()

        viewModelScope.launch {
            // Dispatch once. A failed RPC may already have reached the host.
            val accepted = when {
                !device.online || !device.supportsPower -> false
                device.agentAvailable -> withAgentEndpoint(device) {
                    agentClient.sendPowerAction(it, action.wireAction)
                } == true
                action == PowerActionKind.Restart || action == PowerActionKind.Shutdown -> {
                    val host = state.activeSession?.controlHost ?: device.lanAddress
                    val pin = device.certSha256Hex
                    host != null && pin != null && protocolClient.sendAuroraPower(
                        host = host,
                        httpsPort = state.activeSession?.controlPort ?: device.httpsPort,
                        expectedCertSha256Hex = pin,
                        action = action,
                    )
                }
                else -> false
            }
            showToast(if (accepted) "「${device.name}」已接受${action.label}请求" else "电脑未响应${action.label}请求")
        }
    }

    fun selectDraftWallpaper(choice: WallpaperChoice) {
        val state = _uiState.value
        if (state.savingWallpaper || state.importingPictures) return
        val device = state.activeSession?.device ?: state.selectedDevice ?: return
        val next = if (choice.isCustom && choice.id != state.draftWallpaper.id)
            library.framed(hostProfileKey(device), choice) else choice
        _uiState.update { it.copy(draftWallpaper = next, wallpaperApplied = null) }
    }

    fun importCustomWallpapers(uris: List<Uri>) {
        val state = _uiState.value
        if (uris.isEmpty() || state.importingPictures || state.savingWallpaper) return
        val epoch = streamEpoch
        _uiState.update { it.copy(importingPictures = true, wallpaperApplied = null) }
        viewModelScope.launch {
            val batch = withContext(Dispatchers.IO) { library.importBatch(uris) }
            _uiState.update {
                val same = epoch == streamEpoch && it.selectedDeviceId == state.selectedDeviceId
                it.copy(pictures = batch + it.pictures, importingPictures = false,
                    draftWallpaper = if (same) batch.firstOrNull() ?: it.draftWallpaper else it.draftWallpaper)
            }
            if (batch.size != uris.size) showToast("部分图片无法导入")
        }
    }

    fun removePicture(choice: WallpaperChoice) {
        val state = _uiState.value
        val index = state.pictures.indexOfFirst { it.id == choice.id }
        if (index < 0 || state.importingPictures || state.savingWallpaper) return
        _uiState.update { it.copy(importingPictures = true, wallpaperApplied = null) }
        viewModelScope.launch {
            val pictures = withContext(Dispatchers.IO) {
                library.remove(choice.id)
                library.list()
            }
            _uiState.update {
                val saved = if (it.savedWallpaper.id == choice.id) WallpaperChoice(choice.id, "自定义图片") else it.savedWallpaper
                val next = pictures.getOrNull(index) ?: pictures.lastOrNull() ?: saved.previewChoice
                it.copy(pictures = pictures, importingPictures = false, savedWallpaper = saved,
                    draftWallpaper = if (it.draftWallpaper.id == choice.id) next else it.draftWallpaper)
            }
        }
    }

    fun savePrivacyWallpaper() {
        if (handingOff) return
        settingsRevision++
        if (_uiState.value.savingWallpaper || _uiState.value.importingPictures) return
        val choice = _uiState.value.draftWallpaper
        val session = _uiState.value.activeSession
        val targetDev = session?.device ?: _uiState.value.selectedDevice ?: return
        val epoch = streamEpoch
        val account = _uiState.value.activeAccount?.id
        val host = session?.controlHost ?: targetDev.lanAddress ?: targetDev.tailscaleAddress ?: return
        val cert = targetDev.certSha256Hex?.takeIf { it.isNotBlank() } ?: return
        if (!targetDev.supportsCustomScreensaver) return
        val ticket = session?.let {
            privacy.begin(PrivacySession.SAVE, !it.watchOnly && streamEngine.sessionRunning && it.streamEpoch == epoch,
                it.privacyDisplayOff).takeIf { id -> id != 0L } ?: return
        }
        fun current() = epoch == streamEpoch && account == _uiState.value.activeAccount?.id &&
            (if (session == null) _uiState.value.selectedDevice?.id == targetDev.id
             else streamEngine.sessionRunning && _uiState.value.activeSession?.streamEpoch == epoch)
        val profile = hostProfileKey(targetDev)
        wallpaperFeedback?.cancel()
        _uiState.update { it.copy(savingWallpaper = true, wallpaperApplied = null) }
        privacyJob = viewModelScope.launch {
            var style: PrivacyStyle? = null
            val response = try {
                val prepared = withContext(Dispatchers.IO) { library.prepare(choice) }
                style = prepared
                if (current()) protocolClient.saveAuroraPrivacyAppearance(host,
                    session?.controlPort ?: targetDev.httpsPort, cert, prepared, library.digest(profile, cert))
                else 0
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (_: Exception) {
                0
            }
            if (epoch != streamEpoch) return@launch
            if (ticket != null && !privacy.finish(ticket, response, android.os.SystemClock.elapsedRealtime())) return@launch
            _uiState.update { it.copy(savingWallpaper = false) }
            if (!current()) return@launch
            val receipt = if (ticket == null) response else privacy.receipt
            val success = receipt == PrivacySession.SAVED || receipt == PrivacySession.SAVED_LIVE
            if (success && style != null) library.applied(profile, cert, choice, style)
            _uiState.update { it.copy(savedWallpaper = if (success) choice else it.savedWallpaper,
                wallpaperApplied = success) }
            wallpaperFeedback = viewModelScope.launch {
                delay(1500)
                _uiState.update { it.copy(wallpaperApplied = null) }
            }
        }
    }

    // =========================================================================
    // Stream Input: Trackpad, Keyboard & `vkplan`
    // =========================================================================

    fun onTouchpadMove(deltaDpX: Float, deltaDpY: Float, dtMs: Float, stageWidthDp: Float) {
        val sess = _uiState.value.activeSession ?: return
        if (sess.watchOnly || sess.pendingResolution != null) return
        val remoteW = sess.metrics.width.coerceAtLeast(1)
        val remoteH = sess.metrics.height.coerceAtLeast(1)
        val delta = AuroraNative.touchpadStep(deltaDpX, deltaDpY, dtMs, remoteW, stageWidthDp)
        if (delta.dx == 0 && delta.dy == 0) return

        if (sess.hostProfile.inputMode != TouchInputMode.Touchpad) {
            streamEngine.sendRelativeMouse(delta.dx, delta.dy)
            return
        }
        val nx = (sess.cursor.normalizedX + delta.dx.toFloat() / remoteW).coerceIn(0f, 1f)
        val ny = (sess.cursor.normalizedY + delta.dy.toFloat() / remoteH).coerceIn(0f, 1f)
        if (!streamEngine.pointer.trackpad(sess.streamEpoch, nx, ny)) return
        _uiState.update { st ->
            val active = st.activeSession ?: return@update st
            if (active.streamEpoch != sess.streamEpoch) return@update st
            st.copy(activeSession = active.copy(cursor = active.cursor.copy(normalizedX = nx, normalizedY = ny)))
        }
    }

    private fun alignTrackpad(session: ActiveStreamSession): Boolean =
        session.hostProfile.inputMode != TouchInputMode.Touchpad ||
            streamEngine.pointer.trackpad(session.streamEpoch, session.cursor.normalizedX, session.cursor.normalizedY)

    fun onTouchpadClick(rightButton: Boolean = false) {
        val sess = _uiState.value.activeSession ?: return
        if (sess.watchOnly || sess.pendingResolution != null) return
        if (!alignTrackpad(sess)) return
        val btn = if (rightButton) 3 else 1
        streamEngine.sendMouseButton(btn, true)
        streamEngine.sendMouseButton(btn, false)
    }

    fun onTouchpadScroll(deltaDpY: Float) {
        val sess = _uiState.value.activeSession ?: return
        if (sess.watchOnly || sess.pendingResolution != null) return
        val units = AuroraNative.touchpadScroll(deltaDpY, naturalScroll = true)
        if (units != 0 && alignTrackpad(sess)) streamEngine.sendHighResScroll(units)
    }

    fun onViewportTransform(zoomFactor: Float, panDx: Float, panDy: Float) {
        _uiState.update { st ->
            val active = st.activeSession ?: return@update st
            val newZoom = (active.zoomScale * zoomFactor).coerceIn(1f, 4f)
            val newPanX = if (newZoom <= 1.01f) 0f else active.panX + panDx
            val newPanY = if (newZoom <= 1.01f) 0f else active.panY + panDy
            st.copy(activeSession = active.copy(zoomScale = newZoom, panX = newPanX, panY = newPanY))
        }
    }

    private var desktopKeyboard: DesktopKeyboard? = null
    private var keyboardCleanup: Job? = null

    private fun afterKeyboardEvent(keys: DesktopKeyboard, queued: Boolean) {
        if (!queued && resumed) showToast("按键发送未完成")
        if (!keys.pending || keyboardCleanup?.isActive == true) return
        keyboardCleanup = viewModelScope.launch {
            // A full native queue can recover once the sender drains it.
            for (wait in listOf(32L, 96L, 250L)) {
                delay(wait)
                if (keys !== desktopKeyboard || keys.epoch != streamEpoch || !keys.pending) break
                val done = keys.drain()
                if (done) break
            }
        }
    }

    fun releaseDesktopKeys(epoch: Long = streamEpoch) {
        val keys = desktopKeyboard?.takeIf { it.epoch == epoch } ?: return
        afterKeyboardEvent(keys, keys.releaseAll())
    }

    private fun retireDesktopKeyboard() {
        keyboardCleanup?.cancel()
        keyboardCleanup = null
        val keys = desktopKeyboard ?: return
        desktopKeyboard = null
        if (!keys.releaseAll()) keys.drain()
    }

    fun toggleExtendedKeyboard(epoch: Long) {
        val active = _uiState.value.activeSession ?: return
        if (epoch != streamEpoch || active.streamEpoch != epoch || active.watchOnly || handingOff) return
        val opening = !active.extendedKeyboardVisible
        if (!opening) releaseDesktopKeys()
        _uiState.update { state ->
            val session = state.activeSession
            if (session == null || session.streamEpoch != epoch) state
            else state.copy(activeSession = session.copy(extendedKeyboardVisible = opening))
        }
    }

    private fun ordinaryKeyboard(epoch: Long, hardware: Boolean = false): DesktopKeyboard? {
        val state = _uiState.value
        if (!resumed || handingOff || epoch != streamEpoch || state.currentView != MobileView.Stream ||
            state.activeSheet != null || state.activeSession?.canType(epoch, hardware) != true ||
            !streamEngine.sessionRunning || !streamEngine.hasRenderedFrame) return null
        return desktopKeyboard?.takeIf { it.epoch == epoch }
    }

    fun commitStreamIme(epoch: Long, text: String): Boolean {
        if (!streamWindowFocused) return false
        val keys = ordinaryKeyboard(epoch) ?: return false
        val queued = keys.commitIme(text)
        afterKeyboardEvent(keys, queued)
        return queued
    }

    internal fun sendDockKey(epoch: Long, event: DockKey): Boolean {
        val active = _uiState.value.activeSession ?: return false
        val releasing = event is DockKey.Hold && !event.down
        val keys = if (releasing) desktopKeyboard?.takeIf { it.epoch == epoch }
            else ordinaryKeyboard(epoch)?.takeIf { streamWindowFocused }
        if (keys == null) return false
        when (keys.dispatchDock(event, active.device.hostPlatform)) {
            DockResult.Sent -> return true
            DockResult.Failed -> afterKeyboardEvent(keys, false)
            DockResult.Invalid -> showToast("当前设备无法使用此组合", 1800L)
            DockResult.Security -> {
                releaseDesktopKeys(epoch)
                if (!keys.pending) sendCtrlAltDel(epoch)
            }
            DockResult.Lock -> {
                if (!active.device.online || !active.device.supportsPower) {
                    showToast("被控端暂不支持锁屏", 1800L)
                } else {
                    toggleExtendedKeyboard(epoch)
                    requestPowerConfirmation(PowerActionKind.Lock)
                }
            }
        }
        // Stop a gesture here. Dedicated actions never generate an ordinary key-up.
        return false
    }

    fun physicalDesktopKey(epoch: Long, vk: Int, flags: Int, down: Boolean): Boolean {
        val keys = if (down) ordinaryKeyboard(epoch, hardware = true)
            else desktopKeyboard?.takeIf { it.epoch == epoch }
        if (keys == null) return false
        afterKeyboardEvent(keys, keys.physicalKey(vk, flags, down))
        return true
    }

    fun onKeyTap(vkCode: Int, modifiers: Int, pressed: Boolean) {
        val sess = _uiState.value.activeSession ?: return
        if (sess.watchOnly || vkCode <= 0) return
        streamEngine.sendVirtualKey(vkCode, pressed, modifiers)
    }

    fun sendCtrlAltDel(epoch: Long, hardware: Boolean = false) {
        TraceLog.event("safety", "sas_dispatch", "hardware" to hardware)
        val bound = _uiState.value.activeSession ?: return
        if (bound.watchOnly || bound.streamEpoch != epoch || epoch != streamEpoch || !bound.windowsHost ||
            !resumed || !streamWindowFocused) return
        val controller = safetyController
        fun notice(message: String) {
            TraceLog.event("safety", "sas_notice", "bound" to (controller != null))
            showToast(message, 1800L)
        }
        if (controller == null) {
            notice("当前串流未绑定安全控制会话")
            return
        }
        fun current() = resumed && streamWindowFocused && !handingOff && epoch == streamEpoch &&
            controller === safetyController && streamEngine.sessionRunning && streamEngine.hasRenderedFrame &&
            _uiState.value.canRequestSas(bound, controller.session, hardware)
        if (!current()) {
            notice("当前串流无法请求 Windows 安全界面")
            return
        }
        controller.requestSas(::current, ::notice)
    }

    fun selectVkPreset(preset: VkPlanPreset) {
        releaseAllVkWheelKeys()
        val sess = _uiState.value.activeSession ?: return
        val updated = sess.hostProfile.copy(
            activeVkPresetId = preset.id,
            inputMode = TouchInputMode.GamingVkPlan,
        )
        saveHostProfile(updated)
        showToast("已切换键位「${preset.name}」")
    }

    fun toggleVkEditMode() {
        releaseAllVkWheelKeys()
        _uiState.update { st ->
            val s = st.activeSession ?: return@update st
            val updatedProf = s.hostProfile.copy(inputMode = TouchInputMode.GamingVkPlan)
            st.copy(
                activeSession = s.copy(
                    hostProfile = updatedProf,
                    editingVkLayout = !s.editingVkLayout,
                ),
            )
        }
    }

    fun moveVkControl(controlId: String, nextRelX: Float, nextRelY: Float) {
        val activeId = _uiState.value.activeSession?.hostProfile?.activeVkPresetId ?: return
        _uiState.update { st ->
            st.copy(
                vkPresets = st.vkPresets.map { preset ->
                    if (preset.id != activeId) preset
                    else preset.copy(
                        controls = preset.controls.map { ctrl ->
                            if (ctrl.id == controlId) ctrl.copy(relX = nextRelX, relY = nextRelY) else ctrl
                        }
                    )
                }
            )
        }
    }

    fun onVkWheelVector(normDx: Float, normDy: Float) {
        val sess = _uiState.value.activeSession ?: return
        if (sess.watchOnly) return
        val nextMask = AuroraNative.resolveVkWheel(normDx, normDy)
        val diff = lastWheelMask xor nextMask
        if (diff == 0) return

        val mappings = listOf(
            AuroraNative.VK_WHEEL_W to 87,
            AuroraNative.VK_WHEEL_A to 65,
            AuroraNative.VK_WHEEL_S to 83,
            AuroraNative.VK_WHEEL_D to 68,
            AuroraNative.VK_WHEEL_SPRINT to 16,
        )
        for ((bit, vk) in mappings) {
            if ((diff and bit) != 0) {
                val isDown = (nextMask and bit) != 0
                streamEngine.sendVirtualKey(vk, isDown, if ((nextMask and AuroraNative.VK_WHEEL_SPRINT) != 0) 1 else 0)
            }
        }
        lastWheelMask = nextMask
        _uiState.update { st ->
            val s = st.activeSession ?: return@update st
            st.copy(activeSession = s.copy(activeWheelMask = nextMask))
        }
    }

    private fun releaseAllVkWheelKeys() {
        if (lastWheelMask != 0) {
            onVkWheelVector(0f, 0f)
            lastWheelMask = 0
        }
    }

    fun sendRemoteText(text: String) {
        val trimmed = text.trimEnd('\r')
        if (trimmed.isEmpty()) return
        streamEngine.sendUtf8Text(trimmed)
        showToast("已发送文字到电脑")
    }

    // =========================================================================
    // Real Sidecar Tools: Persistent Terminal, Port-Forward, Files
    // =========================================================================

    private suspend fun <T> withAgentEndpoint(
        device: AuroraDevice,
        action: suspend (AuroraAgentClient.Endpoint) -> T,
    ): T? {
        val pin = device.certSha256Hex?.takeIf { AuroraProtocolClient.isCertificatePin(it) } ?: return null
        if (!device.online) return null
        device.lanAddress?.let { return action(AuroraAgentClient.Endpoint(it, pin)) }
        val address = device.tailscaleAddress ?: return null
        val existing = _uiState.value.portForwards.firstOrNull {
            !it.id.startsWith("agent-bridge-") && it.targetHost == address &&
                it.remotePort == AuroraAgentClient.DEFAULT_PORT && it.active && it.viaTailnet
        }
        if (existing != null) return action(AuroraAgentClient.Endpoint("127.0.0.1", pin, existing.localPort))

        // The Go forwarder replaces a listener with the same id. Scope each temporary
        // relay to one operation so discovery cannot tear down a concurrent transfer.
        val id = "agent-bridge-${java.util.UUID.randomUUID()}"
        try {
            val relay = tailnetClient.startPortForward(
                id = id, label = "AuroraAgent (${device.name})", deviceName = device.name,
                targetHost = address, remotePort = AuroraAgentClient.DEFAULT_PORT, localPort = 0,
            ) ?: return null
            if (!relay.viaTailnet || relay.targetHost != address || relay.remotePort != AuroraAgentClient.DEFAULT_PORT) return null
            return action(AuroraAgentClient.Endpoint("127.0.0.1", pin, relay.localPort))
        } finally {
            withContext(kotlinx.coroutines.NonCancellable) { tailnetClient.stopPortForward(id) }
        }
    }

    private suspend fun companionCapabilities(device: AuroraDevice) =
        withAgentEndpoint(device) { agentClient.queryCapabilities(it) }

    private fun AuroraDevice.withCapabilities(
        capabilities: AuroraAgentClient.AgentCapabilities?,
        pairedServerPower: Boolean = false,
    ) = copy(
        agentAvailable = capabilities != null,
        supportsFiles = capabilities?.supportsFiles == true,
        supportsClipboard = capabilities?.supportsClipboard == true && "clipboardV3" in capabilities.features,
        supportsTerminal = capabilities?.supportsTerminal == true,
        supportsPower = capabilities?.supportsPower ?: pairedServerPower,
    )

    suspend fun queryDeviceLockState(device: AuroraDevice): AuroraAgentClient.LockState =
        withAgentEndpoint(device) { endpoint ->
            if (agentClient.queryCapabilities(endpoint)?.supportsLockState == true) agentClient.queryLockState(endpoint)
            else AuroraAgentClient.LockState.Unknown
        } ?: AuroraAgentClient.LockState.Unknown

    private fun refreshPairedCapabilities(device: AuroraDevice, pairedServerPower: Boolean) {
        val epoch = streamEpoch
        viewModelScope.launch {
            val caps = companionCapabilities(device)
            if (epoch != streamEpoch) return@launch
            _uiState.update { state ->
                fun AuroraDevice.matches() = id == device.id && certSha256Hex == device.certSha256Hex &&
                    hostUuid == device.hostUuid && online
                state.copy(
                    devices = state.devices.map {
                        if (it.matches()) it.withCapabilities(caps, pairedServerPower) else it
                    },
                    activeSession = state.activeSession?.let { session ->
                        if (session.device.matches()) session.copy(device = session.device.withCapabilities(caps, pairedServerPower))
                        else session
                    },
                )
            }
        }
    }

    private fun isCurrentAgentDevice(device: AuroraDevice): Boolean {
        val state = _uiState.value
        val current = state.activeSession?.device ?: state.selectedDevice
        return current?.id == device.id && current.certSha256Hex == device.certSha256Hex && current.online
    }

    fun connectOrResumeTerminal() {
        if (!MobileView.Terminal.enabled) return
        val device = _uiState.value.selectedDevice ?: return
        terminalEndpointPin = null
        _uiState.update { it.copy(terminalConnected = false, terminalSessionId = null, terminalLines = emptyList()) }
        if (!device.supportsTerminal) {
            showToast("被控端未提供终端服务")
            return
        }
        viewModelScope.launch {
            val opened = withAgentEndpoint(device) { endpoint ->
                val sessions = agentClient.listTerminals(endpoint) ?: return@withAgentEndpoint null
                val session = sessions.firstOrNull { it.alive }
                    ?: agentClient.createTerminal(endpoint, name = "mobile") ?: return@withAgentEndpoint null
                val chunk = agentClient.readTerminal(endpoint, session.sessionId, 0L) ?: return@withAgentEndpoint null
                session to chunk
            }
            if (!isCurrentAgentDevice(device)) return@launch
            if (opened == null) {
                showToast("无法连接「${device.name}」的终端服务")
                return@launch
            }
            val (session, chunk) = opened
            terminalReadOffset = chunk.nextOffset
            terminalEndpointPin = device.certSha256Hex
            val history = chunk.data.lines().filter { it.isNotBlank() }.map {
                TerminalLineItem(lineSeq.incrementAndGet(), it)
            }
            _uiState.update { st ->
                st.copy(
                    terminalSessionId = session.sessionId,
                    terminalConnected = !chunk.eof,
                    terminalLines = listOf(
                        TerminalLineItem(lineSeq.incrementAndGet(), "已连接 ${device.name} (${session.shell})", isSystem = true)
                    ) + history,
                )
            }
        }
    }

    fun runTerminalCommand(rawCommand: String) {
        val cmd = rawCommand.trim()
        if (cmd.isNotEmpty()) sendTerminalInput("$cmd\n", cmd)
    }

    fun sendTerminalSpecialKey(keySequence: String) = sendTerminalInput(keySequence)

    private fun sendTerminalInput(data: String, echo: String? = null) {
        if (!MobileView.Terminal.enabled) return
        val state = _uiState.value
        val device = state.selectedDevice ?: return
        val sessionId = state.terminalSessionId
        if (!device.supportsTerminal || !state.terminalConnected || sessionId.isNullOrBlank() ||
            terminalEndpointPin == null || terminalEndpointPin != device.certSha256Hex
        ) {
            showToast("终端尚未连接，请点击右上角重连")
            return
        }
        viewModelScope.launch {
            val chunk = withAgentEndpoint(device) { endpoint ->
                if (!agentClient.writeTerminal(endpoint, sessionId, data)) return@withAgentEndpoint null
                delay(200)
                agentClient.readTerminal(endpoint, sessionId, terminalReadOffset)
            }
            if (!isCurrentAgentDevice(device) || _uiState.value.terminalSessionId != sessionId) return@launch
            if (chunk == null) {
                _uiState.update { it.copy(terminalConnected = false) }
                showToast("终端操作失败，请重新连接")
                return@launch
            }
            terminalReadOffset = chunk.nextOffset
            val lines = buildList {
                if (echo != null) add(TerminalLineItem(lineSeq.incrementAndGet(), "$ $echo", isCommand = true))
                chunk.data.lines().filter { it.isNotBlank() }.forEach { add(TerminalLineItem(lineSeq.incrementAndGet(), it)) }
            }
            _uiState.update { it.copy(terminalConnected = !chunk.eof, terminalLines = it.terminalLines + lines) }
        }
    }

    fun clearTerminalOutput() {
        _uiState.update { st -> st.copy(terminalLines = emptyList()) }
    }

    fun refreshPortForwards() {
        if (!MobileView.PortForward.enabled) return
        viewModelScope.launch {
            val active = tailnetClient.listPortForwards()
            val mapped = active.filterNot { it.id.startsWith(COVER_FORWARD_PREFIX) }.map { f ->
                PortForwardRuleItem(
                    id = f.id,
                    label = f.label,
                    deviceId = _uiState.value.selectedDeviceId,
                    deviceName = f.deviceName,
                    targetHost = f.targetHost,
                    remotePort = f.remotePort,
                    localPort = f.localPort,
                    viaTailnet = true,
                    active = true,
                    activeConnections = f.activeConnections,
                    bytesTransferred = f.bytesTransferred,
                )
            }
            _uiState.update { st -> st.copy(portForwards = mapped) }
        }
    }

    fun createPortForward(label: String, remotePort: Int, requestedLocalPort: Int) {
        if (!MobileView.PortForward.enabled) return
        val device = _uiState.value.selectedDevice
        if (device == null) {
            showToast("请先添加并选择一台电脑")
            return
        }
        val targetHost = device.tailscaleAddress ?: device.lanAddress
        if (targetHost == null || remotePort !in 1..65535) {
            showToast("无效的目标主机或端口")
            return
        }
        val ruleId = "pf-${device.id}-$remotePort"
        viewModelScope.launch {
            val live = tailnetClient.startPortForward(
                id = ruleId,
                label = label,
                deviceName = device.name,
                targetHost = targetHost,
                remotePort = remotePort,
                localPort = requestedLocalPort.coerceIn(1024, 65535),
            )
            if (live == null) {
                showToast("端口转发仅在组网引擎运行或目标可达时可用")
                return@launch
            }
            val item = PortForwardRuleItem(
                id = live.id,
                label = label,
                deviceId = device.id,
                deviceName = device.name,
                targetHost = targetHost,
                remotePort = remotePort,
                localPort = live.localPort,
                viaTailnet = device.tailscaleAddress != null,
                active = true,
            )
            _uiState.update { st ->
                st.copy(portForwards = listOf(item) + st.portForwards.filterNot { it.id == ruleId })
            }
            showToast("已映射至本机 127.0.0.1:${item.localPort}")
        }
    }

    fun stopPortForward(ruleId: String) {
        if (!MobileView.PortForward.enabled) return
        viewModelScope.launch {
            tailnetClient.stopPortForward(ruleId)
            _uiState.update { st -> st.copy(portForwards = st.portForwards.filterNot { it.id == ruleId }) }
            showToast("已关闭端口映射")
        }
    }

    fun refreshRemoteFiles() {
        if (!MobileView.FileHub.enabled) return
        val device = _uiState.value.selectedDevice ?: return
        _uiState.update { it.copy(remoteFiles = emptyList()) }
        if (!device.supportsFiles) return
        viewModelScope.launch {
            val remoteList = withAgentEndpoint(device) { agentClient.listFiles(it) }
            if (!isCurrentAgentDevice(device)) return@launch
            if (remoteList == null) {
                showToast("无法读取电脑共享目录，请检查配对和文件服务")
                return@launch
            }
            val mapped = remoteList.filterNot { it.isDir }.mapIndexed { idx, entry ->
                TransferQueueItem(
                    id = "rf-$idx-${entry.name}",
                    fileName = entry.name,
                    sizeBytes = entry.size,
                    directionUpload = false,
                    statusLabel = "共享目录文件",
                )
            }
            _uiState.update { st -> st.copy(remoteFiles = mapped) }
        }
    }

    private var clipboardKey: String? = null
    private var clipboardFocused = false
    private var clipboardSync: Job? = null

    private fun stopClipboard() {
        clipboardSync?.cancel()
        clipboardSync = null
    }

    private fun invalidateClipboard() {
        stopClipboard()
        clipboardKey = null
        _uiState.update { it.copy(activeSession = it.activeSession?.copy(
            clipboardPaired = false, clipboardEnabled = false)) }
    }

    fun streamClipboardFocus(epoch: Long, focused: Boolean) {
        if (streamEpoch != epoch) return
        clipboardFocused = focused
        refreshClipboard()
    }

    private fun currentClipboardKey(session: ActiveStreamSession): String? {
        val state = _uiState.value
        if (!state.signedIn || state.currentView != MobileView.Stream || session.streamEpoch != streamEpoch ||
            session.watchOnly || !session.clipboardPaired || !session.device.supportsClipboard ||
            !session.device.online || session.connectionError != null) return null
        val account = accountBinding(state.activeAccount) ?: return null
        val uuid = session.device.serverUuid ?: return null
        val pin = session.device.certSha256Hex ?: return null
        return clipboardPreference(account, uuid, pin).takeIf { it == clipboardKey }
    }

    fun setStreamClipboard(epoch: Long, enabled: Boolean) {
        val session = _uiState.value.activeSession ?: return
        if (epoch != session.streamEpoch) return
        val key = currentClipboardKey(session) ?: return
        prefs.edit().putBoolean(key, enabled).apply()
        _uiState.update { it.copy(activeSession = session.copy(clipboardEnabled = enabled)) }
        refreshClipboard()
    }

    private fun refreshClipboard() {
        stopClipboard()
        val session = _uiState.value.activeSession ?: return
        val device = session.device
        val key = currentClipboardKey(session) ?: return
        fun current(): Boolean {
            val active = _uiState.value.activeSession ?: return false
            val stats = streamEngine.stats.value
            return resumed && clipboardFocused && active.clipboardEnabled &&
                !active.remoteLocked && !active.unlockBusy &&
                !handingOff && streamEngine.sessionRunning && stats.active && stats.decodedFrames > 0 &&
                active.streamEpoch == session.streamEpoch && active.device.id == device.id &&
                currentClipboardKey(active) == key
        }
        if (!current()) return
        val manager = getApplication<Application>().getSystemService(ClipboardManager::class.java) ?: return
        clipboardSync = viewModelScope.launch {
            val owner = coroutineContext[Job]!!
            fun live() = owner.isActive && current()
            while (live()) {
                try {
                    // Take the baseline before route setup and TLS. A copy during negotiation is new.
                    val local = ForegroundClipboard(getApplication<Application>(), manager, ::live)
                    withAgentEndpoint(device) { endpoint ->
                        if (!live()) return@withAgentEndpoint
                        agentClient.clipboardSession(endpoint) { link ->
                            try {
                                withContext(Dispatchers.Main.immediate) {
                                    check(live())
                                    local.start()
                                }
                                link.sync(local)
                            } finally {
                                withContext(kotlinx.coroutines.NonCancellable + Dispatchers.Main.immediate) { local.stop() }
                            }
                        }
                    }
                } catch (cancel: CancellationException) {
                    throw cancel
                } catch (_: Exception) {
                    // Re-negotiate and baseline both sides. Never replay the old clipboard.
                }
                delay(1200)
            }
        }
    }

    fun uploadFileToHost(uri: Uri, displayName: String) {
        if (!MobileView.FileHub.enabled) return
        val device = _uiState.value.selectedDevice ?: return
        if (!device.supportsFiles) {
            showToast("被控端未提供文件服务")
            return
        }
        viewModelScope.launch {
            val app = getApplication<Application>()
            val bytes = withContext(Dispatchers.IO) {
                runCatching { app.contentResolver.openInputStream(uri)?.use { it.readBytes() } }.getOrNull()
            }
            if (bytes == null) {
                showToast("无法读取所选文件")
                return@launch
            }
            val shaShort = MessageDigest.getInstance("SHA-256")
                .digest(bytes).take(4).joinToString("") { "%02x".format(it) }
            if (!isCurrentAgentDevice(device)) return@launch
            val uploaded = withAgentEndpoint(device) { agentClient.uploadFileBytes(it, displayName, bytes) }
            if (!isCurrentAgentDevice(device)) return@launch
            if (uploaded != true) {
                showToast("文件发送失败，请检查配对和文件服务")
                return@launch
            }
            val item = TransferQueueItem(
                id = "up-${System.currentTimeMillis()}",
                fileName = displayName,
                sizeBytes = bytes.size.toLong(),
                directionUpload = true,
                statusLabel = "已送达",
                sha256Short = shaShort,
            )
            _uiState.update { st -> st.copy(remoteFiles = listOf(item) + st.remoteFiles) }
            showToast("已发送「$displayName」")
        }
    }

    fun handleDeviceToolClick(device: AuroraDevice, toolLabel: String) {
        if (!device.online) {
            showToast("电脑当前不在线")
            return
        }
        when (toolLabel) {
            "远控桌面" -> enterStream(device, watchOnly = false)
            "终端" -> navigate(MobileView.Terminal, device.id)
            "文件", "文件传输" -> navigate(MobileView.FileHub, device.id)
            "端口映射" -> navigate(MobileView.PortForward, device.id)
            else -> openSheet(SheetKind.DeviceMore, device.id)
        }
    }

    override fun onCleared() {
        updates.cancel()
        retireDesktopKeyboard()
        cancelRoutes()
        stopClipboard()
        stopUnlockMonitor()
        closeBitrateSession()
        displaySession?.close()
        super.onCleared()
        streamLaunchJob?.cancel()
        tailnetClient.releaseViewModelLeases(null, activeRelayLease)
        streamEngine.shutdown()
    }
}
