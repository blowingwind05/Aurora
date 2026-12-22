// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import AuroraCoreC
import SwiftUI

public enum MobileView: String, Sendable {
    case devices
    case account
    case accounts
    case more
    case settings
    case about
    case stream
    case terminal
    case portForward
    case fileHub

    // Local availability takes precedence over advertised host capabilities.
    var isAvailable: Bool {
        switch self {
        case .fileHub, .terminal, .portForward: return false
        default: return true
        }
    }
}

public enum BottomTab: String, CaseIterable, Sendable {
    case devices = "我的设备"
    case account = "Tailscale"
    case more = "更多"

    public static func active(for view: MobileView, portFromDevice: Bool = false) -> BottomTab {
        switch view {
        case .devices, .stream, .terminal, .fileHub: return .devices
        case .portForward: return portFromDevice ? .devices : .more
        case .account, .accounts: return .account
        case .more, .settings, .about: return .more
        }
    }
}

public enum SheetKind: String, Identifiable, Sendable {
    case feedback
    case deviceMore
    case devicePower
    case unlockPassword
    case screensaver
    case disconnect
    case addAccount
    case logout

    public var id: String { rawValue }

    public var defaultTitle: String {
        switch self {
        case .feedback: return "问题反馈"
        case .deviceMore, .devicePower: return ""
        case .unlockPassword: return "设置解锁密码"
        case .screensaver: return "隐私屏保壁纸"
        case .disconnect: return "退出远控"
        case .addAccount: return "添加组网账户"
        case .logout: return "退出登录"
        }
    }
}

public enum HostResolutionMode: String, CaseIterable, Codable, Sendable {
    case followHost = "原始分辨率"
    case fitScreen = "铺满全屏"
    case p720 = "720P"
    case p1080 = "1080P"
    case p1440 = "2K"
    case p2160 = "4K"

    var preferenceKey: String {
        switch self {
        case .p720: return "1280x720"
        case .p1080: return "1920x1080"
        case .p1440: return "2560x1440"
        case .p2160: return "3840x2160"
        default: return "host"
        }
    }

    var presetHeight: Int32 { aurora_video_preset(preferenceKey).height }

    // Keep the fit preset's height but preserve the active monitor's aspect in-session.
    var liveHeight: Int32 { self == .fitScreen ? 1668 : presetHeight }

    public func resolveDimensions(hostWidth: Int, hostHeight: Int) -> (width: Int, height: Int) {
        if self == .fitScreen { return (2388, Int(liveHeight)) }
        let size = aurora_video_profile_size(Int32(clamping: hostWidth), Int32(clamping: hostHeight), presetHeight)
        return (Int(size.width), Int(size.height))
    }
}

enum VideoChroma: UInt32, CaseIterable, Sendable {
    case c420 = 420, c444 = 444
    var title: String { self == .c444 ? "4:4:4" : "4:2:0" }
}

struct VideoIntent: Equatable, Sendable {
    var hdr: Bool
    var chroma: VideoChroma
    var hdrLast: Bool

    func pick(available: UInt32, current: UInt32) -> UInt32 {
        aurora_video_pick_format(available, current, hdr, Int32(chroma.rawValue), hdrLast)
    }
}

enum StreamPreferences {
    static let frameRates: [Int] = {
        let spec = aurora_preference_find("fps")!.pointee
        return (0..<spec.choice_count).map { Int(String(cString: spec.choices![$0]!))! }.sorted()
    }()
    static let defaultFPS = Int(String(cString: aurora_preference_find("fps")!.pointee.default_value!))!
    static let bitrateRange: ClosedRange<Int> = {
        let spec = aurora_preference_find("bitrate")!.pointee
        return Int(spec.minimum)...Int(spec.maximum)
    }()

    static func defaultBitrate(_ resolution: HostResolutionMode, fps: Int) -> Int {
        Int(aurora_preference_default_kbps(resolution.preferenceKey, String(fps)))
    }
}

public struct HostStreamProfile: Equatable, Codable, Sendable {
    public var hostKey: String
    public var resolutionMode: HostResolutionMode = .followHost
    public var fps = StreamPreferences.defaultFPS {
        didSet { if !StreamPreferences.frameRates.contains(fps) { fps = StreamPreferences.defaultFPS } }
    }
    public var adaptiveBitrate = true
    private var bitrateOverrideKbps: Int?
    public var bitrateKbps: Int {
        get { bitrateOverrideKbps ?? StreamPreferences.defaultBitrate(resolutionMode, fps: fps) }
        set {
            let range = StreamPreferences.bitrateRange
            bitrateOverrideKbps = min(max(newValue, range.lowerBound), range.upperBound)
        }
    }
    var hdrLast: Bool?
    public var hdrEnabled: Bool = false
    public var yuv444Enabled: Bool = false
    var videoIntent: VideoIntent {
        VideoIntent(hdr: hdrEnabled, chroma: yuv444Enabled ? .c444 : .c420, hdrLast: hdrLast ?? true)
    }
    public var playAudioOnPhone: Bool = true
    public var muteHostSpeakers: Bool = false
    public var inputMode: TouchInputMode = .touchpad
    public var activeVkPresetId: String = "fps-pro"

    static func load(key: String, cached: Self? = nil, input: TouchInputMode,
                     defaults: UserDefaults) -> Self {
        if let cached, cached.hostKey == key { return cached }
        if let data = defaults.data(forKey: "aurora.hp.\(key)"),
           let saved = try? JSONDecoder().decode(Self.self, from: data), saved.hostKey == key {
            return saved
        }
        let fresh = Self(hostKey: key, inputMode: input)
        return fresh
    }

