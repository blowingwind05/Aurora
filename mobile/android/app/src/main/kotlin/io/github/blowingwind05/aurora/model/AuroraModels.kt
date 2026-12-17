// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.model

/**
 * Aurora Mobile Domain & UI State Models:
 * - Zero mock devices / zero mock accounts / zero fake stream fallbacks
 * - Per-host adaptive `HostStreamProfile` (resolution, FPS, bitrate, codec, audio, input mode)
 *   only edited inside the connected host's floating ball secondary menu, tailored to real host capabilities
 */
enum class MobileView {
    Devices,
    Account,
    Accounts,
    More,
    Settings,
    About,
    Stream,
    Terminal,
    PortForward,
    FileHub,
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
    DeviceApps("选择启动项"),
    DevicePower(""),
    AddHost("添加电脑"),
    PinPairing("输入配对码"),
    Screensaver("隐私屏保壁纸"),
    Disconnect("退出远控"),
    AddAccount("添加组网账户"),
    Logout("退出登录"),
}

enum class HostResolutionMode(val wireKey: String, val label: String) {
    FollowHost("host", "原始分辨率"),
    FitScreen("screen", "铺满手机全屏"),
    P720("720p", "1280 × 720"),
    P1080("1080p", "1920 × 1080"),
    P1440("1440p", "2560 × 1440"),
    P2160("2160p", "3840 × 2160");

    fun resolveDimensions(hostWidth: Int, hostHeight: Int, screenLandscapeW: Int = 2400, screenLandscapeH: Int = 1080): Pair<Int, Int> {
        val safeHostW = (if (hostWidth > 0) hostWidth else 1920) and 0xFFFE
        val safeHostH = (if (hostHeight > 0) hostHeight else 1080) and 0xFFFE
        return when (this) {
            FollowHost -> safeHostW to safeHostH
            FitScreen -> {
                val ratio = (screenLandscapeW.toFloat() / screenLandscapeH.coerceAtLeast(1).toFloat()).coerceIn(1.3f, 2.5f)
                val targetH = safeHostH.coerceIn(720, 1440) and 0xFFFE
                val targetW = ((targetH * ratio).toInt() and 0xFFFE).coerceIn(1280, 3840)
                targetW to targetH
            }
            P720 -> 1280 to 720
            P1080 -> 1920 to 1080
            P1440 -> 2560 to 1440
            P2160 -> 3840 to 2160
        }
    }

    companion object {
        fun fromKey(key: String?): HostResolutionMode =
            entries.firstOrNull { it.wireKey == key } ?: FollowHost
    }
}

enum class VideoCodecOption(val label: String, val coreCode: Int, val badge: String) {
    Auto("自动", 0, "自动"),
    HEVC("HEVC (H.265)", 2, "HEVC"),
    AV1("AV1", 3, "AV1"),
    H264("H.264", 1, "H.264");

    companion object {
        fun fromBadgeOrLabel(raw: String?): VideoCodecOption =
            entries.firstOrNull { it.badge == raw || it.label == raw } ?: Auto
    }
}

enum class TouchInputMode(val label: String, val shortLabel: String, val subtitle: String) {
    Touchpad("触控板", "指针", "单指移动点击 · 双指轻点右键 · 双指滑动滚轮"),
    DirectTouch("直接触控", "触屏", "点哪指哪 · 支持多点触控与压感手写笔"),
    GamingVkPlan("游戏键位", "游戏", "WASD 轮盘与自定义游戏按键"),
    VirtualGamepad("虚拟手柄", "手柄", "标准双摇杆手柄布局");

    companion object {
        fun fromLabel(label: String?): TouchInputMode =
            if (label == "触屏直连") DirectTouch else entries.firstOrNull { it.label == label || it.shortLabel == label } ?: Touchpad
    }
}

/**
 * Per-host independent configuration (inspired by UU Remote):
 * Persisted separately for each host so resolution, FPS, bitrate, audio, and input mode
 * match each computer's actual monitor & GPU capabilities.
 */
