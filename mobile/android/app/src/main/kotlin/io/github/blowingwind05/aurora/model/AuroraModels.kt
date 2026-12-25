// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.model

import io.github.blowingwind05.aurora.core.AuroraNative

/**
 * Aurora Mobile Domain & UI State Models:
 * - Zero mock devices / zero mock accounts / zero fake stream fallbacks
 * - Per-host adaptive `HostStreamProfile` (resolution, FPS, bitrate, codec, audio, input mode)
 *   only edited inside the connected host's floating ball secondary menu, tailored to real host capabilities
 */
enum class MobileView(val enabled: Boolean = true) {
    Devices,
    Account,
    Accounts,
    More,
    Settings,
    About,
    Stream,
    // Product availability takes precedence over remote capabilities.
    Terminal(false),
    PortForward(false),
    FileHub(false);

    val visibleDestination: MobileView get() = if (enabled) this else Devices
}

enum class BottomTab(val title: String) {
    Devices("我的设备"),
    Account("Tailscale"),
    More("更多");

    companion object {
        fun activeFor(view: MobileView): BottomTab = when (view) {
            MobileView.Devices, MobileView.Stream, MobileView.Terminal, MobileView.FileHub, MobileView.PortForward -> Devices
            MobileView.Account, MobileView.Accounts -> Account
            MobileView.More, MobileView.About, MobileView.Settings -> More
        }
    }
}

enum class SheetKind(val defaultTitle: String) {
    Feedback("问题反馈"),
    DeviceMore(""),
    UnlockPassword("设置解锁密码"),
    DevicePower(""),
    Screensaver("隐私屏保壁纸"),
    Disconnect("退出远控"),
    AddAccount("添加组网账户"),
    Logout("退出登录"),
}

enum class HostResolutionMode(val wireKey: String, val label: String) {
    FollowHost("host", "原始分辨率"),
    FitScreen("screen", "铺满手机全屏"),
    P720("720p", "720p"),
    P1080("1080p", "1080p"),
    P1440("1440p", "1440p"),
    P2160("2160p", "2160p");

    fun resolveDimensions(hostWidth: Int, hostHeight: Int, screenLandscapeW: Int = 2400, screenLandscapeH: Int = 1080): Pair<Int, Int> {
        if (this == FitScreen) {
            val height = hostHeight.takeIf { it >= 2 } ?: 1080
            val ratio = (screenLandscapeW.toFloat() / screenLandscapeH.coerceAtLeast(1)).coerceIn(1.3f, 2.5f)
            val targetH = height.coerceIn(720, 1440) and 0xFFFE
            return ((targetH * ratio).toInt() and 0xFFFE).coerceIn(1280, 3840) to targetH
        }
        val target = if (this == FollowHost) 0 else wireKey.removeSuffix("p").toInt()
        val size = requireNotNull(AuroraNative.videoCapture(hostWidth, hostHeight, target))
        return size[0] to size[1]
    }

    companion object {
        fun fromKey(key: String?): HostResolutionMode =
            entries.firstOrNull { it.wireKey == key } ?: StreamPreferences.sharedResolution(key) ?: FollowHost
    }
}

enum class TouchInputMode(val label: String, val shortLabel: String, val subtitle: String) {
    Touchpad("触控板", "指针", "单指移动点击 · 双指轻点右键 · 双指滑动滚轮"),
    DirectTouch("直接触控", "触屏", "单指点击或拖动鼠标"),
    NativeTouch("原生触控", "原生", "多点触控与压感手写笔"),
    GamingVkPlan("游戏键位", "游戏", "WASD 轮盘与自定义游戏按键"),
    VirtualGamepad("虚拟手柄", "手柄", "标准双摇杆手柄布局");

    // Legacy overlay identifiers are not pointer modes. Keep their layout data
    // independent of the preference selected for a host.
    fun effective(nativeAvailable: Boolean) = when {
        this !in defaultModes -> Touchpad
        this == NativeTouch && !nativeAvailable -> DirectTouch
        else -> this
    }

