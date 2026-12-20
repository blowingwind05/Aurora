// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import android.app.Application
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.net.Uri
import android.os.SystemClock
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import io.github.blowingwind05.aurora.BuildConfig
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.core.AndroidUnlockSecretStore
import io.github.blowingwind05.aurora.core.AuroraUnlockController
import io.github.blowingwind05.aurora.core.DeviceSecretKey
import io.github.blowingwind05.aurora.core.PrivacySession
import io.github.blowingwind05.aurora.media.AuroraStreamEngine
import io.github.blowingwind05.aurora.model.AccountProfile
import io.github.blowingwind05.aurora.model.ActiveStreamSession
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
import io.github.blowingwind05.aurora.model.StreamPreferences
import io.github.blowingwind05.aurora.model.SunshineAppEntry
import io.github.blowingwind05.aurora.model.TerminalLineItem
import io.github.blowingwind05.aurora.model.TouchInputMode
import io.github.blowingwind05.aurora.model.TransferQueueItem
import io.github.blowingwind05.aurora.model.VideoCodecOption
import io.github.blowingwind05.aurora.model.VkPlanPreset
import io.github.blowingwind05.aurora.model.WallpaperChoice
import io.github.blowingwind05.aurora.network.AuroraTailnetClient
import io.github.blowingwind05.aurora.network.AuroraUpdateChecker
import io.github.blowingwind05.aurora.protocol.AuroraAgentClient
import io.github.blowingwind05.aurora.protocol.AuroraIdentityStore
import io.github.blowingwind05.aurora.protocol.AuroraProtocolClient
import io.github.blowingwind05.aurora.protocol.BitrateSession
import io.github.blowingwind05.aurora.protocol.DesktopCoverCache
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import io.github.blowingwind05.aurora.protocol.DisplaySession
import io.github.blowingwind05.aurora.protocol.DisplayTransport
import io.github.blowingwind05.aurora.protocol.SafetyOption
import io.github.blowingwind05.aurora.protocol.SafetyOwner
import io.github.blowingwind05.aurora.protocol.SafetySession
import io.github.blowingwind05.aurora.protocol.SessionSafetyController
import io.github.blowingwind05.aurora.protocol.SessionSafetyState
import io.github.blowingwind05.aurora.protocol.SessionSafetyTransport
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import io.github.blowingwind05.aurora.core.RoutePolicy
import io.github.blowingwind05.aurora.protocol.PlaybackRoute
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
import java.io.ByteArrayOutputStream
import java.io.File
import java.security.MessageDigest
import java.security.SecureRandom
import java.util.concurrent.atomic.AtomicLong
import kotlin.math.min

class AuroraMobileViewModel(application: Application) : AndroidViewModel(application) {

    private val prefs = application.getSharedPreferences("aurora_mobile_v2_prefs", Context.MODE_PRIVATE)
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
    private var pairingJob: Job? = null
    private var streamLaunchJob: Job? = null
    private var bitrateSession: BitrateSession? = null

    private fun closeBitrateSession() {
        bitrateSession?.close()
        bitrateSession = null
    }
    private var streamEpoch = 0L
    private val privacy = PrivacySession()
    private var privacyJob: Job? = null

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
    private var resumed = false
    private var loginLinkDeadline = 0L
    private var grantJob: Job? = null
    private var grantRenewal: Pair<String, GrantRenewal>? = null
    private var playbackRoutes: PlaybackRoutes? = null
    private var routeJob: Job? = null
    private var handingOff = false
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

    private val _uiState = MutableStateFlow(loadInitialState(application))
    val uiState: StateFlow<AuroraUiState> = _uiState.asStateFlow()

    class DeviceCover(
        private val account: AccountProfile, private val source: AuroraDevice, val bitmap: Bitmap,
    ) {
        fun matches(owner: AccountProfile?, device: AuroraDevice) = owner?.id == account.id &&
            owner.login == account.login && owner.network == account.network && source.id == device.id &&
            source.hostUuid == device.hostUuid && source.serverUuid == device.serverUuid &&
            source.certSha256Hex.equals(device.certSha256Hex, true)
    }

    private val covers = MutableStateFlow<Map<String, DeviceCover>>(emptyMap())
    val deviceCovers = covers.asStateFlow()
    private val coverLock = Mutex()
    private val nextCoverCheck = mutableMapOf<String, Long>()
    private var coverJob: Job? = null

    private fun decodeCover(bytes: ByteArray): Bitmap? {
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
        if (bounds.outMimeType != "image/jpeg" ||
            !AuroraNative.wallpaperValid(bytes, bounds.outWidth, bounds.outHeight)) return null
        val image = BitmapFactory.decodeByteArray(bytes, 0, bytes.size) ?: return null
        return image.takeIf { it.width == bounds.outWidth && it.height == bounds.outHeight }
    }

    private data class CoverTarget(
        val device: AuroraDevice, val uuid: String, val pin: String, val cache: DesktopCoverCache<Bitmap>,
    )

    private suspend fun fetchCover(target: CoverTarget): Bitmap? {
        val (device, uuid, pin, cache) = target
        val routes = mutableListOf<suspend (String) -> ByteArray?>()
        device.lanAddress?.let { host ->
            routes.add { revision ->
                protocolClient.fetchAuroraWallpaper(host, device.httpsPort, pin, uuid, revision)
            }
        }
        device.tailscaleAddress?.let { peer ->
            routes.add { revision ->
                // Keep lease acquisition and cleanup paired even if playback starts during open.
                val lease = withContext(kotlinx.coroutines.NonCancellable) {
                    tailnetClient.openStreamRelay(peer)
                } ?: return@add null
                try {
                    kotlin.coroutines.coroutineContext.ensureActive()
                    protocolClient.fetchAuroraWallpaper("127.0.0.1", lease.localBasePort - 5, pin, uuid, revision)
                } finally {
                    withContext(kotlinx.coroutines.NonCancellable) {
                        tailnetClient.closeStreamLease(lease.leaseId)
                    }
                }
            }
        }
        return cache.refresh(routes)
    }