data class HostStreamProfile(
    val hostKey: String,
    val resolutionMode: HostResolutionMode = HostResolutionMode.FollowHost,
    val fps: Int = 60,
    val bitrateKbps: Int = 25_000,
    val codec: VideoCodecOption = VideoCodecOption.Auto,
    val hdrEnabled: Boolean = false,
    val yuv444Enabled: Boolean = false,
    val playAudioOnPhone: Boolean = true,
    val streamVolumePercent: Int = 80,
    val muteHostSpeakers: Boolean = false,
    val inputMode: TouchInputMode = TouchInputMode.Touchpad,
    val activeVkPresetId: String = "fps-pro",
    val showCornerStats: Boolean = false,
)

enum class PrivacyProtectionMode(val label: String, val wireAction: String) {
    Off("关闭", "off"),
    Screensaver("隐私屏保", "on"),
    DisplayOff("关闭显示器", "display-off");
}

enum class PowerActionKind(val label: String, val wireAction: String) {
    Lock("锁定屏幕", "lock"),
    Sleep("睡眠", "sleep"),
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
) {
    val initial: String
        get() = name.trim().firstOrNull()?.toString() ?: "A"
}

data class RemoteDisplay(
    val id: String,
    val name: String,
    val width: Int = 1920,
    val height: Int = 1080,
    val refreshRate: Int = 60,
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

data class AuroraDevice(
    val id: String,
    val name: String,
    val platform: String = "windows",
    val online: Boolean,
    val canStream: Boolean = online,
    val lanAddress: String? = null,
    val tailscaleAddress: String? = null,
    val publicIpv6: String? = null,
    val httpPort: Int = 48989,
    val httpsPort: Int = 48984,
    val macAddress: String? = null,
    val hostUuid: String = id,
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
    val displays: List<RemoteDisplay> = listOf(
        RemoteDisplay(id = "primary", name = "主显示器", width = 1920, height = 1080, refreshRate = 60),
    ),
    val apps: List<SunshineAppEntry> = DefaultSunshineApps,
) {
    // `ServerCodecModeSupport` (`SCM_*` in Limelight.h / Sunshine nvhttp.cpp):
    // SCM_H264=0x00001, SCM_HEVC=0x00100, SCM_HEVC_MAIN10=0x00200, SCM_HEVC_REXT8_444=0x00400, SCM_HEVC_REXT10_444=0x00800,
    // SCM_AV1_MAIN8=0x10000, SCM_AV1_MAIN10=0x20000, SCM_AV1_HIGH8_444=0x40000, SCM_AV1_HIGH10_444=0x80000, SCM_H264_HIGH8_444=0x100000
    val hostSupportsAv1: Boolean
        get() = (serverCodecModeSupport and 0xF0000) != 0

    val hostSupportsHevc: Boolean
        get() = (serverCodecModeSupport and 0x00F00) != 0

    val hostSupportsHdr10: Boolean
        get() = (serverCodecModeSupport and 0xA0A00) != 0

    val hostSupportsYuv444: Boolean
        get() = (serverCodecModeSupport and 0x1C0C00) != 0

    companion object {
        val DefaultSunshineApps = listOf(
            SunshineAppEntry(0, "桌面", "完整桌面远控", isDesktop = true),
        )
    }
}

data class WallpaperChoice(
    val id: String,
    val title: String,
    val assetPath: String? = null,
    val customUri: String? = null,
) {
    val isCustom: Boolean get() = customUri != null

    companion object {
        val Default = WallpaperChoice("aurora-gradient", "Aurora 默认", "wallpapers/aurora-gradient.webp")
        val BuiltInPresets: List<WallpaperChoice> = listOf(
            WallpaperChoice("mountain-valley", "晴空山谷", "wallpapers/mountain-valley.webp"),
            WallpaperChoice("forest-path", "林间小径", "wallpapers/forest-path.webp"),
            WallpaperChoice("blossom-grove", "花树下", "wallpapers/blossom-grove.webp"),
            WallpaperChoice("ginkgo-lakeside", "银杏湖畔", "wallpapers/ginkgo-lakeside.webp"),
            WallpaperChoice("baikal-piano", "冰湖钢琴", "wallpapers/baikal-piano.webp"),
            WallpaperChoice("baikal-accordion", "冰湖手风琴", "wallpapers/baikal-accordion.webp"),
            WallpaperChoice("sunflower-field", "向日葵花田", "wallpapers/sunflower-field.webp"),
            WallpaperChoice("sunset-sky", "逆光云海", "wallpapers/sunset-sky.webp"),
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
    val fps: Int = 60,
    val bitrateKbps: Int = 20_000,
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

data class ActiveStreamSession(
    val device: AuroraDevice,
    val hostProfile: HostStreamProfile,
    val controlHost: String,
    val controlPort: Int,
    val activeApp: SunshineAppEntry = device.apps.first(),
    val watchOnly: Boolean = false,
    val activeDisplay: RemoteDisplay = device.displays.first(),
    val sessionDisplays: List<RemoteDisplay> = device.displays,
    val canCreateDisplay: Boolean = false,
    val switchingDisplay: Boolean = false,
    val privacyMode: PrivacyProtectionMode = PrivacyProtectionMode.Off,
    val privacyBusy: Boolean = false,
    val metrics: StreamMetrics = StreamMetrics(),
    val cursor: CursorState = CursorState(),
    val zoomScale: Float = 1f,
    val panX: Float = 0f,
    val panY: Float = 0f,
    val extendedKeyboardVisible: Boolean = false,
    val activeKeyboardKey: String = if (device.platform.equals("macOS", ignoreCase = true)) "macos" else "windows",
    val stickyModifiers: Int = 0, // Bitmask: 1=Shift, 2=Ctrl, 4=Alt, 8=Meta
    val editingVkLayout: Boolean = false,
    val vkOpacity: Float = 0.80f,
    val activeWheelMask: Int = 0,
    val connectionError: String? = null,
    val safetySessionId: String? = null,
    val safety: io.github.blowingwind05.aurora.protocol.SessionSafetyState =
        io.github.blowingwind05.aurora.protocol.SessionSafetyState(),
)

data class AuroraUiState(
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
    val devicesRefreshing: Boolean = false,
    val accountRefreshing: Boolean = false,
    val checkingUpdate: Boolean = false,

    // Minimal sensible global defaults for newly discovered hosts
    val defaultInputMode: TouchInputMode = TouchInputMode.Touchpad,
    val defaultResolution: HostResolutionMode = HostResolutionMode.P1080,
    val defaultShowStats: Boolean = false,
    val lowLatencyHwDecode: Boolean = true,

    // Virtual Keymaps (`vkplan`) & Extended Keyboards
    val vkPresets: List<VkPlanPreset> = AuroraVkPlanRepository.fallbackPresets(),
    val keyboardLayouts: Map<String, ExtendedKeyboardLayout> = AuroraVkPlanRepository.fallbackKeyboards(),

    // Real Sidecar Productivity States (`AuroraAgent` + `tsnet` — zero fake history!)
    val terminalSessionId: String? = null,
    val terminalConnected: Boolean = false,
    val terminalLines: List<TerminalLineItem> = emptyList(),
    val portForwards: List<PortForwardRuleItem> = emptyList(),
    val remoteFiles: List<TransferQueueItem> = emptyList(),
    val remoteClipboardPreview: String = "",

    val activeSheet: SheetKind? = null,
    val activePairingPin: String? = null,
    val activePairingHostName: String? = null,
    val selectedDeviceId: String = "",
    val pendingPowerAction: PowerActionKind? = null,
    val savedWallpaper: WallpaperChoice = WallpaperChoice.Default,
    val draftWallpaper: WallpaperChoice = WallpaperChoice.Default,
    val savingWallpaper: Boolean = false,
    val activeSession: ActiveStreamSession? = null,
    val toastMessage: String? = null,
    val toastId: Long = 0L,
) {
    val selectedDevice: AuroraDevice?
        get() = devices.firstOrNull { it.id == selectedDeviceId } ?: devices.firstOrNull()

    fun profileFor(device: AuroraDevice): HostStreamProfile {
        val key = device.hostUuid.ifBlank { device.id }
        return hostProfiles[key] ?: HostStreamProfile(
            hostKey = key,
            inputMode = defaultInputMode,
            resolutionMode = defaultResolution,
            showCornerStats = defaultShowStats,
        )
    }

    fun activeVkPresetFor(profile: HostStreamProfile): VkPlanPreset =
        vkPresets.firstOrNull { it.id == profile.activeVkPresetId } ?: vkPresets.first()
}