    companion object {
        val defaultModes = listOf(Touchpad, DirectTouch, NativeTouch)
        fun sessionModes(nativeAvailable: Boolean) = defaultModes.filter { it != NativeTouch || nativeAvailable }

        fun fromLabel(label: String?): TouchInputMode =
            if (label == "触屏直连") DirectTouch else defaultModes.firstOrNull { it.label == label || it.shortLabel == label } ?: Touchpad
    }
}

/**
 * Per-host independent configuration (inspired by UU Remote):
 * Persisted separately for each host so resolution, FPS, bitrate, audio, and input mode
 * match each computer's actual monitor & GPU capabilities.
 */
data class HostStreamProfile(
    val hostKey: String,
    val resolutionMode: HostResolutionMode = StreamPreferences.defaultResolution,
    val fps: Int = StreamPreferences.defaultFps,
    val bitrateOverrideKbps: Int? = null,
    val hdrEnabled: Boolean = StreamPreferences.defaultHdr,
    val yuv444Enabled: Boolean = false,
    val adaptiveBitrate: Boolean = true,
    val playAudioOnPhone: Boolean = true,
    val muteHostSpeakers: Boolean = false,
    val inputMode: TouchInputMode = TouchInputMode.Touchpad,
    val activeVkPresetId: String = "fps-pro",
    val autoUnlockEnabled: Boolean = false,
    val hasSavedPassword: Boolean = false,
) {
    val bitrateKbps: Int get() = bitrateOverrideKbps ?: StreamPreferences.defaultBitrate(resolutionMode, fps)
}

data class DeviceUnlockPreferences(
    val hasSavedPassword: Boolean = false,
    val autoUnlockEnabled: Boolean = false,
)

enum class PrivacyProtectionMode(val label: String, val protocolMode: Int) {
    Off("关闭", 0),
    Screensaver("隐私屏保", 1),
    DisplayOff("关闭显示器", 2);

    val wireAction get() = io.github.blowingwind05.aurora.core.AuroraNative.privacyAction(protocolMode)
}

enum class PowerActionKind(val label: String, val wireAction: String) {
    Lock("锁屏", "lock"),
    Restart("重启", "restart"),
    Shutdown("关机", "shutdown");
}

@kotlinx.serialization.Serializable
data class AccountProfile(
    val id: String,
    val name: String,
    val login: String,
    val network: String,
    val address: String,
    val connected: Boolean = true,
    val avatarUrl: String = "",
) {
    val initial: String
        get() = name.trim().firstOrNull()?.toString() ?: "A"
}

data class RemoteDisplay(
    val id: String,
    val name: String,
    val width: Int = 1920,
    val height: Int = 1080,
    val refreshRate: Double = 60.0,
    val wallpaperId: String = "mountain-valley",
    val selectable: Boolean = true,
    val isVirtual: Boolean = false,
    val removable: Boolean = false,
    val ready: Boolean = true,
)

data class SunshineAppEntry(
    val id: Int,
    val title: String,
    val subtitle: String = "",
    val isDesktop: Boolean = false,
    val hdrSupported: Boolean = false,
)

// Bundled Sunshine computes abs(signed CRC32("Desktop" + lowercase SHA256(desktop.png))).
// Both official desktop hosts ship the same image. Keep the asset contract covered in tests.
val AuroraDesktop = SunshineAppEntry(881448767, "桌面", "完整桌面远控", isDesktop = true)

internal enum class HostPlatform(val defaultKeyboard: String) {
    Windows("windows"), Mac("macos"), Other("windows");

    companion object {
        fun from(platform: String): HostPlatform = when (platform.lowercase()) {
            "windows" -> Windows
            "mac", "macos", "darwin" -> Mac
            else -> Other
        }
    }
}

