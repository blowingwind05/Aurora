// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import android.app.Application
import android.content.ClipData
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
import io.github.blowingwind05.aurora.media.AuroraStreamEngine
import io.github.blowingwind05.aurora.model.AccountProfile
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.AuroraUiState
import io.github.blowingwind05.aurora.model.AuroraVkPlanRepository
import io.github.blowingwind05.aurora.model.CursorState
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
import io.github.blowingwind05.aurora.protocol.SafetyOption
import io.github.blowingwind05.aurora.protocol.SafetyOwner
import io.github.blowingwind05.aurora.protocol.SafetySession
import io.github.blowingwind05.aurora.protocol.SessionSafetyController
import io.github.blowingwind05.aurora.protocol.SessionSafetyState
import io.github.blowingwind05.aurora.protocol.SessionSafetyTransport
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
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

    private val random = SecureRandom()
    private val lineSeq = AtomicLong(1L)
    private var toastClearJob: Job? = null
    private var pairingJob: Job? = null
    private var streamLaunchJob: Job? = null
    private var bitrateJob: Job? = null
    private var streamEpoch = 0L
    private var displayJob: Job? = null
    private var safetyController: SessionSafetyController? = null
    private var accountAction: Job? = null
    private var pendingSwitch: String? = null
    private var accountObserver: Job? = null
    private var discoveryJob: Job? = null
    private var resumed = false
    private var loginLinkDeadline = 0L
    private var activeRelayLease: String? = null
    private var terminalEndpointPin: String? = null
    private var terminalReadOffset: Long = 0L
    private var lastWheelMask: Int = 0

    private val _uiState = MutableStateFlow(loadInitialState(application))
    val uiState: StateFlow<AuroraUiState> = _uiState.asStateFlow()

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
            defaultResolution = HostResolutionMode.fromKey(prefs.getString("default_resolution", "1080p")),
            defaultShowStats = prefs.getBoolean("default_show_stats", false),
        )
    }

    // =========================================================================
    // Per-Host Profile Persistence & Pairing Certificate Store
    // =========================================================================

    private fun hostProfileKey(device: AuroraDevice): String =
        device.hostUuid.takeIf { it.isNotBlank() } ?: device.id

    private fun loadHostProfile(hostKey: String): HostStreamProfile {
        val prefix = "hp_${hostKey}_"
        val defaults = _uiState.value
        val defaultInput = defaults.defaultInputMode
        val previousMbps = prefs.getInt("${prefix}bitrate", 25).coerceIn(1, 150)
        return HostStreamProfile(
            hostKey = hostKey,
            resolutionMode = HostResolutionMode.fromKey(prefs.getString("${prefix}res", defaults.defaultResolution.wireKey)),
            fps = prefs.getInt("${prefix}fps", 60).coerceIn(30, 144),
            bitrateKbps = prefs.getInt("${prefix}bitrate_kbps", previousMbps * 1000).coerceIn(500, 150_000),
            codec = VideoCodecOption.fromBadgeOrLabel(prefs.getString("${prefix}codec", "自动")),
            hdrEnabled = prefs.getBoolean("${prefix}hdr", false),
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
            .putInt("${prefix}bitrate_kbps", profile.bitrateKbps)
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
                    if (hostProfileKey(sess.device) == profile.hostKey) sess.copy(hostProfile = profile) else sess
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

    private fun savedDirectHostIps(): Set<String> =
        prefs.getStringSet("saved_direct_ips", emptySet()).orEmpty()

    private fun rememberDirectHostIp(ip: String) {
        val updated = LinkedHashSet(savedDirectHostIps()).apply { add(ip) }
        prefs.edit().putStringSet("saved_direct_ips", updated).apply()
    }

    fun removeSavedDevice(device: AuroraDevice) {
        val updatedIps = LinkedHashSet(savedDirectHostIps()).apply {
            device.lanAddress?.let { remove(it) }
        }
        prefs.edit().putStringSet("saved_direct_ips", updatedIps).apply()
        _uiState.update { st ->
            st.copy(
                devices = st.devices.filterNot { it.id == device.id },
                activeSheet = null,
            )
        }
        showToast("已移除「${device.name}」")
    }

    // =========================================================================
    // Navigation & Sheets
    // =========================================================================

    fun navigate(view: MobileView, deviceId: String? = null) {
        _uiState.update { state ->
            state.copy(
                selectedDeviceId = deviceId ?: state.selectedDeviceId,
                currentView = view,
                activeSheet = null,
                toastMessage = null,
            )
        }
        when (view) {
            MobileView.Terminal -> connectOrResumeTerminal()
            MobileView.PortForward -> refreshPortForwards()
            MobileView.FileHub -> refreshRemoteFiles()
            else -> Unit
        }
    }

    fun openSheet(kind: SheetKind, deviceId: String? = null) {
        _uiState.update { state ->
            val targetDevice = deviceId ?: state.selectedDeviceId
            state.copy(
                selectedDeviceId = targetDevice,
                activeSheet = kind,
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
        tailscaleIp: String? = null,
        wallpaperIdx: Int = 0,
    ): AuroraDevice? {
        val info = protocolClient.probeServerInfo(ip)
        val resolvedUuid = info?.uniqueId ?: fallbackUuid ?: "host-$ip"
        val pin = savedCertFor(resolvedUuid, ip)
        val agentCaps = pin?.let { agentClient.queryCapabilities(AuroraAgentClient.Endpoint(ip, it)) }
        if (info == null && agentCaps == null && tailscaleIp == null) return null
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
                refreshRate = 60,
                wallpaperId = wpId,
            )
        )

        return AuroraDevice(
            id = "host-$resolvedUuid",
            name = hostName,
            platform = platform,
            online = info != null || agentCaps != null,
            canStream = info != null || tailscaleIp != null,
            lanAddress = if (tailscaleIp == ip) null else ip,
            tailscaleAddress = tailscaleIp,
            httpPort = info?.httpPort ?: AuroraNative.GAMESTREAM_HTTP_PORT,
            httpsPort = info?.httpsPort ?: AuroraNative.GAMESTREAM_HTTPS_PORT,
            macAddress = info?.macAddress,
            hostUuid = resolvedUuid,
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
        val discoveredByUuid = LinkedHashMap<String, AuroraDevice>()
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
                canStream = hit.hosting,
                lanAddress = hit.address,
                hostUuid = hit.presenceUuid,
                certSha256Hex = savedCertFor(hit.presenceUuid, hit.address),
                wallpaperId = WallpaperChoice.BuiltInPresets[idx % WallpaperChoice.BuiltInPresets.size].id,
            )
            discoveredByUuid[dev.hostUuid] = dev
            val pk = hostProfileKey(dev)
            if (!profilesMap.containsKey(pk)) profilesMap[pk] = loadHostProfile(pk)
        }

        // 2. Saved manual/direct IPs (persisted across restarts)
        for ((idx, savedIp) in savedDirectHostIps().withIndex()) {
            if (discoveredByUuid.values.any { it.lanAddress == savedIp || it.tailscaleAddress == savedIp }) continue
            val dev = probeHostDevice(ip = savedIp, wallpaperIdx = discoveredByUuid.size + idx)
                ?: AuroraDevice(
                    id = "saved-$savedIp",
                    name = prefs.getString("host_name_$savedIp", savedIp) ?: savedIp,
                    online = false,
                    canStream = false,
                    lanAddress = savedIp,
                    macAddress = prefs.getString("host_mac_$savedIp", null),
                    hostUuid = prefs.getString("host_uuid_$savedIp", "saved-$savedIp") ?: "saved-$savedIp",
                    certSha256Hex = savedCertFor(prefs.getString("host_uuid_$savedIp", null), savedIp),
                )
            discoveredByUuid[dev.hostUuid] = dev
            val pk = hostProfileKey(dev)
            if (!profilesMap.containsKey(pk)) profilesMap[pk] = loadHostProfile(pk)
        }

        // 3. Real Tailscale mesh peers (when logged into Tailscale)
        if (status?.running == true) {
            for ((idx, peer) in status.peers.withIndex()) {
                val peerIp = peer.ipv4
                var presenceName = peer.hostname.ifBlank { peerIp }
                var presencePlatform = peer.os.ifBlank { "windows" }
                var canHost = false
                var presenceUuid = peer.id

                if (peer.online) {
                    val nonce = ByteArray(16).also { random.nextBytes(it) }
                    val req = AuroraNative.encodePresenceRequest(nonce)
                    val reply = tailnetClient.probePeerPresence(peer.id, peerIp, req)
                    if (reply != null) {
                        val decoded = AuroraNative.decodePresenceReply(reply, req, "", peerIp)
                        if (decoded != null) {
                            presenceUuid = decoded.uuid
                            presenceName = decoded.name
                            presencePlatform = decoded.platform
                            canHost = decoded.hosting
                        }
                    }
                }

                val existingLan = discoveredByUuid[presenceUuid]
                if (existingLan != null) {
                    discoveredByUuid[presenceUuid] = existingLan.copy(tailscaleAddress = peer.ipv4)
                } else if (canHost || peer.online) {
                    val tsDev = AuroraDevice(
                        id = peer.id,
                        name = presenceName,
                        platform = presencePlatform,
                        online = peer.online,
                        canStream = peer.online && canHost,
                        tailscaleAddress = peer.ipv4,
                        hostUuid = presenceUuid,
                        certSha256Hex = savedCertFor(presenceUuid, peer.ipv4),
                        wallpaperId = WallpaperChoice.BuiltInPresets[(discoveredByUuid.size + idx) % WallpaperChoice.BuiltInPresets.size].id,
                    )
                    discoveredByUuid[presenceUuid] = tsDev.withCapabilities(companionCapabilities(tsDev))
                    val pk = hostProfileKey(tsDev)
                    if (!profilesMap.containsKey(pk)) profilesMap[pk] = loadHostProfile(pk)
                }
            }
        }

        val finalDevices = discoveredByUuid.values.toList()
        _uiState.update { state ->
            val nextSelected = state.selectedDeviceId.takeIf { sel -> finalDevices.any { it.id == sel } }
                ?: finalDevices.firstOrNull()?.id.orEmpty()
            state.copy(
                devices = finalDevices,
                hostProfiles = profilesMap,
                selectedDeviceId = nextSelected,
            )
        }
        if (!silent) {
            showToast(if (finalDevices.isEmpty()) "未发现在线电脑" else "已发现 ${finalDevices.count { it.online }} 台在线电脑")
        }
    }

    fun addDirectHost(rawHost: String) {
        val host = rawHost.trim().substringBefore(':')
        if (host.isEmpty()) {
            showToast("请输入电脑 IP 地址")
            return
        }
        viewModelScope.launch {
            val probedDev = probeHostDevice(ip = host, wallpaperIdx = _uiState.value.devices.size)
            if (probedDev == null) {
                showToast("无法连接 $host，请确认电脑已开启 Aurora 被控服务")
                return@launch
            }
            rememberDirectHostIp(host)
            prefs.edit()
                .putString("host_name_$host", probedDev.name)
                .putString("host_uuid_$host", probedDev.hostUuid)
                .apply {
                    if (!probedDev.macAddress.isNullOrBlank()) putString("host_mac_$host", probedDev.macAddress)
                }
                .apply()

            val pk = hostProfileKey(probedDev)
            val profile = loadHostProfile(pk)
            _uiState.update { st ->
                val merged = listOf(probedDev) + st.devices.filterNot {
                    it.hostUuid == probedDev.hostUuid || it.lanAddress == host
                }
                st.copy(
                    devices = merged,
                    hostProfiles = st.hostProfiles + (pk to profile),
                    selectedDeviceId = probedDev.id,
                    activeSheet = null,
                )
            }
            showToast("已添加「${probedDev.name}」")
        }
    }

    fun wakeDevice(device: AuroraDevice) {
        val mac = device.macAddress
        if (mac.isNullOrBlank()) {
            showToast("该设备未记录网卡物理地址，暂不支持网络唤醒")
            return
        }
        viewModelScope.launch {
            val directedBroadcast = device.lanAddress?.substringBeforeLast('.')?.plus(".255") ?: "255.255.255.255"
            val sent = protocolClient.sendWakeOnLan(mac, broadcastHost = directedBroadcast)
            showToast(if (sent) "已向「${device.name}」发送开机唤醒包" else "发送唤醒包失败")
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
        observeAccount()
    }

    fun onAppPaused() {
        resumed = false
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
            while (true) {
                val status = tailnetClient.readStatus()
                if (status != null) {
                    val running = status.running
                    val profiles = status.profiles.map { it.copy(connected = running && it.id == status.activeId) }
                    val active = profiles.firstOrNull { it.id == status.activeId }
                    val url = status.authUrl.takeIf { it.isNotBlank() && !running }
                    val openBrowser = loginLinkDeadline != 0L && url != null
                    val timedOut = loginLinkDeadline != 0L && SystemClock.elapsedRealtime() >= loginLinkDeadline
                    if (running || openBrowser || timedOut || status.backendState == "NeedsMachineAuth") {
                        loginLinkDeadline = 0L
                    }
                    _uiState.update { state ->
                        state.copy(
                            signedIn = running,
                            accounts = profiles,
                            activeAccount = active,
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
                    if (timedOut && !running && url == null && status.backendState == "NeedsLogin") {
                        showToast("暂未收到登录链接，请检查网络后重试")
                    }
                    if (status.backendState == "NeedsMachineAuth" && previous?.backendState != status.backendState) {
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
                if (first || (status != null && (previous == null || previous.activeId != status.activeId ||
                        previous.running != status.running || previous.peers != status.peers))) {
                    discoveryJob?.cancel()
                    val silent = !_uiState.value.devicesRefreshing
                    discoveryJob = viewModelScope.launch {
                        discoverDevices(status ?: previous, silent)
                        _uiState.update { it.copy(devicesRefreshing = false) }
                    }
                }
                first = false
                if (status != null) previous = status
                delay(if (status == null || status.backendState in listOf("NoState", "Starting", "NeedsMachineAuth") ||
                    loginLinkDeadline != 0L || status.authUrl.isNotEmpty()) 1_000L else 15_000L)
            }
        }
    }

    private fun changeAccount(expectLogin: Boolean = false, operation: suspend () -> Unit) {
        if (accountAction?.isActive == true) return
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
                devices = state.devices.filter { it.lanAddress != null }.map { it.copy(tailscaleAddress = null) },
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
        resolutionMode: HostResolutionMode? = null,
        fps: Int? = null,
        codec: VideoCodecOption? = null,
        hdrEnabled: Boolean? = null,
        yuv444Enabled: Boolean? = null,
        muteHostSpeakers: Boolean? = null,
    ) {
        val sess = _uiState.value.activeSession ?: return
        val cur = sess.hostProfile
        val updated = cur.copy(
            resolutionMode = resolutionMode ?: cur.resolutionMode,
            fps = fps ?: cur.fps,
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
        val sess = _uiState.value.activeSession ?: return
        val target = ((kbps.coerceIn(500, 150_000) + 250) / 500) * 500
        saveHostProfile(sess.hostProfile.copy(bitrateKbps = target))
        bitrateJob?.cancel()
        bitrateJob = viewModelScope.launch {
            delay(200)
            val applied = sess.device.certSha256Hex?.let {
                protocolClient.sendLiveBitrate(sess.controlHost, sess.controlPort, it, target)
            }
            if (_uiState.value.activeSession?.device?.id != sess.device.id) return@launch
            if (applied == null) {
                showToast("远端未确认码率，已保留设置")
                return@launch
            }
            _uiState.update { st ->
                val s = st.activeSession ?: return@update st
                st.copy(activeSession = s.copy(metrics = s.metrics.copy(bitrateKbps = applied)))
            }
        }
    }

    fun updateHostInputMode(mode: TouchInputMode) {
        releaseAllVkWheelKeys()
        val sess = _uiState.value.activeSession ?: return
        val updated = sess.hostProfile.copy(inputMode = mode)
        saveHostProfile(updated)
        showToast("已切换为「${mode.label}」")
    }

    fun updateHostPhoneAudio(enabled: Boolean) {
        val sess = _uiState.value.activeSession ?: return
        streamEngine.setAudioMuted(!enabled)
        saveHostProfile(sess.hostProfile.copy(playAudioOnPhone = enabled))
    }

    fun updateHostVolume(percent: Int) {
        val profile = _uiState.value.activeSession?.hostProfile ?: return
        val clamped = percent.coerceIn(0, 100)
        if (!profile.playAudioOnPhone || profile.streamVolumePercent == clamped) return
        streamEngine.setStreamVolume(clamped)
        saveHostProfile(profile.copy(streamVolumePercent = clamped))
    }

    fun updateHostCornerStats(enabled: Boolean) {
        val sess = _uiState.value.activeSession ?: return
        saveHostProfile(sess.hostProfile.copy(showCornerStats = enabled))
    }

    // =========================================================================
    // Real Moonlight + Bundled Sunshine Stream Lifecycle
    // =========================================================================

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
        streamLaunchJob?.cancel()
        pairingJob?.cancel()

        streamLaunchJob = viewModelScope.launch {
            var targetHost = device.lanAddress
            var relayBasePort = 0

            if (targetHost == null && device.tailscaleAddress != null) {
                val lease = tailnetClient.openStreamRelay(device.tailscaleAddress)
                if (lease != null) {
                    activeRelayLease = lease.leaseId
                    targetHost = "127.0.0.1"
                    relayBasePort = lease.localBasePort
                } else {
                    showToast("无法为此设备建立安全的 Tailscale 串流连接")
                    return@launch
                }
            }

            if (targetHost == null) {
                showToast("未找到可用的主机网络地址")
                return@launch
            }

            val httpPort = if (relayBasePort > 0) relayBasePort else device.httpPort
            val httpsPort = if (relayBasePort > 0) relayBasePort - 5 else device.httpsPort
            val info = protocolClient.probeServerInfo(targetHost, httpPort = httpPort)
            val probed = if (relayBasePort > 0) info?.copy(httpPort = httpPort, httpsPort = httpsPort) else info
            if (probed == null) {
                showToast("无法连接到「${device.name}」的串流服务 ($targetHost:$httpPort)")
                return@launch
            }

            val resolvedUuid = probed.uniqueId
            val peerAddress = device.lanAddress ?: device.tailscaleAddress
            var certHex = device.certSha256Hex ?: savedCertFor(resolvedUuid, peerAddress)
            val savedPin = certHex
            var publicIpv6 = device.publicIpv6
            var effectiveProbed = probed

            // Verify existing mTLS authorization & pull HTTPS-only display dimensions + MAC
            if (!certHex.isNullOrBlank()) {
                val pairedInfo = protocolClient.probePairedServerInfo(
                    host = targetHost,
                    httpsPort = probed.httpsPort,
                    expectedCertSha256Hex = certHex,
                    httpPortFallback = probed.httpPort,
                )
                if (pairedInfo?.paired == true && pairedInfo.uniqueId.equals(resolvedUuid, ignoreCase = true)) {
                    effectiveProbed = pairedInfo
                } else {
                    certHex = null
                }
            }

            // The lock-screen service accepts same-account certificate grants through the pairing bridge.
            if (certHex == null && relayBasePort > 0 && device.tailscaleAddress != null) {
                val key = ByteArray(32).also(random::nextBytes)
                val bridge = tailnetClient.openPairBridge(device.id, device.tailscaleAddress, key)
                if (bridge != null) {
                    val grant = try {
                        protocolClient.performLoopbackClientGrant(bridge.localPort, key, savedPin)
                    } finally {
                        withContext(kotlinx.coroutines.NonCancellable) { tailnetClient.closePairLease(bridge.leaseId) }
                    }
                    if (grant?.accepted == true) {
                        val verified = protocolClient.probePairedServerInfo(targetHost, probed.httpsPort,
                            grant.hostCertSha256Hex, probed.httpPort)
                        if (verified?.paired != true || !verified.uniqueId.equals(resolvedUuid, ignoreCase = true)) {
                            showToast("无法验证主机的配对状态，请稍后重试")
                            return@launch
                        }
                        certHex = grant.hostCertSha256Hex
                        publicIpv6 = grant.publicIpv6Candidates.firstOrNull()
                        effectiveProbed = verified
                        persistPairedCert(resolvedUuid, peerAddress, grant.hostCertSha256Hex)
                    }
                }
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
                    if (!verifiedInfo.macAddress.isNullOrBlank() && device.lanAddress != null) {
                        prefs.edit().putString("host_mac_${device.lanAddress}", verifiedInfo.macAddress).apply()
                    }
                    val updatedDevice = device.withCapabilities(null).copy(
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

            if (!effectiveProbed.macAddress.isNullOrBlank() && device.lanAddress != null) {
                prefs.edit().putString("host_mac_${device.lanAddress}", effectiveProbed.macAddress).apply()
            }
            val pairedDevice = if (device.certSha256Hex.equals(certHex, ignoreCase = true)) device
                else device.withCapabilities(null)
            val updatedDevice = pairedDevice.copy(
                publicIpv6 = publicIpv6,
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
                refreshRate = 60,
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
            displays = liveDisplays,
            apps = mappedApps,
            supportsPower = if (device.agentAvailable) device.supportsPower else probed.supportsPower,
            supportsPrivacy = probed.supportsSessionPrivacy,
            supportsCustomScreensaver = probed.supportsSessionPrivacy,
        )
        val profileKey = hostProfileKey(enrichedDevice)
        val hostProfile = loadHostProfile(profileKey)
        val savedId = prefs.getString("hp_${profileKey}_wallpaper", null)
        val wallpaper = WallpaperChoice.BuiltInPresets.firstOrNull { it.id == savedId } ?: WallpaperChoice.Default
        ++streamEpoch
        val epoch = streamEpoch
        safetyController?.retire()
        if (continuing == null) safetyController = null
        bitrateJob?.cancel()
        val primaryDisplay = liveDisplays.first()
        val (streamW, streamH) = hostProfile.resolutionMode.resolveDimensions(
            hostWidth = primaryDisplay.width,
            hostHeight = primaryDisplay.height,
            screenLandscapeW = screenLandscapeW,
            screenLandscapeH = screenLandscapeH,
        )

        val effectiveHdr = hostProfile.hdrEnabled && enrichedDevice.hostSupportsHdr10
        val effectiveYuv444 = hostProfile.yuv444Enabled && enrichedDevice.hostSupportsYuv444
        val chosenCodecBadge = if (hostProfile.codec == VideoCodecOption.Auto) {
            AuroraStreamEngine.selectBestHardwareCodec().label
        } else {
            hostProfile.codec.badge
        }
        streamEngine.setStreamVolume(hostProfile.streamVolumePercent)
        streamEngine.setAudioMuted(!hostProfile.playAudioOnPhone)

        val initialSession = ActiveStreamSession(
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
                routeKind = if (relayBasePort > 0) RouteKindLabel.TailnetRelay else RouteKindLabel.LanDirect,
            ),
            cursor = CursorState(normalizedX = 0.5f, normalizedY = 0.5f, visible = !watchOnly),
        )

        _uiState.update { st ->
            st.copy(
                devices = st.devices.map { if (it.id == enrichedDevice.id) enrichedDevice else it },
                hostProfiles = st.hostProfiles + (profileKey to hostProfile),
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
            codecPref = hostProfile.codec.coreCode,
            hdrEnabled = effectiveHdr,
            yuv444Enabled = effectiveYuv444,
            surround51 = false,
            watchOnly = watchOnly,
            riAesKey16 = launch.riKey16,
            riAesIv16 = launch.riIv16,
        )
        monitorDisplays()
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
                    if (prefix != null && continuing == null && current())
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
    }

    fun updateSessionSafety(sessionId: String?, option: SafetyOption, value: Int) {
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
                streamEngine.stopSession()
                val relay = if (sess.metrics.routeKind == RouteKindLabel.TailnetRelay) sess.controlPort + 5 else 0
                startPairedStreamSession(
                    sess.device, sess.controlHost, sess.controlPort, relay, info, pin, sess.watchOnly,
                    sess.activeApp, sess.metrics.width, sess.metrics.height, continuing = previous.session,
                )
            }
            return
        }
        streamEngine.stopSession()
        enterStream(
            device = sess.device,
            watchOnly = sess.watchOnly,
            appEntry = sess.activeApp,
        )
        showToast("正在按新参数重新协商画面…")
    }

    fun disconnectStream() {
        ++streamEpoch
        displayJob?.cancel()
        val ending = safetyController
        val finishSupported = _uiState.value.activeSession?.safety?.unsupported != true
        safetyController = null
        ending?.retire()
        bitrateJob?.cancel()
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
                activeSheet = null,
                currentView = MobileView.Devices,
            )
        }
    }

    // =========================================================================
    // Host Display Switching, Privacy & Power
    // =========================================================================

    fun selectStreamDisplay(display: RemoteDisplay) = monitorDisplays("select", display)
    fun addStreamDisplay() = monitorDisplays("create")
    fun removeStreamDisplay(display: RemoteDisplay) = monitorDisplays("remove", display)

    private fun monitorDisplays(operation: String = "list", display: RemoteDisplay? = null) {
        val session = _uiState.value.activeSession ?: return
        val cert = session.device.certSha256Hex ?: return
        if (operation != "list" && (session.switchingDisplay || session.watchOnly)) return
        if (operation == "create" && !session.canCreateDisplay) return
        if (operation == "select" && (display?.selectable != true || session.activeDisplay.id == display.id)) return
        val switchBack = operation == "remove" && display?.id == session.activeDisplay.id
        val physical = session.sessionDisplays.firstOrNull { !it.isVirtual && it.selectable }
        if (switchBack && physical == null) return
        if (operation == "remove" && !switchBack && display?.removable != true) return
        val epoch = streamEpoch
        displayJob?.cancel()
        if (operation != "list") _uiState.update { it.copy(activeSession = session.copy(switchingDisplay = true)) }
        displayJob = viewModelScope.launch {
            var command = if (switchBack) "select" else operation
            var id = if (switchBack) physical?.id else display?.id
            var removeAfterSwitch = switchBack
            var awaiting = operation != "list"
            var probes = 0
            var lastGeneration: Int? = null
            if (!awaiting) delay(800)
            while (epoch == streamEpoch) {
                val issue = awaiting && probes == 0
                val result = protocolClient.queryOrSelectDisplays(session.controlHost, session.controlPort, cert,
                    if (issue) command else "list", if (issue) id else null)
                if (epoch != streamEpoch) break
                val current = _uiState.value.activeSession ?: break
                val active = result?.displays?.firstOrNull { it.id == result.activeId && it.ready }
                val pending = result?.pendingId != null
                if (result != null) {
                    if (pending && result.generation != null && result.firstFrame != null && result.generation != lastGeneration) {
                        lastGeneration = result.generation
                        streamEngine.armDisplaySwitchBarrier(result.generation, result.firstFrame)
                    }
                    if (issue && command == "create") id = result.affectedId
                    if (awaiting && !pending && active != null) {
                        awaiting = when (command) {
                            "select" -> active.id != id
                            "remove" -> result.displays.any { it.id == id }
                            "create" -> result.displays.none { it.id == id && it.ready }
                            else -> false
                        }
                    }
                    _uiState.update { state -> state.copy(activeSession = state.activeSession?.copy(
                        activeDisplay = active ?: current.activeDisplay, sessionDisplays = result.displays,
                        canCreateDisplay = result.canCreate && !pending,
                        switchingDisplay = awaiting || pending || removeAfterSwitch)) }
                    if (!awaiting && removeAfterSwitch && !pending && active?.id == physical?.id) {
                        removeAfterSwitch = false
                        if (result.displays.any { it.id == display?.id && it.removable }) {
                            command = "remove"
                            id = display?.id
                            awaiting = true
                            probes = 0
                            continue
                        }
                        showToast("远端未允许移除这块显示器")
                        _uiState.update { it.copy(activeSession = it.activeSession?.copy(switchingDisplay = false)) }
                    }
                }
                if (awaiting && (++probes >= 25 || (result == null && issue))) {
                    showToast("远端未确认显示器更改")
                    awaiting = false
                    removeAfterSwitch = false
                    _uiState.update { it.copy(activeSession = it.activeSession?.copy(switchingDisplay = false)) }
                }
                delay(if (pending || awaiting) 300L else 4_000L)
            }
        }
    }

    fun setPrivacyMode(mode: PrivacyProtectionMode) {
        val session = _uiState.value.activeSession ?: return
        if (session.privacyBusy || session.watchOnly) return
        val epoch = streamEpoch
        _uiState.update { st ->
            val s = st.activeSession ?: return@update st
            st.copy(activeSession = s.copy(privacyBusy = true))
        }
        viewModelScope.launch {
            val response = session.device.certSha256Hex?.let { cert ->
                protocolClient.sendAuroraPrivacy(session.controlHost, session.controlPort, cert, mode)
            }
            if (epoch != streamEpoch) return@launch
            val confirmed = PrivacyProtectionMode.entries.firstOrNull { it.wireAction == response }
            _uiState.update { st ->
                val s = st.activeSession ?: return@update st
                st.copy(activeSession = s.copy(privacyMode = confirmed ?: s.privacyMode, privacyBusy = false))
            }
            if (confirmed != mode) showToast("远端未确认隐私保护状态")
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
        if (_uiState.value.savingWallpaper) return
        val choice = _uiState.value.draftWallpaper
        val session = _uiState.value.activeSession
        val targetDev = session?.device ?: _uiState.value.selectedDevice ?: return
        val epoch = streamEpoch
        _uiState.update { it.copy(savingWallpaper = true) }
        viewModelScope.launch {
            val host = session?.controlHost ?: targetDev.lanAddress ?: targetDev.tailscaleAddress
            val cert = targetDev.certSha256Hex
            val pngBytes = encodeWallpaperPngForHost(choice)
            if (epoch != streamEpoch) return@launch
            val valid = choice == WallpaperChoice.Default || (pngBytes != null && pngBytes.size in 1..8_388_608)
            val saved = valid && host != null && !cert.isNullOrBlank() &&
                protocolClient.saveAuroraPrivacyAppearance(host, session?.controlPort ?: targetDev.httpsPort, cert, pngBytes)
            if (epoch != streamEpoch) return@launch
            if (!saved) {
                _uiState.update { it.copy(savingWallpaper = false) }
                showToast(if (valid) "远端未确认保存，已保留所选图片" else "图片读取失败或过大")
                return@launch
            }
            prefs.edit().putString("hp_${hostProfileKey(targetDev)}_wallpaper", choice.id.takeUnless { choice.isCustom }).apply()
            _uiState.update { it.copy(savedWallpaper = choice, savingWallpaper = false,
                activeSheet = it.activeSheet.takeUnless { sheet -> sheet == SheetKind.Screensaver }) }
            showToast("隐私屏保壁纸已更新")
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
        if (sess.watchOnly) return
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
        if (sess.watchOnly) return
        val btn = if (rightButton) 3 else 1
        streamEngine.sendMouseButton(btn, true)
        streamEngine.sendMouseButton(btn, false)
    }

    fun onTouchpadScroll(deltaDpY: Float) {
        val sess = _uiState.value.activeSession ?: return
        if (sess.watchOnly) return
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
    // Real Sidecar Tools: Persistent Terminal, Port-Forward, File & Clipboard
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
        viewModelScope.launch {
            tailnetClient.stopPortForward(ruleId)
            _uiState.update { st -> st.copy(portForwards = st.portForwards.filterNot { it.id == ruleId }) }
            showToast("已关闭端口映射")
        }
    }

    fun refreshRemoteFiles() {
        val device = _uiState.value.selectedDevice ?: return
        _uiState.update { it.copy(remoteFiles = emptyList(), remoteClipboardPreview = "") }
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

    fun pullRemoteClipboard(context: Context) {
        val device = _uiState.value.activeSession?.device ?: _uiState.value.selectedDevice ?: return
        if (!device.supportsClipboard) {
            showToast("被控端未提供剪贴板服务")
            return
        }
        viewModelScope.launch {
            val remoteText = withAgentEndpoint(device) { agentClient.getClipboard(it) }
            if (!isCurrentAgentDevice(device)) return@launch
            if (remoteText.isNullOrEmpty()) {
                showToast(if (remoteText == null) "未能读取电脑剪贴板" else "电脑剪贴板为空")
                return@launch
            }
            val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager ?: return@launch
            cm.setPrimaryClip(ClipData.newPlainText("Aurora Remote Clipboard", remoteText))
            _uiState.update { it.copy(remoteClipboardPreview = remoteText) }
            showToast("已复制电脑剪贴板内容")
        }
    }

    fun pushLocalClipboard(context: Context) {
        val device = _uiState.value.activeSession?.device ?: _uiState.value.selectedDevice ?: return
        if (!device.supportsClipboard) {
            showToast("被控端未提供剪贴板服务")
            return
        }
        val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
        val localText = cm?.primaryClip?.takeIf { it.itemCount > 0 }?.getItemAt(0)?.text?.toString().orEmpty()
        if (localText.isEmpty()) {
            showToast("手机剪贴板没有文本")
            return
        }
        viewModelScope.launch {
            val ok = withAgentEndpoint(device) { agentClient.setClipboard(it, localText) }
            if (isCurrentAgentDevice(device)) {
                showToast(if (ok == true) "已同步到电脑剪贴板" else "电脑未确认剪贴板同步")
            }
        }
    }

    fun uploadFileToHost(uri: Uri, displayName: String) {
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
        super.onCleared()
        pairingJob?.cancel()
        streamLaunchJob?.cancel()
        tailnetClient.releaseViewModelLeases(null, activeRelayLease)
        streamEngine.shutdown()
    }
}