    func save(to defaults: UserDefaults) {
        if let data = try? JSONEncoder().encode(self) {
            defaults.set(data, forKey: "aurora.hp.\(hostKey)")
        }
    }

    public init(hostKey: String, inputMode: TouchInputMode = .touchpad) {
        self.hostKey = hostKey
        self.inputMode = inputMode
    }

    private enum CodingKeys: String, CodingKey {
        case hostKey, resolutionMode, fps, hdrLast, hdrEnabled, yuv444Enabled
        case adaptiveBitrate
        case bitrateOverrideKbps = "bitrateKbps"
        case playAudioOnPhone, muteHostSpeakers, inputMode, activeVkPresetId
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        self.init(hostKey: try c.decode(String.self, forKey: .hostKey))
        resolutionMode = try c.decodeIfPresent(HostResolutionMode.self, forKey: .resolutionMode) ?? resolutionMode
        if let rate = try c.decodeIfPresent(Int.self, forKey: .fps), StreamPreferences.frameRates.contains(rate) {
            fps = rate
        }
        adaptiveBitrate = try c.decodeIfPresent(Bool.self, forKey: .adaptiveBitrate) ?? true
        if let kbps = try c.decodeIfPresent(Int.self, forKey: .bitrateOverrideKbps) {
            bitrateKbps = kbps
        }
        hdrLast = try c.decodeIfPresent(Bool.self, forKey: .hdrLast)
        hdrEnabled = try c.decodeIfPresent(Bool.self, forKey: .hdrEnabled) ?? hdrEnabled
        yuv444Enabled = try c.decodeIfPresent(Bool.self, forKey: .yuv444Enabled) ?? yuv444Enabled
        playAudioOnPhone = try c.decodeIfPresent(Bool.self, forKey: .playAudioOnPhone) ?? playAudioOnPhone
        muteHostSpeakers = try c.decodeIfPresent(Bool.self, forKey: .muteHostSpeakers) ?? muteHostSpeakers
        inputMode = try c.decodeIfPresent(TouchInputMode.self, forKey: .inputMode) ?? inputMode
        activeVkPresetId = try c.decodeIfPresent(String.self, forKey: .activeVkPresetId) ?? activeVkPresetId
    }
}

public enum VideoCodecOption: String, CaseIterable, Codable, Sendable {
    case auto = "AUTO"
    case av1 = "AV1"
    case hevc = "HEVC"
    case h264 = "H.264"

    public var coreCode: UInt8 {
        switch self {
        case .auto: return 0
        case .h264: return 1
        case .hevc: return 2
        case .av1: return 3
        }
    }
}

public enum TouchInputMode: String, CaseIterable, Codable, Sendable {
    case touchpad = "触控板"
    // Keep the persisted direct-touch key used by older profiles and UserDefaults.
    case directTouch = "多点直触 / Apple Pencil"
    case nativeTouch = "原生触控"
    case gamingVkPlan = "游戏键鼠轮盘"
    case virtualGamepad = "虚拟手柄"

    public var shortLabel: String {
        switch self {
        case .touchpad: return "触控板"
        case .directTouch: return "直接触控"
        case .nativeTouch: return "原生触控"
        case .gamingVkPlan: return "键鼠轮盘"
        case .virtualGamepad: return "虚拟手柄"
        }
    }

    public var subtitle: String {
        switch self {
        case .touchpad: return "非线性加速指针 + 双指滚轮 + 底部修饰键栏"
        case .directTouch: return "单指点击或拖动，鼠标定位到触摸位置"
        case .nativeTouch: return "原生 10 点触控 + Apple Pencil 压感与倾斜角映射"
        case .gamingVkPlan: return "WASD 疾跑摇杆 + JSON 技能键位 (支持画布拖拽编辑)"
        case .virtualGamepad: return "DualSense / Xbox 双摇杆 + 线性扳机 + 陀螺仪体感"
        }
    }
}

public enum PrivacyProtectionMode: String, CaseIterable, Sendable {
    case off = "关闭"
    case screensaver = "隐私屏保"
    case displayOff = "关闭显示器"

    var protocolMode: Int32 {
        switch self {
        case .off: return Int32(AURORA_PRIVACY_OFF)
        case .screensaver: return Int32(AURORA_PRIVACY_ON)
        case .displayOff: return Int32(AURORA_PRIVACY_DISPLAY_OFF)
        }
    }

    public var wireAction: String { String(cString: aurora_privacy_action(protocolMode)) }
}

public enum PowerActionKind: String, CaseIterable, Sendable {
    case lock = "锁屏"
    case restart = "重启电脑"
    case shutdown = "关闭电脑"

    public var wireAction: String {
        switch self {
        case .lock: return "lock"
        case .restart: return "restart"
        case .shutdown: return "shutdown"
        }
    }
}

// MARK: - JSON `vkplan` & Multi-System Extended Keyboard Models

public struct VkPlanCatalog: Codable, Sendable {
    public var schemaVersion: Int = 2
    public var presets: [VkPlanPreset] = []
}

public struct VkPlanPreset: Identifiable, Codable, Equatable, Sendable {
    public var id: String
    public var name: String
    public var subtitle: String
    public var category: String
    public var controls: [VkControlSpec]

    public init(id: String, name: String, subtitle: String = "", category: String = "gaming", controls: [VkControlSpec]) {
        self.id = id
        self.name = name
        self.subtitle = subtitle
        self.category = category
        self.controls = controls
    }
}