data class AuroraDevice(
    val id: String,
    val name: String,
    val platform: String = "windows",
    val online: Boolean,
    val canStream: Boolean = online,
    val lanAddress: String? = null,
    val tailscaleAddress: String? = null,
    val tailnetPeerId: String? = null,
    val publicIpv6: String? = null,
    val httpPort: Int = 48989,
    val httpsPort: Int = 48984,
    val macAddress: String? = null,
    val hostUuid: String = id,
    val serverUuid: String? = null,
    val certSha256Hex: String? = null,
    val serverCodecModeSupport: Int = 0x0001,
    val rttMs: Int? = null,
    val agentAvailable: Boolean = false,
    val supportsFiles: Boolean = false,
    val supportsClipboard: Boolean = false,
    val supportsTerminal: Boolean = false,
    val supportsPower: Boolean = false,
    val supportsPrivacy: Boolean = false,
    val supportsVirtualDisplay: Boolean = false,
    val supportsCustomScreensaver: Boolean = false,
    val wallpaperId: String = "mountain-valley",
    val cachedWallpaperPath: String? = null,
    val wallpaperRevision: String = "",
    val displays: List<RemoteDisplay> = listOf(
        RemoteDisplay(id = "primary", name = "主显示器", width = 1920, height = 1080),
    ),
    // hostUuid can change to the streaming server's UUID after a LAN probe or pairing.
    val presenceUuid: String = "",
) {
    internal val hostPlatform = HostPlatform.from(platform)
    private val features get() = AuroraNative.videoFeatures(serverCodecModeSupport)
    val hostSupportsHevc get() = features and 1 != 0
    val hostSupportsAv1 get() = features and 2 != 0
    val hostSupportsHdr10 get() = features and 4 != 0
    val hostSupportsYuv444 get() = features and 8 != 0


}

data class WallpaperCrop(val scale: Float = 1f, val x: Float = 0f, val y: Float = 0f) {
    fun bounded(aspect: Float): WallpaperCrop {
        val zoom = scale.coerceIn(1f, 3f)
        val ratio = aspect * 9 / 16
        fun limit(offset: Float, extent: Float): Float {
            val edge = (maxOf(1f, extent) * zoom - 1) / 2
            return offset.coerceIn(-edge, edge)
        }
        return WallpaperCrop(zoom, limit(x, ratio), limit(y, 1 / ratio))
    }
}

data class WallpaperChoice(
    val id: String,
    val title: String,
    val assetPath: String? = null,
    val customUri: String? = null,
    val crop: WallpaperCrop = WallpaperCrop(),
    val aspect: Float = 16f / 9,
    val sample: Int = 1,
) {
    val previewChoice: WallpaperChoice get() = if (assetPath == null && customUri == null) Screensavers.first() else this
    val isCustom: Boolean get() = customUri != null
    internal val privacyMaxEdge: Int get() = if (isCustom) 2560 else 3840

    companion object {
        val BuiltInPresets: List<WallpaperChoice> = listOf(
            WallpaperChoice("mountain-valley", "教会山极光", "wallpapers/mountain-valley.webp"),
            WallpaperChoice("forest-path", "祇园夜巷", "wallpapers/forest-path.webp"),
            WallpaperChoice("blossom-grove", "五渔村海港", "wallpapers/blossom-grove.webp"),
            WallpaperChoice("ginkgo-lakeside", "丽江灯火", "wallpapers/ginkgo-lakeside.webp"),
            WallpaperChoice("baikal-piano", "富士山下", "wallpapers/baikal-piano.webp"),
            WallpaperChoice("baikal-accordion", "新天鹅堡", "wallpapers/baikal-accordion.webp"),
            WallpaperChoice("sunflower-field", "巴黎街头", "wallpapers/sunflower-field.webp"),
            WallpaperChoice("sunset-sky", "圆光寺庭院", "wallpapers/sunset-sky.webp"),
        )
        val Screensavers = listOf(
            WallpaperChoice("aurora-gradient", "极光蓝 · A", "wallpapers/aurora-gradient.webp"),
            WallpaperChoice("aurora-black", "纯黑 · A", "wallpapers/aurora-black.webp"),
            WallpaperChoice("aurora-gradient-icon", "极光蓝 · B", "wallpapers/aurora-gradient-icon.webp"),
            WallpaperChoice("aurora-black-icon", "纯黑 · B", "wallpapers/aurora-black-icon.webp"),
            WallpaperChoice("aurora-gradient-caps", "极光蓝 · C", "wallpapers/aurora-gradient-caps.webp"),
            WallpaperChoice("aurora-black-caps", "纯黑 · C", "wallpapers/aurora-black-caps.webp"),
            WallpaperChoice("aurora-paper", "极光浅灰", "wallpapers/aurora-paper.webp"),
            WallpaperChoice("aurora-blue", "蓝屏蓝", "wallpapers/aurora-blue.webp"),
        )
    }
}