    private fun refreshCovers() {
        coverJob?.cancel()
        val state = _uiState.value
        val account = state.activeAccount ?: return
        val owner = accountBinding(account) ?: return
        if (!resumed || !state.signedIn || state.currentView != MobileView.Devices || state.activeSession != null ||
            accountAction?.isActive == true || streamLaunchJob?.isActive == true || pairingJob?.isActive == true) return
        val devices = state.devices.associateBy { it.id }
        covers.update { old -> old.filter { (id, cover) -> devices[id]?.let { cover.matches(account, it) } == true } }
        coverJob = viewModelScope.launch(Dispatchers.IO) {
            fun publish(device: AuroraDevice, image: Bitmap) {
                covers.update {
                    ensureActive()
                    it + (device.id to DeviceCover(account, device, image))
                }
            }
            coverLock.withLock {
                val saved = prefs.all.filterKeys { it.startsWith("paired_cert_uuid_") }
                val directory = File(getApplication<Application>().cacheDir, "desktop-covers")
                nextCoverCheck.entries.removeAll { it.value <= SystemClock.elapsedRealtime() }
                val pending = mutableListOf<CoverTarget>()
                // Load all available covers before spending time on any network request.
                for (device in state.devices) {
                    ensureActive()
                    val pin = device.certSha256Hex?.takeIf { AuroraProtocolClient.isCertificatePin(it) } ?: continue
                    // Presence and GameStream UUIDs differ. An address hint must resolve to a saved pin
                    // with a unique server identity, which the HTTPS probe then verifies.
                    val uuid = device.serverUuid ?: saved.entries.singleOrNull {
                        pin.equals(it.value as? String, true)
                    }?.key?.removePrefix("paired_cert_uuid_") ?: continue
                    if (uuid.isBlank() || !pin.equals(saved["paired_cert_uuid_$uuid"] as? String, true)) continue
                    val cache = DesktopCoverCache(directory, owner, uuid, pin, ::decodeCover)
                    val existing = covers.value[device.id]
                    val allowed = device.online && device.canStream && cache.key !in nextCoverCheck
                    if (existing == null || allowed) cache.read()?.let { if (existing == null) publish(device, it) }
                    if (allowed) pending += CoverTarget(device, uuid, pin, cache)
                }
                if (pending.isEmpty() || runCatching { identityStore.loadExisting() }.getOrNull() == null) return@withLock
                for (target in pending) {
                    ensureActive()
                    if (target.cache.key in nextCoverCheck) continue
                    try {
                        fetchCover(target)?.let { publish(target.device, it) }
                    } catch (e: CancellationException) {
                        throw e
                    } catch (_: Exception) {
                        // A failed refresh leaves the old preview or the local preset visible.
                    } finally {
                        nextCoverCheck[target.cache.key] = SystemClock.elapsedRealtime() + AuroraNative.wallpaperLimits[2]
                    }
                }
            }
        }
    }