public struct VkControlSpec: Identifiable, Codable, Equatable, Sendable {
    public var id: String
    public var type: String
    public var label: String
    public var vkCode: Int = 0
    public var modifiers: Int = 0
    public var mouseButton: Int = 1
    public var relX: Double
    public var relY: Double
    public var radiusDp: Int = 24
    public var sprintLock: Bool = false
    public var draggableAim: Bool = false
    public var pressAndLock: Bool = false

    enum CodingKeys: String, CodingKey {
        case id, type, label, vkCode, modifiers, mouseButton, relX, relY, radiusDp, sprintLock, draggableAim, pressAndLock
    }

    public init(
        id: String,
        type: String,
        label: String,
        vkCode: Int = 0,
        modifiers: Int = 0,
        mouseButton: Int = 1,
        relX: Double,
        relY: Double,
        radiusDp: Int = 24,
        sprintLock: Bool = false,
        draggableAim: Bool = false,
        pressAndLock: Bool = false
    ) {
        self.id = id
        self.type = type
        self.label = label
        self.vkCode = vkCode
        self.modifiers = modifiers
        self.mouseButton = mouseButton
        self.relX = relX
        self.relY = relY
        self.radiusDp = radiusDp
        self.sprintLock = sprintLock
        self.draggableAim = draggableAim
        self.pressAndLock = pressAndLock
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        id = try c.decode(String.self, forKey: .id)
        type = try c.decode(String.self, forKey: .type)
        label = try c.decode(String.self, forKey: .label)
        vkCode = try c.decodeIfPresent(Int.self, forKey: .vkCode) ?? 0
        modifiers = try c.decodeIfPresent(Int.self, forKey: .modifiers) ?? 0
        mouseButton = try c.decodeIfPresent(Int.self, forKey: .mouseButton) ?? 1
        relX = try c.decode(Double.self, forKey: .relX)
        relY = try c.decode(Double.self, forKey: .relY)
        radiusDp = try c.decodeIfPresent(Int.self, forKey: .radiusDp) ?? 24
        sprintLock = try c.decodeIfPresent(Bool.self, forKey: .sprintLock) ?? false
        draggableAim = try c.decodeIfPresent(Bool.self, forKey: .draggableAim) ?? false
        pressAndLock = try c.decodeIfPresent(Bool.self, forKey: .pressAndLock) ?? false
    }
}

public struct ExtendedKeyboardCatalog: Codable, Sendable {
    public var layouts: [String: ExtendedKeyboardLayout]
}

public struct ExtendedKeyboardLayout: Codable, Equatable, Sendable {
    public var title: String
    public var rows: [[ExtendedKeySpec]]
}

public struct ExtendedKeySpec: Codable, Equatable, Sendable {
    public var label: String
    public var vk: Int
    public var mod: Int
    public var sticky: Bool
    public var modBit: Int
    public var text: String?
    public var weight: Double

    enum CodingKeys: String, CodingKey { case label, vk, mod, sticky, modBit, text, weight }

    public init(label: String, vk: Int = 0, mod: Int = 0, sticky: Bool = false, modBit: Int = 0, text: String? = nil, weight: Double = 1.0) {
        self.label = label
        self.vk = vk
        self.mod = mod
        self.sticky = sticky
        self.modBit = modBit
        self.text = text
        self.weight = weight
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        label = try c.decode(String.self, forKey: .label)
        vk = try c.decodeIfPresent(Int.self, forKey: .vk) ?? 0
        mod = try c.decodeIfPresent(Int.self, forKey: .mod) ?? 0
        sticky = try c.decodeIfPresent(Bool.self, forKey: .sticky) ?? false
        modBit = try c.decodeIfPresent(Int.self, forKey: .modBit) ?? 0
        text = try c.decodeIfPresent(String.self, forKey: .text)
        weight = try c.decodeIfPresent(Double.self, forKey: .weight) ?? 1.0
    }
}

public enum AuroraVkPlanRepository {
    public static func loadBuiltInPresets() -> [VkPlanPreset] {
        if let url = Bundle.module.url(forResource: "default_vk_plans", withExtension: "json"),
           let data = try? Data(contentsOf: url),
           let catalog = try? JSONDecoder().decode(VkPlanCatalog.self, from: data),
           !catalog.presets.isEmpty {
            return catalog.presets
        }
        return fallbackPresets
    }

    public static func loadKeyboards() -> [String: ExtendedKeyboardLayout] {
        if let url = Bundle.module.url(forResource: "aurora_keyboards", withExtension: "json"),
           let data = try? Data(contentsOf: url),
           let catalog = try? JSONDecoder().decode(ExtendedKeyboardCatalog.self, from: data),
           !catalog.layouts.isEmpty {
            return catalog.layouts
        }
        return fallbackKeyboards
    }

    public static func exportPresetJSON(_ preset: VkPlanPreset) -> String {
        let enc = JSONEncoder()
        enc.outputFormatting = [.prettyPrinted, .sortedKeys]
        guard let data = try? enc.encode(preset), let str = String(data: data, encoding: .utf8) else { return "{}" }
        return str
    }

    public static func importPresetJSON(_ raw: String) -> VkPlanPreset? {
        guard let data = raw.data(using: .utf8) else { return nil }
        return try? JSONDecoder().decode(VkPlanPreset.self, from: data)
    }