enum class RouteKindLabel(val badge: String) {
    LanDirect("局域网"),
    PublicIpv6("IPv6"),
    TailnetRelay("Tailscale"),
}

data class StreamMetrics(
    val width: Int = 1920,
    val height: Int = 1080,
    val fps: Int = StreamPreferences.defaultFps,
    val bitrateKbps: Int = StreamPreferences.defaultBitrate(HostResolutionMode.fromKey("${height}p"), fps),
    val codecLabel: String = "自动",
    val chromaLabel: String = "4:2:0",
    val hdrActive: Boolean = false,
    val rttMs: Int = 3,
    val decodeMs: Float = 1.4f,
    val hostLatencyMs: Float = 2.0f,
    val poorNetwork: Boolean = false,
    val routeKind: RouteKindLabel = RouteKindLabel.LanDirect,
)

data class CursorState(
    val normalizedX: Float = 0.5f,
    val normalizedY: Float = 0.5f,
    val visible: Boolean = true,
    val dragging: Boolean = false,
)

data class PortForwardRuleItem(
    val id: String,
    val label: String,
    val deviceId: String,
    val deviceName: String,
    val targetHost: String,
    val remotePort: Int,
    val localPort: Int,
    val viaTailnet: Boolean,
    val active: Boolean = true,
    val activeConnections: Int = 0,
    val bytesTransferred: Long = 0L,
)

data class TerminalLineItem(
    val id: Long,
    val text: String,
    val isCommand: Boolean = false,
    val isSystem: Boolean = false,
)

data class TransferQueueItem(
    val id: String,
    val fileName: String,
    val sizeBytes: Long,
    val directionUpload: Boolean,
    val progress: Float = 1.0f,
    val statusLabel: String = "已完成",
    val sha256Short: String? = null,
)

// Keep the last unsent value per setting separate from the actual in-flight request.
data class QualityChoices(
    val resolution: HostResolutionMode? = null,
    val screenWidth: Int = 0,
    val screenHeight: Int = 0,
    val fps: Int? = null,
    val chroma: Int? = null,
    val hdr: Boolean? = null,
    val hdrLast: Boolean = false,
    val bitrate: Int? = null,
    val adaptive: Boolean? = null,
) {
    val empty get() = resolution == null && fps == null && chroma == null && hdr == null && bitrate == null && adaptive == null
}