    private fun loadInitialState(app: Application): AuroraUiState {
        val defaultInput = TouchInputMode.fromLabel(prefs.getString("default_input_mode", null))
        val lowLatencyDecode = prefs.getBoolean("low_latency_hw_decode", true)

        val vkPresets = AuroraVkPlanRepository.loadBuiltInPresets(app)
        val keyboards = AuroraVkPlanRepository.loadKeyboards(app)

        return AuroraUiState(
            defaultInputMode = defaultInput,
            lowLatencyHwDecode = lowLatencyDecode,
            vkPresets = vkPresets,
            keyboardLayouts = keyboards,
            defaultResolution = HostResolutionMode.fromKey(prefs.getString("default_resolution", StreamPreferences.defaultResolution.wireKey)),
            defaultShowStats = prefs.getBoolean("default_show_stats", false),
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

    private fun loadHostProfile(hostKey: String): HostStreamProfile {
        val prefix = "hp_${hostKey}_"
        val defaults = _uiState.value
        val defaultInput = defaults.defaultInputMode
        fun savedInt(key: String) = if (prefs.contains(prefix + key)) prefs.getInt(prefix + key, 0) else null
        return HostStreamProfile(
            hostKey = hostKey,
            resolutionMode = HostResolutionMode.fromKey(prefs.getString("${prefix}res", defaults.defaultResolution.wireKey)),
            fps = StreamPreferences.restoreFps(savedInt("fps")),
            bitrateOverrideKbps = savedInt("bitrate_kbps")?.coerceIn(StreamPreferences.bitrateRange),
            codec = VideoCodecOption.fromBadgeOrLabel(prefs.getString("${prefix}codec", StreamPreferences.defaultCodec.badge)),
            hdrEnabled = prefs.getBoolean("${prefix}hdr", StreamPreferences.defaultHdr),
            yuv444Enabled = prefs.getBoolean("${prefix}yuv444", false),
            playAudioOnPhone = prefs.getBoolean("${prefix}phone_audio", true),
            streamVolumePercent = prefs.getInt("${prefix}volume_percent", 80).coerceIn(0, 100),
            muteHostSpeakers = prefs.getBoolean("${prefix}mute_host", false),
            inputMode = TouchInputMode.fromLabel(prefs.getString("${prefix}input", defaultInput.label)),
            activeVkPresetId = prefs.getString("${prefix}vk", "fps-pro") ?: "fps-pro",
            showCornerStats = prefs.getBoolean("${prefix}stats", defaults.defaultShowStats),
        )
    }

    private fun saveHostProfile(profile: HostStreamProfile) {
        val prefix = "hp_${profile.hostKey}_"
        prefs.edit()
            .putString("${prefix}res", profile.resolutionMode.wireKey)
            .putInt("${prefix}fps", profile.fps)
            .also { editor -> profile.bitrateOverrideKbps?.let { editor.putInt("${prefix}bitrate_kbps", it) } }
            .putInt("${prefix}volume_percent", profile.streamVolumePercent)
            .putString("${prefix}codec", profile.codec.badge)
            .putBoolean("${prefix}hdr", profile.hdrEnabled)
            .putBoolean("${prefix}yuv444", profile.yuv444Enabled)
            .putBoolean("${prefix}phone_audio", profile.playAudioOnPhone)
            .putBoolean("${prefix}mute_host", profile.muteHostSpeakers)
            .putString("${prefix}input", profile.inputMode.label)
            .putString("${prefix}vk", profile.activeVkPresetId)
            .putBoolean("${prefix}stats", profile.showCornerStats)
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
        if (!view.enabled) return
        if (view != MobileView.Devices) coverJob?.cancel()
        _uiState.update { state ->
            state.copy(
                selectedDeviceId = deviceId ?: state.selectedDeviceId,
                currentView = view,
                activeSheet = null,
                toastMessage = null,
            )
        }
        when (view) {
            MobileView.Devices -> refreshCovers()
            MobileView.Terminal -> connectOrResumeTerminal()
            MobileView.PortForward -> refreshPortForwards()
            MobileView.FileHub -> refreshRemoteFiles()
            else -> Unit
        }
    }

    fun openSheet(kind: SheetKind, deviceId: String? = null) {
        settingsRevision++
        _uiState.update { state ->
            val targetDevice = deviceId ?: state.selectedDeviceId
            state.copy(
                selectedDeviceId = targetDevice,
                activeSheet = kind,
                unlockEnableAfterSave = false,
                draftWallpaper = if (kind == SheetKind.Screensaver) state.savedWallpaper else state.draftWallpaper,
            )
        }
        if (kind == SheetKind.DeviceApps) {
            val dev = _uiState.value.selectedDevice
            if (dev != null && dev.online) {
                refreshDeviceApps(dev)
            }
        }
    }

    fun closeSheet() {
        val wasPairing = _uiState.value.activeSheet == SheetKind.PinPairing
        if (wasPairing) {
            pairingJob?.cancel()
            pairingJob = null
            streamLaunchJob?.cancel()
            streamLaunchJob = null
        }
        _uiState.update {
            it.copy(
                activeSheet = null,
                activePairingPin = null,
                activePairingHostName = null,
            )
        }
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

    fun refreshDevices() {
        if (_uiState.value.devicesRefreshing) return
        _uiState.update { it.copy(devicesRefreshing = true) }
        observeAccount()
    }

    fun refreshAccountStatus() {
        _uiState.update { it.copy(accountRefreshing = true) }
        observeAccount()
    }

    private suspend fun probeHostDevice(
        ip: String,
        fallbackName: String = ip,
        fallbackPlatform: String = "windows",
        fallbackUuid: String? = null,
        wallpaperIdx: Int = 0,
    ): AuroraDevice? {
        val info = protocolClient.probeServerInfo(ip)
        val resolvedUuid = info?.uniqueId ?: fallbackUuid ?: "host-$ip"
        val pin = savedCertFor(resolvedUuid, ip)
        val agentCaps = pin?.let { agentClient.queryCapabilities(AuroraAgentClient.Endpoint(ip, it)) }
        if (info == null && agentCaps == null) return null
        val hostName = info?.hostname?.takeIf { it.isNotBlank() }
            ?: agentCaps?.hostname?.takeIf { it.isNotBlank() }
            ?: fallbackName
        val platform = agentCaps?.os?.takeIf { it.isNotBlank() } ?: fallbackPlatform
        val wallpapers = WallpaperChoice.BuiltInPresets
        val wpId = wallpapers[wallpaperIdx % wallpapers.size].id
        val displays = agentCaps?.displays?.takeIf { it.isNotEmpty() }?.mapIndexed { dIdx, d ->
            RemoteDisplay(
                id = d.id,
                name = d.name,
                width = d.width,
                height = d.height,
                refreshRate = d.refreshRate,
                wallpaperId = wallpapers[(wallpaperIdx + dIdx) % wallpapers.size].id,
                isVirtual = d.virtual,
            )
        } ?: listOf(
            RemoteDisplay(
                id = "primary",
                name = "主显示器",
                width = info?.displayWidth ?: 1920,
                height = info?.displayHeight ?: 1080,
                refreshRate = 60.0,
                wallpaperId = wpId,
            )
        )

        return AuroraDevice(
            id = "host-$resolvedUuid",
            name = hostName,
            platform = platform,
            online = true,
            canStream = info != null,
            lanAddress = ip,
            httpPort = info?.httpPort ?: AuroraNative.GAMESTREAM_HTTP_PORT,
            httpsPort = info?.httpsPort ?: AuroraNative.GAMESTREAM_HTTPS_PORT,
            macAddress = info?.macAddress,
            hostUuid = resolvedUuid,
            serverUuid = info?.uniqueId,
            certSha256Hex = pin,
            serverCodecModeSupport = info?.serverCodecModeSupport ?: 0x0001,
            rttMs = info?.rttMs,
            supportsPrivacy = info?.supportsSessionPrivacy == true,
            supportsVirtualDisplay = info?.supportsSessionDisplays == true,
            supportsCustomScreensaver = info?.supportsSessionPrivacy == true,
            wallpaperId = wpId,
            displays = displays,
        ).withCapabilities(agentCaps)
    }

    private suspend fun discoverDevices(status: AuroraTailnetClient.TailnetStatusSnapshot?, silent: Boolean) {
        val lanHits = protocolClient.scanLanPresence(timeoutMs = 700)
        val devices = mutableListOf<AuroraDevice>()
        val candidates = mutableListOf<AuroraNative.PresenceCandidate>()
        fun collect(device: AuroraDevice, presence: String? = null, mesh: Boolean = false) {
            devices += device
            val key = presence?.let { "presence:${it.lowercase()}" } ?: "host:${device.hostUuid.lowercase()}"
            // Presence IDs and the serverinfo UUID belong to different namespaces.
            val server = device.hostUuid.takeIf { presence == null || (!mesh && device.canStream) }
            candidates += AuroraNative.PresenceCandidate(key, server, mesh, device.online, device.canStream)
        }
        val profilesMap = HashMap(_uiState.value.hostProfiles)

        // 1. Real LAN UDP 48988 presence hosts
        for ((idx, hit) in lanHits.withIndex()) {
            val dev = probeHostDevice(
                ip = hit.address,
                fallbackName = hit.name,
                fallbackPlatform = hit.platform.ifBlank { "windows" },
                fallbackUuid = hit.presenceUuid,
                wallpaperIdx = idx,
            ) ?: AuroraDevice(
                id = "lan-${hit.presenceUuid}",
                name = hit.name,
                platform = hit.platform.ifBlank { "windows" },
                online = true,
                canStream = false,
                lanAddress = hit.address,
                hostUuid = hit.presenceUuid,
                certSha256Hex = savedCertFor(hit.presenceUuid, hit.address),
                wallpaperId = WallpaperChoice.BuiltInPresets[idx % WallpaperChoice.BuiltInPresets.size].id,
            )
            collect(dev, hit.presenceUuid)
        }

        if (status?.running == true) {
            for ((idx, peer) in status.peers.withIndex()) {
                if (!peer.online) continue
                val nonce = ByteArray(16).also { random.nextBytes(it) }
                val request = AuroraNative.encodePresenceRequest(nonce)
                val reply = tailnetClient.probePeerPresence(peer.id, peer.ipv4, request) ?: continue
                val hit = AuroraNative.decodePresenceReply(reply, request, "", peer.ipv4) ?: continue
                // Mesh opens its stream relay only on demand. Preserve the existing
                // hosting signal for that entry without treating peer.online as a reply.
                val device = AuroraDevice(
                    id = peer.id,
                    name = hit.name,
                    platform = hit.platform,
                    online = true,
                    canStream = hit.hosting,
                    tailscaleAddress = peer.ipv4,
                    tailnetPeerId = peer.id,
                    hostUuid = hit.uuid,
                    certSha256Hex = savedCertFor(hit.uuid, peer.ipv4),
                    wallpaperId = WallpaperChoice.BuiltInPresets[(devices.size + idx) % WallpaperChoice.BuiltInPresets.size].id,
                )
                collect(device, hit.uuid, mesh = true)
            }
        }

        val finalDevices = AuroraNative.mergePresence(candidates).map { row ->
            val device = mergedDevice(devices, candidates, row)
            val pk = hostProfileKey(device)
            if (!profilesMap.containsKey(pk)) profilesMap[pk] = loadHostProfile(pk)
            if (row.lan < 0) device.withCapabilities(companionCapabilities(device)) else device
        }
        _uiState.update { state ->
            val nextSelected = state.selectedDeviceId.takeIf { sel -> finalDevices.any { it.id == sel } }
                ?: finalDevices.firstOrNull()?.id.orEmpty()
            state.copy(
                devices = finalDevices,
                hostProfiles = profilesMap,
                deviceUnlockPreferences = finalDevices.associate { it.id to unlockPreferences(it, state.activeAccount) },
                selectedDeviceId = nextSelected,
            )
        }
        refreshCovers()
        if (!silent) {
            showToast(if (finalDevices.isEmpty()) "未发现在线电脑" else "已发现 ${finalDevices.count { it.online }} 台在线电脑")
        }
    }

    private fun refreshDeviceApps(device: AuroraDevice) {
        viewModelScope.launch {
            val host = device.lanAddress ?: device.tailscaleAddress ?: return@launch
            val cert = device.certSha256Hex ?: savedCertFor(device.hostUuid, host) ?: return@launch
            val remoteApps = protocolClient.queryAppList(host, httpsPort = device.httpsPort, expectedCertSha256Hex = cert) ?: return@launch
            if (remoteApps.isNotEmpty()) {
                val mapped = remoteApps.map {
                    SunshineAppEntry(
                        id = it.id,
                        title = it.title,
                        subtitle = if (it.isDesktop) "远程控制完整桌面" else "独立应用采集",
                        isDesktop = it.isDesktop,
                        hdrSupported = it.isHdrSupported,
                    )
                }
                _uiState.update { st ->
                    st.copy(devices = st.devices.map { d -> if (d.id == device.id) d.copy(apps = mapped) else d })
                }
            }
        }
    }

    // =========================================================================
    // Tailscale Account Management (Zero Mock Accounts)
    // =========================================================================

    fun onAppResumed() {
        resumed = true
        refreshClipboard()
        observeAccount()
    }

    fun onAppPaused() {
        coverJob?.cancel()
        resumed = false
        stopClipboard()
        accountObserver?.cancel()
        discoveryJob?.cancel()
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
            var previous: AuroraTailnetClient.TailnetStatusSnapshot? = null
            var first = true
            var lastDiscovery = 0L
            while (true) {
                val status = tailnetClient.readStatus()
                if (status != null) {
                    val running = status.running
                    val profiles = status.profiles.map { it.copy(connected = running && it.id == status.activeId) }
                    val active = profiles.firstOrNull { it.id == status.activeId }
                    val changedAccount = accountBinding(_uiState.value.activeAccount) != accountBinding(active)
                    if (changedAccount || _uiState.value.signedIn != running) {
                        if (changedAccount) grantJob?.cancel()
                        // Temporary loss of Tailnet must not end healthy LAN playback.
                        if (_uiState.value.activeSession != null &&
                            (handingOff || (active != null && changedAccount))) {
                            closeStream(finish = false)
                        } else if (changedAccount) {
                            stopUnlockMonitor()
                        }
                        invalidateClipboard()
                        coverJob?.cancel()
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
                            accounts = profiles,
                            activeAccount = active,
                            hostProfiles = if (changedAccount) emptyMap() else state.hostProfiles,
                            deviceUnlockPreferences = if (changedAccount) emptyMap() else state.deviceUnlockPreferences,
                            activeSession = if (changedAccount) state.activeSession?.let {
                                it.copy(hostProfile = it.hostProfile.copy(autoUnlockEnabled = false, hasSavedPassword = false),
                                    remoteLocked = false)
                            } else state.activeSession,
                            activeSheet = if (changedAccount && state.activeSheet == SheetKind.UnlockPassword) null else state.activeSheet,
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
                    _uiState.update { it.copy(accountRefreshing = false) }
                }
                val now = SystemClock.elapsedRealtime()
                val refreshLan = now - lastDiscovery >= 30_000L && discoveryJob?.isActive != true &&
                    _uiState.value.activeSession == null && streamLaunchJob?.isActive != true && pairingJob?.isActive != true
                if (first || refreshLan || (status != null && (previous == null || previous.activeId != status.activeId ||
                        previous.running != status.running || previous.peers != status.peers))) {
                    lastDiscovery = now
                    discoveryJob?.cancel()
                    val silent = !_uiState.value.devicesRefreshing
                    discoveryJob = viewModelScope.launch {
                        discoverDevices(status ?: previous, silent)
                        _uiState.update { it.copy(devicesRefreshing = false) }
                    }
                }
                first = false
                if (status != null) previous = status
                delay(if (status == null || status.nodeState == AuroraNative.NODE_STARTING ||
                    status.nodeState == AuroraNative.NODE_APPROVAL ||
                    loginLinkDeadline != 0L || status.authUrl.isNotEmpty()) 1_000L else 15_000L)
            }
        }
    }

    private fun changeAccount(expectLogin: Boolean = false, operation: suspend () -> Unit) {
        if (accountAction?.isActive == true) return
        if (_uiState.value.activeSession != null) closeStream(finish = false)
        streamLaunchJob?.cancel()
        invalidateClipboard()
        coverJob?.cancel()
        covers.value = emptyMap()
        pendingSwitch = null
        accountObserver?.cancel()
        discoveryJob?.cancel()
        loginLinkDeadline = 0L
        _uiState.update { it.copy(browserLoginUrl = null, authUrlPending = null, signingInTailscale = expectLogin, activeSheet = null) }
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
        changeAccount {
            tailnetClient.logout()
            clearAccountDevices()
            showToast("已退出 Tailscale 登录")
        }
    }

    fun switchAccount(target: AccountProfile) {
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
        prefs.edit().putString("default_input_mode", mode.label).apply()
        _uiState.update { it.copy(defaultInputMode = mode) }
    }

    fun setDefaultResolution(mode: HostResolutionMode) {
        prefs.edit().putString("default_resolution", mode.wireKey).apply()
        _uiState.update { it.copy(defaultResolution = mode) }
    }

    fun setDefaultShowStats(enabled: Boolean) {
        prefs.edit().putBoolean("default_show_stats", enabled).apply()
        _uiState.update { it.copy(defaultShowStats = enabled) }
    }

    fun setLowLatencyHwDecode(enabled: Boolean) {
        prefs.edit().putBoolean("low_latency_hw_decode", enabled).apply()
        _uiState.update { it.copy(lowLatencyHwDecode = enabled) }
    }

    fun checkUpdates() {
        if (_uiState.value.checkingUpdate) return
        _uiState.update { it.copy(checkingUpdate = true) }
        viewModelScope.launch {
            val message = try {
                AuroraUpdateChecker.checkLatestRelease(BuildConfig.VERSION_NAME)
            } finally {
                _uiState.update { it.copy(checkingUpdate = false) }
            }
            showToast(message)
        }
    }

    fun updateHostVideoConfig(
        source: ActiveStreamSession,
        screenWidth: Int,
        screenHeight: Int,
        resolutionMode: HostResolutionMode? = null,
        fps: Int? = null,
        codec: VideoCodecOption? = null,
        hdrEnabled: Boolean? = null,
        yuv444Enabled: Boolean? = null,
        muteHostSpeakers: Boolean? = null,
    ) {
        if (handingOff) return
        settingsRevision++
        val sess = _uiState.value.activeSession ?: return
        if (source.streamEpoch != sess.streamEpoch) return
        val cur = sess.hostProfile
        if (resolutionMode != null) {
            displaySession?.resize(source, resolutionMode, screenWidth, screenHeight)
            return
        }
        if (fps != null) {
            displaySession?.request(source, "cadence", fps = fps)
            return
        }
        val updated = cur.copy(
            codec = codec ?: cur.codec,
            hdrEnabled = hdrEnabled ?: cur.hdrEnabled,
            yuv444Enabled = yuv444Enabled ?: cur.yuv444Enabled,
            muteHostSpeakers = muteHostSpeakers ?: cur.muteHostSpeakers,
        )
        saveHostProfile(updated)
        // Re-negotiate active stream cleanly with the host's new parameters
        restartActiveStreamWithProfile(updated)
    }

    fun updateHostBitrateKbps(kbps: Int) {
        if (handingOff) return
        val controller = bitrateSession ?: return
        val sess = _uiState.value.activeSession ?: return
        if (sess.watchOnly || !streamEngine.sessionRunning || sess.streamEpoch != streamEpoch) return
        val target = AuroraNative.ratePreview(sess.metrics.bitrateKbps, sess.pendingBitrateKbps ?: 0, kbps)
        if (target == 0) return
        settingsRevision++
        _uiState.update { it.copy(activeSession = it.activeSession?.copy(pendingBitrateKbps = target)) }
        controller.adjust(target) { current, applied ->
            if (applied != null) saveHostProfile(current.hostProfile.copy(bitrateOverrideKbps = applied))
            _uiState.update { it.copy(activeSession = it.activeSession?.copy(pendingBitrateKbps = null)) }
            if (applied == null) {
                showToast("远端未确认码率，已恢复原设置")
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

    fun updateHostVolume(percent: Int) {
        settingsRevision++
        val profile = _uiState.value.activeSession?.hostProfile ?: return
        val clamped = percent.coerceIn(0, 100)
        if (!profile.playAudioOnPhone || profile.streamVolumePercent == clamped) return
        streamEngine.setStreamVolume(clamped)
        saveHostProfile(profile.copy(streamVolumePercent = clamped))
    }

    fun updateHostCornerStats(enabled: Boolean) {
        settingsRevision++
        val sess = _uiState.value.activeSession ?: return
        saveHostProfile(sess.hostProfile.copy(showCornerStats = enabled))
    }

    // =========================================================================
    // Real Moonlight + Bundled Sunshine Stream Lifecycle
    // =========================================================================

    private data class LaunchRoute(
        val host: String, val peer: String, val relayPort: Int,
        val info: AuroraProtocolClient.ServerInfoSnapshot,
    )

    private suspend fun probeLaunchRoute(device: AuroraDevice): LaunchRoute? {
        val lan = device.lanAddress
        val mesh = device.tailscaleAddress
        // A presence UUID is not the GameStream server UUID.
        val knownId = device.serverUuid?.takeIf { it.isNotBlank() }
        for (index in 0..1) {
            kotlin.coroutines.coroutineContext.ensureActive()
            val kind = AuroraNative.initialRoute(lan != null, mesh != null, index)
            val peer = when (kind) {
                1 -> lan
                2 -> mesh
                else -> null
            } ?: break
            val lease = if (kind == 2) tailnetClient.openStreamRelay(peer) ?: continue else null
            var transferred = false
            try {
                val host = if (lease == null) peer else "127.0.0.1"
                val port = lease?.localBasePort ?: device.httpPort
                val info = protocolClient.probeServerInfo(host, httpPort = port) ?: continue
                kotlin.coroutines.coroutineContext.ensureActive()
                if (knownId != null && !info.uniqueId.equals(knownId, ignoreCase = true)) continue
                val effective = if (lease == null) info else info.copy(httpPort = port, httpsPort = port - 5)
                if (lease != null) activeRelayLease = lease.leaseId
                transferred = true
                return LaunchRoute(host, peer, lease?.localBasePort ?: 0, effective)
            } finally {
                if (lease != null && !transferred) withContext(kotlinx.coroutines.NonCancellable) {
                    tailnetClient.closeStreamLease(lease.leaseId)
                }
            }
        }
        return null
    }

    fun enterStream(
        device: AuroraDevice,
        watchOnly: Boolean = false,
        appEntry: SunshineAppEntry? = null,
        screenLandscapeW: Int = 2400,
        screenLandscapeH: Int = 1080,
    ) {
        if (!device.online) {
            showToast("电脑当前不在线")
            return
        }
        if (handingOff) return
        cancelRoutes()
        grantRenewal = null
        streamLaunchJob?.cancel()
        pairingJob?.cancel()
        activeRelayLease?.let { tailnetClient.releaseViewModelLeases(null, it) }
        activeRelayLease = null

        coverJob?.cancel()
        streamLaunchJob = viewModelScope.launch {
            val account = accountBinding(_uiState.value.activeAccount)
            val route = probeLaunchRoute(device)
            if (route == null) {
                showToast("无法连接到「${device.name}」的串流服务")
                return@launch
            }
            val (targetHost, peerAddress, relayBasePort, probed) = route
            val resolvedUuid = probed.uniqueId
            fun abortAuthorization() {
                if (relayBasePort > 0) {
                    activeRelayLease?.let { tailnetClient.releaseViewModelLeases(null, it) }
                    activeRelayLease = null
                }
                showToast("无法验证已绑定的主机，请检查组网账号和设备授权后重试")
            }
            val stored = savedCertFor(resolvedUuid, null)
            val savedPin = device.certSha256Hex ?: stored ?: savedCertFor(null, peerAddress)
            if (stored != null && !stored.equals(savedPin, true)) {
                abortAuthorization()
                return@launch
            }
            val identity = withContext(Dispatchers.IO) {
                if (savedPin != null) identityStore.loadExisting() else identityStore.loadOrCreate()
            } ?: run {
                abortAuthorization()
                return@launch
            }
            var certHex = savedPin
            var publicCandidates = listOfNotNull(device.publicIpv6).takeIf {
                device.serverUuid.equals(resolvedUuid, true) && device.certSha256Hex != null
            }.orEmpty()
            var effectiveProbed = probed

            // Verify existing mTLS authorization & pull HTTPS-only display dimensions + MAC
            if (!certHex.isNullOrBlank()) {
                var pinMismatch = false
                val pairedInfo = protocolClient.probePairedServerInfo(
                    host = targetHost,
                    httpsPort = probed.httpsPort,
                    expectedCertSha256Hex = certHex,
                    httpPortFallback = probed.httpPort,
                    boundIdentity = identity,
                    onPinMismatch = { pinMismatch = true },
                )
                if (pinMismatch || (pairedInfo != null && !pairedInfo.uniqueId.equals(resolvedUuid, true))) {
                    abortAuthorization()
                    return@launch
                }
                if (pairedInfo?.paired == true) {
                    effectiveProbed = pairedInfo
                } else {
                    certHex = null
                }
            }

            // Media may already be on LAN. AUTH/1 always uses the independently
            // authenticated mesh peer and confirms via the selected HTTPS endpoint.
            val peer = GrantPeer.from(device, account)
            if (certHex == null && peer != null && (savedPin != null || relayBasePort > 0)) {
                fun current() = _uiState.value.let { state ->
                    state.signedIn && accountBinding(state.activeAccount) == peer.account &&
                        identityStore.loadExisting() === identity && savedCertFor(resolvedUuid, null) == stored
                }
                val grant = requestGrant(tailnetClient, protocolClient, random, peer, identity, resolvedUuid,
                    savedPin, targetHost, probed.httpsPort, probed.httpPort, ::current)
                if (grant is GrantResult.Verified && current()) {
                    certHex = grant.pin
                    publicCandidates = grant.addresses
                    effectiveProbed = grant.info
                    persistPairedCert(grant.info.uniqueId, peerAddress, grant.pin)
                    val marker = peer.marker(resolvedUuid, grant.pin, identity.certificateSha256)
                    prefs.edit().putBoolean(marker, true).apply()
                    grantRenewal = marker to GrantRenewal().apply { record(grant, SystemClock.elapsedRealtime()) }
                } else if (grant == GrantResult.Stop || !current()) {
                    abortAuthorization()
                    return@launch
                }
            }
            // An expired grant, refused request or stale pin is never consent to pair again.
            if (savedPin != null && certHex == null) {
                abortAuthorization()
                return@launch
            }

            // Portable hosts also support interactive PIN pairing.
            if (certHex.isNullOrBlank()) {
                val autoPin = "%04d".format(random.nextInt(9000) + 1000)
                _uiState.update { cur ->
                    cur.copy(
                        selectedDeviceId = device.id,
                        activeSheet = SheetKind.PinPairing,
                        activePairingPin = autoPin,
                        activePairingHostName = probed.hostname.ifBlank { device.name },
                    )
                }
                val pairDeferred = viewModelScope.launch {
                    val newlyPaired = protocolClient.pairGameStream(
                        host = targetHost,
                        httpPort = probed.httpPort,
                        httpsPort = probed.httpsPort,
                        pin4 = autoPin,
                    )
                    if (newlyPaired.isNullOrBlank()) {
                        _uiState.update { cur ->
                            if (cur.activeSheet == SheetKind.PinPairing) {
                                cur.copy(activeSheet = null, activePairingPin = null, activePairingHostName = null)
                            } else cur
                        }
                        showToast("配对未完成，请核对电脑端 Aurora 设置页输入的 4 位 PIN 码")
                        return@launch
                    }
                    val verifiedInfo = protocolClient.probePairedServerInfo(
                        host = targetHost,
                        httpsPort = probed.httpsPort,
                        expectedCertSha256Hex = newlyPaired,
                        httpPortFallback = probed.httpPort,
                    )
                    if (verifiedInfo?.paired != true || !verifiedInfo.uniqueId.equals(resolvedUuid, ignoreCase = true)) {
                        closeSheet()
                        showToast("主机身份或配对状态未通过验证")
                        return@launch
                    }
                    persistPairedCert(resolvedUuid, peerAddress, newlyPaired)
                    if (relayBasePort == 0 && !verifiedInfo.macAddress.isNullOrBlank() && device.lanAddress != null) {
                        prefs.edit().putString("host_mac_${device.lanAddress}", verifiedInfo.macAddress).apply()
                    }
                    val updatedDevice = device.withCapabilities(null).copy(
                        publicIpv6 = null,
                        name = verifiedInfo.hostname.ifBlank { device.name },
                        hostUuid = resolvedUuid,
                        httpPort = if (relayBasePort > 0) device.httpPort else verifiedInfo.httpPort,
                        httpsPort = if (relayBasePort > 0) device.httpsPort else verifiedInfo.httpsPort,
                        macAddress = verifiedInfo.macAddress ?: device.macAddress,
                        certSha256Hex = newlyPaired,
                        serverCodecModeSupport = verifiedInfo.serverCodecModeSupport,
                        rttMs = verifiedInfo.rttMs,
                    )
                    _uiState.update { cur ->
                        cur.copy(
                            devices = cur.devices.map { if (it.id == device.id) updatedDevice else it },
                            activeSheet = null,
                            activePairingPin = null,
                            activePairingHostName = null,
                        )
                    }
                    showToast("配对成功，正在连接桌面…")
                    startPairedStreamSession(
                        device = updatedDevice,
                        targetHost = targetHost,
                        httpsPort = verifiedInfo.httpsPort,
                        relayBasePort = relayBasePort,
                        probed = verifiedInfo,
                        certHex = newlyPaired,
                        watchOnly = watchOnly,
                        requestedApp = appEntry,
                        screenLandscapeW = screenLandscapeW,
                        screenLandscapeH = screenLandscapeH,
                    )
                }
                pairingJob = pairDeferred
                return@launch
            }

            if (relayBasePort == 0 && !effectiveProbed.macAddress.isNullOrBlank() && device.lanAddress != null) {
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
            startPairedStreamSession(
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
        }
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

        val remoteApps = protocolClient.queryAppList(targetHost, httpsPort, certHex).orEmpty()
        val mappedApps = if (remoteApps.isNotEmpty()) {
            remoteApps.map {
                SunshineAppEntry(
                    id = it.id,
                    title = it.title,
                    subtitle = if (it.isDesktop) "完整桌面远控" else "应用采集",
                    isDesktop = it.isDesktop,
                    hdrSupported = it.isHdrSupported,
                )
            }
        } else {
            device.apps
        }
        val targetApp = requestedApp?.let { req ->
            mappedApps.firstOrNull { it.id == req.id || (req.isDesktop && it.isDesktop) } ?: req
        } ?: mappedApps.firstOrNull { it.isDesktop } ?: mappedApps.first()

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
            apps = mappedApps,
            supportsPower = if (device.agentAvailable) device.supportsPower else probed.supportsPower,
            supportsPrivacy = probed.supportsSessionPrivacy,
            supportsCustomScreensaver = probed.supportsSessionPrivacy,
        )
        val profileKey = hostProfileKey(enrichedDevice)
        val hostProfile = withUnlockProfile(loadHostProfile(profileKey), enrichedDevice)
        val savedId = prefs.getString("hp_${profileKey}_wallpaper", null)
        val wallpaper = WallpaperChoice.BuiltInPresets.firstOrNull { it.id == savedId } ?: WallpaperChoice.Default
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

        val (av1, hevc) = AuroraStreamEngine.detectHardwareCodecs()
        val video = AuroraNative.videoPlan(hostProfile.codec.coreCode, probed.serverCodecModeSupport,
            av1, hevc, hostProfile.hdrEnabled, hostProfile.yuv444Enabled)
        streamEngine.prepareVideo(video)
        val effectiveHdr = video.hdr
        val effectiveYuv444 = video.yuv444
        val chosenCodecBadge = VideoCodecOption.entries.first { it.coreCode == video.codec }.badge
        streamEngine.setStreamVolume(hostProfile.streamVolumePercent)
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
                draftWallpaper = wallpaper,
                savingWallpaper = false,
                activeSession = initialSession,
                currentView = MobileView.Stream,
                activeSheet = null,
            )
        }

        // Do not delay playback while the authenticated companion advertises its tools.
        refreshPairedCapabilities(enrichedDevice, probed.supportsPower)

        val launch = protocolClient.launchOrResumeApp(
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
            _uiState.update { cur ->
                val s = cur.activeSession ?: return@update cur
                cur.copy(activeSession = s.copy(connectionError = "主机未能启动桌面采集会话，请检查电脑端 Sunshine 状态"))
            }
            return
        }

        streamEngine.startRealMoonlightConnection(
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
            remoteStream = routeKind != RouteKindLabel.LanDirect,
        )
        bindStreamControls(initialSession, identity, owner, launch, safety, continuing != null)
        if (probed.paired) monitorPlayback(initialSession, identity, owner, video, device.lanAddress, publicCandidates)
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
        renewStreamGrant(session, identity, owner, ::currentStream)
        if (session.metrics.routeKind == RouteKindLabel.TailnetRelay) activeRelayLease?.let { lease ->
            pathJob = viewModelScope.launch {
                sampleStreamPath(lease, current = { activeRelayLease == lease && currentStream() != null },
                    query = tailnetClient::streamPath, clock = SystemClock::elapsedRealtime,
                    observe = { raw, start, now -> AuroraNative.pathLabel(raw, start, now) })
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
            publish = { next -> _uiState.update { state ->
                if (state.activeSession?.streamEpoch == epoch) state.copy(activeSession = next) else state
            } },
            confirm = { fps ->
                streamEngine.confirmCadence(fps)
                _uiState.value.activeSession?.let { saveHostProfile(it.hostProfile.copy(fps = fps)) }
            },
            present = streamEngine::armDisplaySwitchBarrier,
            prepareResize = streamEngine::prepareResize,
            armResize = streamEngine::armResize,
            finishResize = streamEngine::finishResize,
            saveResolution = { mode ->
                currentStream()?.let { saveHostProfile(it.hostProfile.copy(resolutionMode = mode)) }
            },
            notice = { showToast(it) },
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
                scope = viewModelScope,
                post = { query ->
                    if (!current() && query != "session=${safety.id}&action=finish") {
                        throw CancellationException("Safety transport replaced")
                    }
                    channel.post(query)
                },
                publish = { next ->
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
                if (recovery && (!streamEngine.lostPlaybackTransport || recoveredEpoch == epoch)) return@launch
                if (!ready(recovery)) {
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
                if (winner == null) {
                    if (stable()) return@launch
                    continue
                }
                val weak = if (recovery) -1L else RoutePolicy.weakMs()
                val before = _uiState.value.activeSession ?: return@launch
                val safety = safetyController?.session
                if (safety?.id != before.safetySessionId || (safety != null && safety.owner != owner)) return@launch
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
                        ready = { stable() && routes.stillAdvertised(winner) && (weak < 0 || RoutePolicy.weakMs() >= weak) },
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
                                handingOff = true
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
                            val launch = protocolClient.launchOrResumeApp(
                                target.host, target.port, owner.pin, before.activeApp.id,
                                m.width, m.height, m.fps, video.hdr, video.yuv444,
                                muteHostSpeakers = before.hostProfile.muteHostSpeakers,
                                resume = true, safetySessionId = safety?.id,
                            )
                            if (launch == null || !current()) null else {
                                transportStarted = true
                                streamEngine.startRealMoonlightConnection(
                                    target.host, launch.sessionUrl0, snapshot.appVersion,
                                    snapshot.serverCodecModeSupport, target.relayPort, m.width, m.height,
                                    m.fps, m.bitrateKbps, video, watchOnly = before.watchOnly,
                                    riAesKey16 = launch.riKey16, riAesIv16 = launch.riIv16,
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
                                metrics = before.metrics.copy(routeKind = target.label, rttMs = requireNotNull(info).rttMs),
                            )
                            _uiState.update { it.copy(activeSession = next) }
                            handingOff = false
                            bindStreamControls(next, identity, owner, launch, safety, continuing = true)
                            refreshClipboard()
                        },
                        failed = {
                            _uiState.update { it.copy(activeSession = it.activeSession?.copy(
                                connectionError = "换路失败，未能恢复原串流")) }
                        },
                    )
                } finally {
                    if (epoch == streamEpoch) handingOff = false
                }
            }
        }
    }

    fun updateSessionSafety(sessionId: String?, option: SafetyOption, value: Int) {
        if (handingOff) return
        settingsRevision++
        val active = _uiState.value.activeSession ?: return
        val controller = safetyController ?: return
        if (active.watchOnly || sessionId != active.safetySessionId || sessionId != controller.session.id ||
            controller.session.owner.account != _uiState.value.activeAccount?.id.orEmpty()) return
        controller.change(option, value)
    }

    private fun restartActiveStreamWithProfile(updatedProfile: HostStreamProfile) {
        val sess = _uiState.value.activeSession ?: return
        val previous = safetyController?.takeIf { it.session.id == sess.safetySessionId }
        if (previous != null) {
            // A quality change replaces only the transport. Keep the verified endpoint and relay lease.
            val pin = previous.session.owner.pin
            streamLaunchJob?.cancel()
            streamLaunchJob = viewModelScope.launch {
                val info = protocolClient.probePairedServerInfo(sess.controlHost, sess.controlPort, pin)
                if (info?.paired != true || info.uniqueId != previous.session.owner.uuid ||
                    info.currentGame != sess.activeApp.id || safetyController !== previous ||
                    previous.session.owner.account != _uiState.value.activeAccount?.id.orEmpty()) {
                    showToast("无法确认当前会话，未重新连接")
                    return@launch
                }
                previous.retire()
                stopUnlockMonitor()
                closeBitrateSession()
                displaySession?.close()
                streamEngine.stopSession()
                val relay = if (sess.metrics.routeKind == RouteKindLabel.TailnetRelay) sess.controlPort + 5 else 0
                startPairedStreamSession(
                    sess.device, sess.controlHost, sess.controlPort, relay, info, pin, sess.watchOnly,
                    sess.activeApp, sess.metrics.width, sess.metrics.height, continuing = previous.session,
                    publicCandidates = playbackRoutes?.public ?: listOfNotNull(sess.device.publicIpv6),
                    routeKind = sess.metrics.routeKind,
                )
            }
            return
        }
        closeBitrateSession()
        displaySession?.close()
        stopUnlockMonitor()
        streamEngine.stopSession()
        enterStream(
            device = sess.device,
            watchOnly = sess.watchOnly,
            appEntry = sess.activeApp,
        )
        showToast("正在按新参数重新协商画面…")
    }

    fun disconnectStream() = closeStream(finish = true)

    private fun closeStream(finish: Boolean) {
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
                        showToast("被控端未确认立即结束，声音恢复和锁屏状态未知")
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
                savingWallpaper = false,
                activeSheet = null,
                currentView = MobileView.Devices,
            )
        }
        refreshCovers()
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

    fun setPrivacyMode(mode: PrivacyProtectionMode) = requestPrivacy(mode.protocolMode)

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
        if (ticket == 0L) return
        privacyJob?.cancel()
        _uiState.update { it.copy(activeSession = session.copy(privacyBusy = true)) }
        privacyJob = viewModelScope.launch {
            val reply = protocolClient.sendAuroraPrivacy(session.controlHost, session.controlPort, cert, action)
            if (epoch != streamEpoch || _uiState.value.activeSession?.streamEpoch != epoch) return@launch
            if (!streamEngine.sessionRunning || account != _uiState.value.activeAccount?.id) {
                privacy.revoke()
                _uiState.update { it.copy(activeSession = it.activeSession?.copy(privacyBusy = false, privacyConfirmed = false)) }
                return@launch
            }
            if (!privacy.finish(ticket, reply, android.os.SystemClock.elapsedRealtime())) return@launch
            val confirmed = PrivacyProtectionMode.entries.firstOrNull { it.protocolMode == privacy.mode }
            _uiState.update { st ->
                val s = st.activeSession ?: return@update st
                st.copy(activeSession = s.copy(privacyMode = confirmed ?: s.privacyMode, privacyBusy = false,
                    privacyConfirmed = confirmed != null, privacyUnsupported = privacy.mode == PrivacySession.UNSUPPORTED,
                    privacyRestoring = privacy.restoring))
            }
            if (confirmed != null && (!session.privacyConfirmed || confirmed != session.privacyMode))
                displaySession?.privacyChanged(confirmed)
            if (privacy.mismatch) showToast(if (confirmed == null) "远端未确认隐私保护状态" else "远端未应用此模式")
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
            showToast(if (accepted) "「${device.name}」已接受${action.label}请求" else "电脑未确认${action.label}请求")
        }
    }

    fun selectDraftWallpaper(choice: WallpaperChoice) {
        _uiState.update { it.copy(draftWallpaper = choice) }
    }

    fun importCustomWallpaper(uri: Uri, label: String) {
        val custom = WallpaperChoice(id = "custom-${System.currentTimeMillis()}", title = label, customUri = uri.toString())
        _uiState.update { it.copy(draftWallpaper = custom) }
    }

    fun restoreDefaultWallpaper() {
        _uiState.update { it.copy(draftWallpaper = WallpaperChoice.Default) }
    }

    fun savePrivacyWallpaper() {
        if (handingOff) return
        settingsRevision++
        if (_uiState.value.savingWallpaper) return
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
        _uiState.update { it.copy(savingWallpaper = true) }
        privacyJob = viewModelScope.launch {
            val pngBytes = encodeWallpaperPngForHost(choice)
            val valid = choice == WallpaperChoice.Default || (pngBytes != null && pngBytes.size in 1..8_388_608)
            val response = if (valid && current())
                protocolClient.saveAuroraPrivacyAppearance(host, session?.controlPort ?: targetDev.httpsPort, cert, pngBytes)
            else 0
            if (epoch != streamEpoch) return@launch
            if (ticket != null && !privacy.finish(ticket, response, android.os.SystemClock.elapsedRealtime())) return@launch
            _uiState.update { it.copy(savingWallpaper = false) }
            if (!current()) return@launch
            val receipt = if (ticket == null) response else privacy.receipt
            if (receipt != PrivacySession.SAVED && receipt != PrivacySession.SAVED_LIVE) {
                showToast(when {
                    !valid -> "图片读取失败或过大"
                    receipt == PrivacySession.IMAGE_UNSUPPORTED -> "被控端暂不支持自定义屏保"
                    receipt == 0 -> "保存结果待确认，已保留所选图片"
                    else -> "远端未确认保存，已保留所选图片"
                })
                return@launch
            }
            prefs.edit().putString("hp_${hostProfileKey(targetDev)}_wallpaper", choice.id.takeUnless { choice.isCustom }).apply()
            _uiState.update { it.copy(savedWallpaper = choice, savingWallpaper = false,
                activeSheet = it.activeSheet.takeUnless { sheet -> sheet == SheetKind.Screensaver }) }
            showToast(if (receipt == PrivacySession.SAVED_LIVE) "样式已保存，正在更新当前屏保"
                else "样式已保存，下次开启隐私屏保时生效")
        }
    }

    private suspend fun encodeWallpaperPngForHost(choice: WallpaperChoice): ByteArray? = withContext(Dispatchers.IO) {
        if (choice == WallpaperChoice.Default) return@withContext null
        runCatching {
            val app = getApplication<Application>()
            val rawStream = when {
                choice.customUri != null -> app.contentResolver.openInputStream(Uri.parse(choice.customUri))
                choice.assetPath != null -> app.assets.open(choice.assetPath)
                else -> null
            } ?: return@runCatching null
            val src = rawStream.use { BitmapFactory.decodeStream(it) } ?: return@runCatching null
            val maxEdge = 2560
            val scale = min(1f, maxEdge.toFloat() / maxOf(src.width, src.height).toFloat())
            val scaled = Bitmap.createScaledBitmap(
                src,
                (src.width * scale).toInt().coerceAtLeast(1),
                (src.height * scale).toInt().coerceAtLeast(1),
                true,
            )
            ByteArrayOutputStream().also { scaled.compress(Bitmap.CompressFormat.PNG, 95, it) }.toByteArray()
        }.getOrNull()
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

        streamEngine.sendRelativeMouse(delta.dx, delta.dy)
        _uiState.update { st ->
            val active = st.activeSession ?: return@update st
            val nx = (active.cursor.normalizedX + delta.dx.toFloat() / remoteW.toFloat()).coerceIn(0f, 1f)
            val ny = (active.cursor.normalizedY + delta.dy.toFloat() / remoteH.toFloat()).coerceIn(0f, 1f)
            st.copy(activeSession = active.copy(cursor = active.cursor.copy(normalizedX = nx, normalizedY = ny)))
        }
    }

    fun onTouchpadClick(rightButton: Boolean = false) {
        val sess = _uiState.value.activeSession ?: return
        if (sess.watchOnly || sess.pendingResolution != null) return
        val btn = if (rightButton) 3 else 1
        streamEngine.sendMouseButton(btn, true)
        streamEngine.sendMouseButton(btn, false)
    }

    fun onTouchpadScroll(deltaDpY: Float) {
        val sess = _uiState.value.activeSession ?: return
        if (sess.watchOnly || sess.pendingResolution != null) return
        val units = AuroraNative.touchpadScroll(deltaDpY, naturalScroll = true)
        if (units != 0) streamEngine.sendHighResScroll(units)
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

    fun toggleExtendedKeyboard() {
        _uiState.update { st ->
            val s = st.activeSession ?: return@update st
            st.copy(activeSession = s.copy(extendedKeyboardVisible = !s.extendedKeyboardVisible))
        }
    }

    fun switchKeyboardLayout(key: String) {
        _uiState.update { st ->
            val s = st.activeSession ?: return@update st
            st.copy(activeSession = s.copy(activeKeyboardKey = key))
        }
    }

    fun toggleStickyModifier(modBit: Int) {
        _uiState.update { st ->
            val s = st.activeSession ?: return@update st
            val nextMask = s.stickyModifiers xor modBit
            val pressed = (nextMask and modBit) != 0
            val vk = when (modBit) {
                1 -> 16 // Shift
                2 -> 17 // Ctrl
                4 -> 18 // Alt
                8 -> 91 // Win / Meta
                else -> 0
            }
            if (vk != 0) streamEngine.sendVirtualKey(vk, pressed, nextMask)
            st.copy(activeSession = s.copy(stickyModifiers = nextMask))
        }
    }

    fun onKeyTap(vkCode: Int, modifiers: Int, pressed: Boolean) {
        val sess = _uiState.value.activeSession ?: return
        if (sess.watchOnly || vkCode <= 0) return
        streamEngine.sendVirtualKey(vkCode, pressed, modifiers or sess.stickyModifiers)
    }

    fun sendCtrlAltDel() {
        val sess = _uiState.value.activeSession ?: return
        if (sess.watchOnly) return
        streamEngine.sendKeyCombo(46 /* VK_DELETE */, 6 /* Ctrl + Alt */)
        showToast("已发送 Ctrl+Alt+Del")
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
        supportsClipboard = capabilities?.supportsClipboard == true,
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
                showToast("终端未确认操作，请重新连接")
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
            val mapped = active.map { f ->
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
    private var clipboardSync: StreamClipboardSync? = null

    private fun stopClipboard() {
        clipboardSync?.close()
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
                !handingOff && streamEngine.sessionRunning && stats.active && stats.decodedFrames > 0 &&
                active.streamEpoch == session.streamEpoch && active.device.id == device.id &&
                currentClipboardKey(active) == key
        }
        if (!current()) return
        val manager = getApplication<Application>().getSystemService(ClipboardManager::class.java) ?: return
        val sync = StreamClipboardSync(viewModelScope, AndroidClipboard(manager), ::current,
            get = { withAgentEndpoint(device) { if (current()) agentClient.getClipboard(it) else null } },
            set = { text -> withAgentEndpoint(device) { current() && agentClient.setClipboard(it, text) } == true })
        clipboardSync = sync
        runCatching { sync.start() }.onFailure { stopClipboard() }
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
        cancelRoutes()
        stopClipboard()
        stopUnlockMonitor()
        closeBitrateSession()
        displaySession?.close()
        super.onCleared()
        pairingJob?.cancel()
        streamLaunchJob?.cancel()
        tailnetClient.releaseViewModelLeases(null, activeRelayLease)
        streamEngine.shutdown()
    }
}