    public static let fallbackPresets: [VkPlanPreset] = [
        VkPlanPreset(
            id: "fps-pro",
            name: "FPS 战术竞技",
            subtitle: "WASD 疾跑轮盘 + 划屏开火 + 跳跃换弹",
            controls: [
                VkControlSpec(id: "move_wheel", type: "direction_wheel", label: "WASD", relX: 18, relY: 68, radiusDp: 68, sprintLock: true),
                VkControlSpec(id: "mouse_left", type: "mouse_button", label: "开火", mouseButton: 1, relX: 82, relY: 68, radiusDp: 36, draggableAim: true),
                VkControlSpec(id: "mouse_right", type: "mouse_button", label: "开镜", mouseButton: 3, relX: 90, relY: 44, radiusDp: 26),
                VkControlSpec(id: "key_space", type: "single_key", label: "跳跃", vkCode: 32, relX: 73, relY: 82, radiusDp: 24),
                VkControlSpec(id: "key_r", type: "single_key", label: "换弹", vkCode: 82, relX: 74, relY: 48, radiusDp: 22),
            ]
        ),
    ]

    public static let fallbackKeyboards: [String: ExtendedKeyboardLayout] = [
        "windows": ExtendedKeyboardLayout(
            title: "Windows 全键盘",
            rows: [[
                ExtendedKeySpec(label: "Esc", vk: 27),
                ExtendedKeySpec(label: "Tab", vk: 9),
                ExtendedKeySpec(label: "Win", vk: 91, sticky: true, modBit: 8),
                ExtendedKeySpec(label: "Ctrl", vk: 17, sticky: true, modBit: 2),
                ExtendedKeySpec(label: "Alt", vk: 18, sticky: true, modBit: 4),
                ExtendedKeySpec(label: "Shift", vk: 16, sticky: true, modBit: 1),
                ExtendedKeySpec(label: "Del", vk: 46),
                ExtendedKeySpec(label: "Enter", vk: 13, weight: 1.4),
            ]]
        ),
        "macos": ExtendedKeyboardLayout(
            title: "macOS 快捷键",
            rows: [[
                ExtendedKeySpec(label: "Esc", vk: 27),
                ExtendedKeySpec(label: "⌘Space", vk: 32, mod: 8),
                ExtendedKeySpec(label: "⌘Tab", vk: 9, mod: 8),
                ExtendedKeySpec(label: "⌘C", vk: 67, mod: 8),
                ExtendedKeySpec(label: "⌘V", vk: 86, mod: 8),
                ExtendedKeySpec(label: "⌘Z", vk: 90, mod: 8),
                ExtendedKeySpec(label: "Return", vk: 13, weight: 1.4),
            ]]
        ),
        "terminal": ExtendedKeyboardLayout(
            title: "极客终端",
            rows: [[
                ExtendedKeySpec(label: "Esc", vk: 27),
                ExtendedKeySpec(label: "Tab", vk: 9),
                ExtendedKeySpec(label: "Ctrl+C", vk: 67, mod: 2),
                ExtendedKeySpec(label: "tmux ^B", vk: 66, mod: 2),
                ExtendedKeySpec(label: "|", text: "|"),
                ExtendedKeySpec(label: "~", text: "~"),
                ExtendedKeySpec(label: "↑", vk: 38),
                ExtendedKeySpec(label: "↓", vk: 40),
            ]]
        ),
    ]
}

// MARK: - Device, Apps, Sidecar Tools & Active Session

public struct AccountProfile: Identifiable, Equatable, Codable, Sendable {
    public let id: String
    public var name: String
    public var login: String
    public var network: String
    public var address: String
    public var avatarUrl: String?

    // Display metadata must not invalidate the active account's device bindings.
    public static func == (lhs: Self, rhs: Self) -> Bool {
        lhs.id == rhs.id && lhs.name == rhs.name && lhs.login == rhs.login &&
            lhs.network == rhs.network && lhs.address == rhs.address
    }

    public init(id: String, name: String, login: String, network: String, address: String) {
        self.id = id
        self.name = name
        self.login = login
        self.network = network
        self.address = address
    }

    public var initial: String {
        let ch = String(name.trimmingCharacters(in: .whitespacesAndNewlines).prefix(1))
        return ch.isEmpty ? "A" : ch
    }
}

public struct RemoteDisplay: Identifiable, Equatable, Sendable {
    public let id: String
    public let name: String
    public let width: Int
    public let height: Int
    public let refreshRate: Double
    public let wallpaperId: String
    public let isVirtual: Bool
    public var selectable: Bool = false
    public var removable: Bool = false

    public init(
        id: String,
        name: String,
        width: Int = 1920,
        height: Int = 1080,
        refreshRate: Double = 60,
        wallpaperId: String = "mountain-valley",
        isVirtual: Bool = false
    ) {
        self.id = id
        self.name = name
        self.width = width
        self.height = height
        self.refreshRate = refreshRate
        self.wallpaperId = wallpaperId
        self.isVirtual = isVirtual
    }
}

public struct SunshineAppEntry: Identifiable, Equatable, Sendable {
    public let id: Int
    public let title: String
    public let subtitle: String
    public let isDesktop: Bool
    public let hdrSupported: Bool

    public init(id: Int, title: String, subtitle: String = "", isDesktop: Bool = false, hdrSupported: Bool = true) {
        self.id = id
        self.title = title
        self.subtitle = subtitle
        self.isDesktop = isDesktop
        self.hdrSupported = hdrSupported
    }
}