data class ActiveStreamSession(
    val device: AuroraDevice,
    val hostProfile: HostStreamProfile,
    val controlHost: String,
    val controlPort: Int,
    val activeApp: SunshineAppEntry = AuroraDesktop,
    val watchOnly: Boolean = false,
    val activeDisplay: RemoteDisplay = device.displays.first(),
    // Retain the last geometry while the host has no confirmed capture output.
    val activeDisplayId: String? = activeDisplay.id,
    val sessionDisplays: List<RemoteDisplay> = device.displays,
    val canCreateDisplay: Boolean = false,
    val canSetFps: Boolean = false,
    val streamEpoch: Long = 0,
    val clipboardPaired: Boolean = false,
    val clipboardEnabled: Boolean = false,
    val remoteLocked: Boolean = false,
    val unlockReady: Boolean = false,
    val unlockBusy: Boolean = false,
    val unlockRetryNeeded: Boolean = false,
    val unlockNotice: String? = null,
    val choices: QualityChoices = QualityChoices(),
    val switchingDisplay: Boolean = false,
    val pendingBitrateKbps: Int? = null,
    val changingAdaptive: Boolean = false,
    val videoChroma: Int? = null,
    val pendingChroma: Int? = null,
    val videoFormat: Int = 0,
    val pendingHdr: Boolean? = null,
    val canConfigureHdr: Boolean = false,
    val canConfigureChroma: Boolean = false,
    val canResize: Boolean = false,
    val pendingResolution: HostResolutionMode? = null,
    val pendingFps: Int? = null,
    val privacyMode: PrivacyProtectionMode = PrivacyProtectionMode.Off,
    val desiredPrivacy: PrivacyProtectionMode? = null,
    val privacyBusy: Boolean = false,
    val privacyConfirmed: Boolean = false,
    val privacyUnsupported: Boolean = false,
    val privacyDisplayOff: Boolean = true,
    val privacyRestoring: Boolean = false,
    val metrics: StreamMetrics = StreamMetrics(fps = hostProfile.fps, bitrateKbps = hostProfile.bitrateKbps),
    val cursor: CursorState = CursorState(),
    val zoomScale: Float = 1f,
    val panX: Float = 0f,
    val panY: Float = 0f,
    val extendedKeyboardVisible: Boolean = false,
    val editingVkLayout: Boolean = false,
    val vkOpacity: Float = 0.80f,
    val activeWheelMask: Int = 0,
    val connectionError: String? = null,
    val safetySessionId: String? = null,
    val safety: io.github.blowingwind05.aurora.protocol.SessionSafetyState =
        io.github.blowingwind05.aurora.protocol.SessionSafetyState(),
) {
    // A → B → A while A is still in flight must not retry A on rejection.
    internal fun coalesce(requested: QualityChoices) = requested.copy(
        resolution = requested.resolution?.takeUnless { it == pendingResolution },
        fps = requested.fps?.takeUnless { it == pendingFps },
        chroma = requested.chroma?.takeUnless { it == pendingChroma },
        hdr = requested.hdr?.takeUnless { it == pendingHdr },
        bitrate = requested.bitrate?.takeUnless { it == pendingBitrateKbps },
        adaptive = requested.adaptive?.takeUnless { changingAdaptive && it != hostProfile.adaptiveBitrate },
    )

    val selectedResolution get() = choices.resolution ?: pendingResolution ?: hostProfile.resolutionMode
    val selectedFps get() = choices.fps ?: pendingFps ?: hostProfile.fps
    val windowsHost get() = device.hostPlatform == HostPlatform.Windows
    fun nativeTouchEnabled(advertised: Boolean) = windowsHost && advertised && !watchOnly
    val selectedHdr get() = choices.hdr ?: pendingHdr ?: metrics.hdrActive
    val selectedChroma get() = choices.chroma ?: pendingChroma ?: videoChroma
    val selectedAdaptive get() = choices.adaptive ?: (hostProfile.adaptiveBitrate != changingAdaptive)
    val selectedBitrate get() = choices.bitrate ?: pendingBitrateKbps ?: metrics.bitrateKbps
    val selectedPrivacy get() = desiredPrivacy ?: privacyMode.takeIf { privacyConfirmed }

    internal fun afterPrivacyReply(
        sent: PrivacyProtectionMode?, confirmed: PrivacyProtectionMode?, unsupported: Boolean, restoring: Boolean,
    ): ActiveStreamSession = copy(
        privacyBusy = false, privacyMode = confirmed ?: privacyMode,
        privacyConfirmed = !unsupported && (confirmed != null || privacyConfirmed),
        privacyUnsupported = unsupported, privacyRestoring = restoring,
        desiredPrivacy = desiredPrivacy?.takeUnless { unsupported || it == confirmed || (it == sent && !restoring) },
    )
}