public struct AuroraDevice: Identifiable, Equatable, Sendable {
    public let id: String
    public var name: String
    public var platform: String
    public var online: Bool
    public var canStream: Bool
    public var lanAddress: String?
    public var tailscaleAddress: String?
    public var publicIPv6: String?
    public var macAddress: String?
    public var hostUuid: String
    public var certSha256Hex: String?
    public var supportsPower: Bool
    public var supportsFiles: Bool
    public var supportsClipboard: Bool
    public var supportsTerminal: Bool
    public var supportsPrivacy: Bool
    public var wallpaperId: String
    public var displays: [RemoteDisplay]
    public var apps: [SunshineAppEntry]

    // Stock Aurora Desktop ID derived from the app name and packaged desktop.png.
    static let desktopAppID = 881448767
    public static let defaultApps: [SunshineAppEntry] = [
        SunshineAppEntry(id: desktopAppID, title: "桌面", subtitle: "完整桌面远控", isDesktop: true),
    ]

    public var serverCodecModeSupport: Int32
    private var features: Int32 { aurora_video_features(UInt32(bitPattern: serverCodecModeSupport)) }
    public var hostSupportsAv1: Bool { features & Int32(AURORA_HOST_AV1) != 0 }
    public var hostSupportsHevc: Bool { features & Int32(AURORA_HOST_HEVC) != 0 }
    public var hostSupportsHdr10: Bool { features & Int32(AURORA_HOST_HDR) != 0 }
    public var hostSupportsYuv444: Bool { features & Int32(AURORA_HOST_444) != 0 }

    public init(
        id: String,
        name: String,
        platform: String = "unknown",
        online: Bool,
        canStream: Bool = true,
        lanAddress: String? = nil,
        tailscaleAddress: String? = nil,
        macAddress: String? = nil,
        hostUuid: String? = nil,
        certSha256Hex: String? = nil,
        serverCodecModeSupport: Int32 = 1,
        supportsPower: Bool = false,
        supportsFiles: Bool = false,
        supportsClipboard: Bool = false,
        supportsTerminal: Bool = false,
        supportsPrivacy: Bool = false,
        wallpaperId: String = "mountain-valley",
        displays: [RemoteDisplay] = [
            RemoteDisplay(id: "primary", name: "主显示器", width: 1920, height: 1080, refreshRate: 60, wallpaperId: "mountain-valley"),
        ],
        apps: [SunshineAppEntry] = AuroraDevice.defaultApps
    ) {
        self.id = id
        self.name = name
        self.platform = platform
        self.online = online
        self.canStream = canStream
        self.lanAddress = lanAddress
        self.tailscaleAddress = tailscaleAddress
        self.macAddress = macAddress
        self.hostUuid = hostUuid ?? id
        self.certSha256Hex = certSha256Hex
        self.serverCodecModeSupport = serverCodecModeSupport
        self.supportsPower = supportsPower
        self.supportsFiles = supportsFiles
        self.supportsClipboard = supportsClipboard
        self.supportsTerminal = supportsTerminal
        self.supportsPrivacy = supportsPrivacy
        self.wallpaperId = wallpaperId
        self.displays = displays
        self.apps = apps
    }
}

public struct PortForwardRuleItem: Identifiable, Equatable, Decodable, Sendable {
    public let id: String
    public let label: String
    public let deviceName: String
    public let targetHost: String
    public let remotePort: Int
    public let localPort: Int
    public let viaTailnet: Bool
}

public struct TerminalLineItem: Identifiable, Equatable, Sendable {
    public let id: Int64
    public let text: String
    public let isCommand: Bool
    public let isSystem: Bool
}

public struct TransferQueueItem: Identifiable, Equatable, Sendable {
    public let id: String
    public let fileName: String
    public let sizeBytes: Int64
    public let directionUpload: Bool
    public let statusLabel: String
    public let sha256Short: String?
}

public struct WallpaperChoice: Identifiable, Equatable, Sendable {
    public let id: String
    public let title: String
    public let customImageData: Data?

    public var isCustom: Bool { customImageData != nil }

    public init(id: String, title: String, customImageData: Data? = nil) {
        self.id = id
        self.title = title
        self.customImageData = customImageData
    }

    public static let auroraDefault = WallpaperChoice(id: "aurora-gradient", title: "Aurora 默认")
    public static let builtInPresets: [WallpaperChoice] = [
        WallpaperChoice(id: "mountain-valley", title: "晴空山谷"),
        WallpaperChoice(id: "forest-path", title: "林间小径"),
        WallpaperChoice(id: "blossom-grove", title: "花树下"),
        WallpaperChoice(id: "ginkgo-lakeside", title: "银杏湖畔"),
        WallpaperChoice(id: "baikal-piano", title: "冰湖钢琴"),
        WallpaperChoice(id: "baikal-accordion", title: "冰湖手风琴"),
        WallpaperChoice(id: "sunflower-field", title: "向日葵花田"),
        WallpaperChoice(id: "sunset-sky", title: "逆光云海"),
    ]
}

func streamMbps(_ kbps: Int) -> String {
    kbps % 1000 == 0 ? String(kbps / 1000) : String(Double(kbps) / 1000)
}

struct StreamReceiveStats: Equatable, Sendable {
    let fpsHundredths: Int
    let receivedKbps: Int
    var rttMs: Int? = nil

    var lossHundredths: Int? = nil
    var decodeUs: Int? = nil
    var poor = false
    var history: [Int32] = []

    static func current() -> Self? {
        var sample = aurora_network_sample_t()
        var history = [Int32](repeating: -1, count: Int(AURORA_RTT_SAMPLES))
        guard aurora_ml_performance(&sample, &history) else { return nil }
        return Self(fpsHundredths: Int(sample.fpsHundredths), receivedKbps: Int(sample.receivedKbps),
                    rttMs: sample.rttMs < 0 ? nil : Int(sample.rttMs),
                    lossHundredths: sample.lossHundredths < 0 ? nil : Int(sample.lossHundredths),
                    decodeUs: sample.decodeUs < 0 ? nil : Int(sample.decodeUs),
                    poor: sample.poor, history: history)
    }
}

enum StreamConnectionPhase: String, Sendable, CaseIterable {
    case route = "正在选择线路…"
    case verify = "正在验证设备…"
    case launch = "正在启动远程桌面…"
    case receive = "正在接收画面…"
}

public struct ActiveStreamSession: Equatable, Sendable {
    // Only a fresh user connection arms this overlay. Nil stays nil during
    // display changes, settings restarts and transport recovery.
    var connectionPhase: StreamConnectionPhase?

    mutating func advanceConnection(to next: StreamConnectionPhase?) {
        switch (connectionPhase, next) {
        case (.route, .verify), (.verify, .launch), (.launch, .receive), (.receive, nil):
            connectionPhase = next
        default: break
        }
    }

    var playbackActive = false
    var nativeTouchNegotiated = false

    var nativeTouchAvailable: Bool {
        playbackActive && displayEpoch != nil && !watchOnly &&
            aurora_native_touch_available(device.platform, nativeTouchNegotiated)
    }

    func effectiveInputMode(_ preference: TouchInputMode) -> TouchInputMode {
        preference == .nativeTouch && !nativeTouchAvailable ? .directTouch : preference
    }

    var inputModeRows: [[TouchInputMode]] {
        let modes = TouchInputMode.allCases.filter { $0 != .nativeTouch || nativeTouchAvailable }
        return stride(from: 0, to: modes.count, by: 2).map { Array(modes.dropFirst($0).prefix(2)) }
    }
    // Control requests always use this playback's pinned endpoint. Keep LAN
    // and tailnet discovery addresses intact for subsequent path comparisons.
    var controlHost: String?
    var allowsRouteSwitch: Bool {
        !watchOnly && !switchingDisplay && pendingFps == nil && pendingResolution == nil &&
        pendingBitrateKbps == nil && !restoringBitrate && !privacyBusy && !privacyRestoring &&
        safety.phase != .changing && safety.gainPhase != .changing
    }
    var controlDevice: AuroraDevice {
        var endpoint = device
        if let controlHost {
            endpoint.lanAddress = controlHost
            endpoint.tailscaleAddress = nil
        }
        return endpoint
    }
    var receiveStats: StreamReceiveStats?
    var mediaPathLabel: String?
    var mediaPathSuffix: String { mediaPathLabel.map { " · \($0)" } ?? "" }
    var receiveFPSLabel: String {
        guard let sample = receiveStats else { return "—" }
        let tenths = (sample.fpsHundredths + 5) / 10
        return "\(tenths / 10).\(tenths % 10)"
    }
    var receiveMbpsLabel: String { receiveStats.map { streamMbps($0.receivedKbps) } ?? "—" }

    // Only repeatable settings belong here. Keep transport state and confirmed values separate.
    struct Choices: Equatable, Sendable {
        var resolution: HostResolutionMode?
        var fps: Int?
        var chroma: VideoChroma?
        var video: VideoIntent?
        var bitrate: Int?
        var adaptive: Bool?

        enum Change: Equatable {
            case bitrate(Int), adaptive(Bool), resolution(HostResolutionMode), fps(Int), chroma(VideoChroma), video(VideoIntent)
        }

        mutating func takeNext(settled: Bool) -> Change? {
            if let bitrate { self.bitrate = nil; return .bitrate(bitrate) }
            if let adaptive { self.adaptive = nil; return .adaptive(adaptive) }
            guard settled else { return nil }
            if let resolution { self.resolution = nil; return .resolution(resolution) }
            if let fps { self.fps = nil; return .fps(fps) }
            if let video { self.video = nil; return .video(video) }
            if let chroma { self.chroma = nil; return .chroma(chroma) }
            return nil
        }
    }
    var choices = Choices()
    var lastPrivacy: PrivacyProtectionMode?
    var desiredPrivacy: PrivacyProtectionMode?
    var selectedPrivacy: PrivacyProtectionMode? {
        desiredPrivacy ?? (privacyConfirmed ? privacyMode : lastPrivacy)
    }

    mutating func settlePrivacy(action: Int32, confirmed: PrivacyProtectionMode?) -> PrivacyProtectionMode? {
        privacyBusy = false
        privacyConfirmed = confirmed != nil
        if let confirmed {
            privacyMode = confirmed
            lastPrivacy = confirmed
        }
        if let target = desiredPrivacy, target.protocolMode != action, target != confirmed,
           device.supportsPrivacy, !watchOnly, target != .displayOff || privacyDisplayOff {
            return target
        }
        desiredPrivacy = nil
        return nil
    }

    mutating func clearSettingChoices() {
        choices = .init()
        desiredPrivacy = nil
        lastPrivacy = nil
        confirmedChroma = nil
        safety = .init()
    }

    var localFormats: UInt32 = 0
    var pendingVideo: VideoIntent?
    var selectedHDR: Bool { choices.video?.hdr ?? pendingVideo?.hdr ?? hdrActive }
    var confirmedChroma: VideoChroma?
    var selectedChroma: VideoChroma? {
        if let choice = choices.video?.chroma ?? choices.chroma { return choice }
        return pendingChroma ?? confirmedChroma ?? displayInventory?.videoChroma
    }