enum class ConnectionPhase(val label: String) {
    Route("正在选择线路…"),
    Verify("正在验证设备…"),
    Launch("正在启动远程桌面…"),
    Receive("正在接收画面…"),
}

data class ConnectingDesktop(val name: String, val phase: ConnectionPhase = ConnectionPhase.Route) {
    val stage get() = phase.label

    // Only a successful launch can outlive its preparation job. Once dismissed,
    // decoder resets and route handoffs cannot create another startup screen.
    fun afterPreparation(hasSession: Boolean): ConnectingDesktop? =
        takeIf { hasSession && phase == ConnectionPhase.Receive }
}

data class AuroraUiState(
    val startup: StartupDisplay = StartupDisplay(),
    val connectingDesktop: ConnectingDesktop? = null,
    val currentView: MobileView = MobileView.Devices,
    val signedIn: Boolean = false,
    val signingInTailscale: Boolean = false,
    val browserLoginUrl: String? = null,
    val authUrlPending: String? = null,
    val activeAccount: AccountProfile? = null,
    val accounts: List<AccountProfile> = emptyList(),
    val switchingAccountId: String? = null,
    val devices: List<AuroraDevice> = emptyList(),
    val hostProfiles: Map<String, HostStreamProfile> = emptyMap(),
    val deviceUnlockPreferences: Map<String, DeviceUnlockPreferences> = emptyMap(),
    val devicesRefreshing: Boolean = false,
    val accountRefreshing: Boolean = false,
    val checkingUpdate: Boolean = false,

    // Minimal sensible global defaults for newly discovered hosts
    val defaultInputMode: TouchInputMode = TouchInputMode.Touchpad,
    val defaultVideo: VideoDefaults = VideoDefaults(),
    val lowLatencyHwDecode: Boolean = true,

    // Virtual Keymaps (`vkplan`) & Extended Keyboards
    val vkPresets: List<VkPlanPreset> = AuroraVkPlanRepository.fallbackPresets(),

    // Real Sidecar Productivity States (`AuroraAgent` + `tsnet` — zero fake history!)
    val terminalSessionId: String? = null,
    val terminalConnected: Boolean = false,
    val terminalLines: List<TerminalLineItem> = emptyList(),
    val portForwards: List<PortForwardRuleItem> = emptyList(),
    val remoteFiles: List<TransferQueueItem> = emptyList(),

    val activeSheet: SheetKind? = null,
    val unlockEnableAfterSave: Boolean = false,
    val selectedDeviceId: String = "",
    val pendingPowerAction: PowerActionKind? = null,
    val savedWallpaper: WallpaperChoice = WallpaperChoice.Screensavers.first(),
    val draftWallpaper: WallpaperChoice = WallpaperChoice.Screensavers.first(),
    val savingWallpaper: Boolean = false,
    val pictures: List<WallpaperChoice> = emptyList(),
    val importingPictures: Boolean = false,
    val wallpaperApplied: Boolean? = null,
    val activeSession: ActiveStreamSession? = null,
    val toastMessage: String? = null,
    val toastId: Long = 0L,
) {
    val selectedDevice: AuroraDevice?
        get() = devices.firstOrNull { it.id == selectedDeviceId } ?: devices.firstOrNull()

    fun profileFor(device: AuroraDevice): HostStreamProfile {
        val key = device.hostUuid.ifBlank { device.id }
        val profile = hostProfiles[key] ?: HostStreamProfile(
            hostKey = key,
            inputMode = defaultInputMode,
            hdrEnabled = defaultVideo.hdr,
        )
        val unlock = deviceUnlockPreferences[device.id] ?: return profile
        return profile.copy(hasSavedPassword = unlock.hasSavedPassword, autoUnlockEnabled = unlock.autoUnlockEnabled)
    }

    fun activeVkPresetFor(profile: HostStreamProfile): VkPlanPreset =
        vkPresets.firstOrNull { it.id == profile.activeVkPresetId } ?: vkPresets.first()
}