    // Preview against the current capabilities without the in-flight quality gates.
    // Actual dispatch always rebuilds the plan against a settled inventory.
    var qualityPreview: Self {
        var copy = self
        if pendingResolution != nil { copy.switchingDisplay = false }
        copy.pendingResolution = nil
        copy.pendingChroma = nil
        copy.pendingVideo = nil
        copy.pendingFps = nil
        copy.pendingBitrateKbps = nil
        copy.restoringBitrate = false
        return copy
    }

    func offersFps(_ value: Int) -> Bool {
        let preview = qualityPreview
        return preview.cadenceCommand(value) != nil ||
            ((pendingFps != nil || choices.fps != nil) && preview.canEditDisplays &&
             displayInventory?.canSetFps == true && displayInventory?.videoFps == Int32(exactly: value))
    }

    func videoIntent(hdr: Bool? = nil, chroma: VideoChroma? = nil) -> VideoIntent {
        let pending = choices.video ?? pendingVideo
        return VideoIntent(hdr: hdr ?? pending?.hdr ?? hdrActive,
                           chroma: chroma ?? pending?.chroma ?? selectedChroma ?? .c420, hdrLast: hdr != nil)
    }

    func videoPlan(_ intent: VideoIntent, mode: HostResolutionMode) -> DisplayInventory.Resize? {
        guard canRunAdaptiveBitrate, canEditDisplays, let inventory = displayInventory,
              inventory.active?.id == UInt32(activeDisplay.id) else { return nil }
        if inventory.videoFormats != nil {
            return inventory.formatChange(intent, mode: mode, local: localFormats)
        }
        guard intent.hdr == hdrActive else { return nil }
        return inventory.chromaChange(intent.chroma, mode: mode, supports444: supports444)
    }

    func offersHDR(_ value: Bool, mode: HostResolutionMode) -> Bool {
        let preview = qualityPreview
        guard preview.canRunAdaptiveBitrate, preview.canEditDisplays, displayInventory?.videoFormats != nil else { return false }
        return preview.videoPlan(videoIntent(hdr: value), mode: mode) != nil ||
            ((pendingVideo != nil || choices.video != nil) && hdrActive == value)
    }

    func offersChroma(_ value: VideoChroma, mode: HostResolutionMode) -> Bool {
        let preview = qualityPreview
        if displayInventory?.videoFormats != nil {
            return preview.videoPlan(videoIntent(chroma: value), mode: mode) != nil ||
                ((pendingVideo != nil || choices.video != nil) && preview.canRunAdaptiveBitrate &&
                    preview.canEditDisplays && displayInventory?.videoChroma == value)
        }
        return preview.chromaPlan(value, mode: mode) != nil ||
            ((pendingChroma != nil || choices.chroma != nil) && preview.canRunAdaptiveBitrate &&
             preview.canEditDisplays && displayInventory?.canConfigureChroma == true &&
             displayInventory?.videoChroma == value && (value == .c420 || supports444))
    }

    var restoringBitrate = false
    var canAdjustBitrate: Bool {
        playbackActive && displayEpoch != nil && !watchOnly && !switchingDisplay && !restoringBitrate &&
            pendingChroma == nil && pendingResolution == nil && pendingFps == nil
    }
    var canRunAdaptiveBitrate: Bool { canAdjustBitrate && pendingBitrateKbps == nil }

    public var pendingBitrateKbps: Int? = nil
    public var pendingFps: Int? = nil
    var pendingChroma: VideoChroma?
    var supports444 = false
    var pendingResolution: HostResolutionMode?
    var frameWidth: Int
    var frameHeight: Int
    var displayEpoch: UUID?
    var displayInventory: DisplayInventory?

    var selectedDisplayID: String? {
        displayInventory?.activeDisplayId == nil ? nil : activeDisplay.id
    }

    var canSwitchDisplay: Bool {
        displayEpoch != nil && displayInventory?.active != nil &&
            displayInventory?.settled == true && !watchOnly && !switchingDisplay && !restoringBitrate && pendingResolution == nil
    }

    var canEditDisplays: Bool { canSwitchDisplay && pendingFps == nil }

    func resizePlan(_ mode: HostResolutionMode) -> DisplayInventory.Resize? {
        guard canEditDisplays, let inventory = displayInventory,
              inventory.active?.id == UInt32(activeDisplay.id) else { return nil }
        return inventory.resize(mode)
    }

    func chromaPlan(_ target: VideoChroma, mode: HostResolutionMode) -> DisplayInventory.Resize? {
        guard canRunAdaptiveBitrate, canEditDisplays, let inventory = displayInventory,
              inventory.active?.id == UInt32(activeDisplay.id) else { return nil }
        return inventory.chromaChange(target, mode: mode, supports444: supports444)
    }

    func cadenceCommand(_ fps: Int) -> DisplayInventory.Command? {
        guard canEditDisplays, StreamPreferences.frameRates.contains(fps), let target = UInt32(activeDisplay.id), let rate = Int32(exactly: fps),
              displayInventory?.videoFps != rate else { return nil }
        return displayInventory?.cadence(target: target, fps: rate)
    }

    func acceptsDisplayAction(from source: Self) -> Bool {
        canSwitchDisplay && source.canSwitchDisplay && displayEpoch == source.displayEpoch &&
            displayInventory == source.displayInventory
    }

    mutating func confirmVideoFormat(_ format: UInt32, hdrSignal: Bool) {
        guard let codec = AuroraVideoCodec(format: Int32(bitPattern: format)),
              let chroma = VideoChroma(rawValue: UInt32(aurora_video_format_chroma(format))) else { return }
        codecLabel = codec.option.rawValue
        confirmedChroma = chroma
        chromaLabel = chroma.title
        hdrActive = hdrSignal && aurora_video_format_hdr(format)
    }

    mutating func updateDisplays(_ result: DisplayInventory?, flow: DisplayInventory.Flow, busy: Bool) {
        pendingVideo = flow.resize?.intent
        pendingChroma = flow.resize?.chroma
        pendingResolution = flow.resize?.mode
        pendingFps = flow.pendingFps.map { Int($0) }
        switchingDisplay = busy && !flow.waitingForCadence
        // A pending cadence list can have status "ok" but no selectable rows.
        // Keep the last actionable inventory until a settled reply replaces it.
        if flow.resize != nil || (flow.waitingForCadence && result?.settled != true) { return }
        if result?.settled == true && result?.videoFormat == nil { confirmedChroma = result?.videoChroma }
        displayInventory = result
        guard let result else { return }
        sessionDisplays = result.displays.map { $0.display(canSelect: result.canSelect) }
        canCreateDisplay = result.canCreate && result.settled
        if let active = result.active, result.settled {
            if result.videoFormat == nil, let chroma = result.videoChroma { chromaLabel = chroma.title }
            activeDisplay = active.display(canSelect: result.canSelect)
            if let w = result.videoWidth, let h = result.videoHeight, let rate = result.videoFps,
               aurora_video_format_valid(w, h, rate) {
                frameWidth = Int(w)
                frameHeight = Int(h)
                resolutionLabel = "\(w)×\(h)"
            }
        }
    }

    var physicalFallback: RemoteDisplay? {
        sessionDisplays.first { !$0.isVirtual && $0.selectable }
    }

    func canRemove(_ display: RemoteDisplay) -> Bool {
        canEditDisplays && display.isVirtual && sessionDisplays.contains(display) &&
            (activeDisplay.id == display.id ? physicalFallback != nil : display.removable)
    }
    var safety = SessionSafetyState()
    public var device: AuroraDevice
    public var activeApp: SunshineAppEntry
    public var watchOnly: Bool
    public var activeDisplay: RemoteDisplay
    public var sessionDisplays: [RemoteDisplay]
    public var canCreateDisplay = false
    public var switchingDisplay = false
    public var privacyMode: PrivacyProtectionMode
    var privacyConfirmed = false
    var privacyBusy = false
    var privacyRestoring = false
    var privacyDisplayOff = false
    public var resolutionLabel: String
    public var codecLabel: String
    public var chromaLabel: String
    public var hdrActive: Bool
    public var fps: Int
    public var bitrateKbps: Int
    public var rttMs: Int
    public var cursorX: CGFloat
    public var cursorY: CGFloat
    public var zoomScale: CGFloat
    public var panOffset: CGSize
    public var audioMuted: Bool
    public var extendedKeyboardVisible: Bool
    public var activeKeyboardKey: String
    public var stickyModifiers: Int
    public var editingVkLayout: Bool
    public var activeWheelMask: UInt8

    public var statusText: String { watchOnly ? "观看模式" : "已连接" }
    var latencyLabel: String { receiveStats?.rttMs.map { String($0) } ?? "—" }
    public var capsuleSummary: String { "\(latencyLabel)ms · \(receiveFPSLabel) FPS" }
    public var hudText: String {
        "\(resolutionLabel) · \(receiveFPSLabel) FPS · \(codecLabel) \(chromaLabel)\(hdrActive ? " HDR10" : "") · \(receiveMbpsLabel) Mbps\(mediaPathSuffix)"
    }

    public init(
        device: AuroraDevice,
        activeApp: SunshineAppEntry? = nil,
        watchOnly: Bool = false,
        resolutionLabel: String = "1080p",
        codecLabel: String = "AV1",
        chromaLabel: String = "4:2:0",
        hdrActive: Bool = false,
        fps: Int? = nil,
        bitrateKbps: Int? = nil,
        rttMs: Int = 4
    ) {
        self.device = device
        self.activeApp = activeApp ?? device.apps.first ?? AuroraDevice.defaultApps[0]
        self.watchOnly = watchOnly
        self.activeDisplay = device.displays.first ?? RemoteDisplay(id: "1", name: "主显示器")
        self.sessionDisplays = device.displays
        self.privacyMode = .off
        self.resolutionLabel = resolutionLabel
        let dimensions = resolutionLabel.split(separator: "×").compactMap { Int($0) }
        frameWidth = dimensions.count == 2 ? dimensions[0] : activeDisplay.width
        frameHeight = dimensions.count == 2 ? dimensions[1] : activeDisplay.height
        self.codecLabel = codecLabel
        self.chromaLabel = chromaLabel
        self.hdrActive = hdrActive
        self.fps = fps ?? StreamPreferences.defaultFPS
        self.bitrateKbps = bitrateKbps ?? StreamPreferences.defaultBitrate(.followHost, fps: fps ?? StreamPreferences.defaultFPS)
        self.rttMs = rttMs
        self.cursorX = 0.5
        self.cursorY = 0.5
        self.zoomScale = 1.0
        self.panOffset = .zero
        self.audioMuted = false
        self.extendedKeyboardVisible = false
        self.activeKeyboardKey = device.platform.caseInsensitiveCompare("macOS") == .orderedSame ? "macos" : "windows"
        self.stickyModifiers = 0
        self.editingVkLayout = false
        self.activeWheelMask = 0
    }
}
