// SPDX-License-Identifier: GPL-3.0-only
import Combine
import CryptoKit
import Foundation
import SwiftUI

@MainActor
public final class AuroraMobileStore: ObservableObject {

    @Published public var currentView: MobileView = .devices
    @Published public var signedIn: Bool = false
    @Published public var activeAccount: AccountProfile? = nil
    @Published public var accounts: [AccountProfile] = []
    @Published public var switchingAccountId: String? = nil
    @Published var browserLoginURL: URL?

    @Published public var devices: [AuroraDevice] = []
    @Published public var hostProfiles: [String: HostStreamProfile] = [:]
    @Published public var devicesRefreshing: Bool = false
    @Published public var accountRefreshing: Bool = false
    @Published public var checkingUpdate: Bool = false

    // Minimal sensible global defaults for newly discovered hosts
    @Published public var defaultInputMode: TouchInputMode = .touchpad {
        didSet { UserDefaults.standard.set(defaultInputMode.rawValue, forKey: "aurora.defaultInput") }
    }
    @Published public var defaultResolution: HostResolutionMode = .p1080 {
        didSet { UserDefaults.standard.set(defaultResolution.rawValue, forKey: "aurora.defaultResolution") }
    }
    @Published public var defaultShowStats = false {
        didSet { UserDefaults.standard.set(defaultShowStats, forKey: "aurora.defaultShowStats") }
    }
    @Published public var lowLatencyDecode: Bool = true

    // `vkplan` & Extended Keyboards
    @Published public var vkPresets: [VkPlanPreset] = AuroraVkPlanRepository.loadBuiltInPresets()
    @Published public var keyboardLayouts: [String: ExtendedKeyboardLayout] = AuroraVkPlanRepository.loadKeyboards()

    // Real Sidecar Productivity State (`AuroraAgent` + `tsnet` — zero mock history!)
    @Published public var terminalSessionId: String? = nil
    @Published public var terminalConnected: Bool = false
    @Published public var terminalLines: [TerminalLineItem] = []
    @Published public var portForwards: [PortForwardRuleItem] = []
    @Published public var remoteFiles: [TransferQueueItem] = []
    @Published public var remoteClipboardPreview: String = ""

    @Published public var activeSheet: SheetKind? = nil
    @Published public var selectedDeviceId: String = ""
    @Published public var pendingPowerAction: PowerActionKind? = nil

    @Published public var savedWallpaper: WallpaperChoice = .auroraDefault
    @Published public var draftWallpaper: WallpaperChoice = .auroraDefault
    @Published public var savingWallpaper: Bool = false

    @Published public var activeSession: ActiveStreamSession? = nil
    @Published public var toastMessage: String? = nil

    public let streamEngine = AuroraAppleStreamEngine()
    public let agentClient = AuroraAgentClient()
    private let bridge = AuroraNativeBridge.shared
    private var toastTask: Task<Void, Never>?
    private var bitrateTask: Task<Void, Never>?
    private var privacyTask: Task<Void, Never>?
    private var streamEpoch = UUID()
    private var accountRead: Task<Void, Never>?
    private var lineSeq: Int64 = 1
    private var terminalReadOffset: Int64 = 0
    private var lastWheelMask: UInt8 = 0

    public init() {
        let defaults = UserDefaults.standard
        if let m = defaults.string(forKey: "aurora.defaultInput"), let mode = TouchInputMode(rawValue: m) {
            defaultInputMode = mode
        }
        if defaults.object(forKey: "aurora.lowLatencyDecode") != nil {
            lowLatencyDecode = defaults.bool(forKey: "aurora.lowLatencyDecode")
        }
        defaultResolution = HostResolutionMode(rawValue: defaults.string(forKey: "aurora.defaultResolution") ?? "") ?? .p1080
        defaultShowStats = defaults.bool(forKey: "aurora.defaultShowStats")

        let supportDir = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
            ?? URL(fileURLWithPath: NSTemporaryDirectory())
        let tailnetDir = supportDir.appendingPathComponent("AuroraTailnet", isDirectory: true).path
        if bridge.tailnetInit(rootDir: tailnetDir, deviceModel: "iPhone") {
            refreshAccount()
        }

        Task { await discoverSavedHosts() }
    }

    public var selectedDevice: AuroraDevice? {
        devices.first(where: { $0.id == selectedDeviceId }) ?? devices.first
    }

    public func profile(for device: AuroraDevice) -> HostStreamProfile {
        let key = device.hostUuid.isEmpty ? device.id : device.hostUuid
        if let existing = hostProfiles[key] { return existing }
        let keyData = UserDefaults.standard.data(forKey: "aurora.hp.\(key)")
        if let keyData, let decoded = try? JSONDecoder().decode(HostStreamProfile.self, from: keyData) {
            return decoded
        }
        var result = HostStreamProfile(hostKey: key, inputMode: defaultInputMode)
        result.resolutionMode = defaultResolution
        result.showCornerStats = defaultShowStats
        return result
    }

    public func saveHostProfile(_ profile: HostStreamProfile) {
        hostProfiles[profile.hostKey] = profile
        if let encoded = try? JSONEncoder().encode(profile) {
            UserDefaults.standard.set(encoded, forKey: "aurora.hp.\(profile.hostKey)")
        }
    }

    public func activeVkPreset(for profile: HostStreamProfile) -> VkPlanPreset {
        vkPresets.first(where: { $0.id == profile.activeVkPresetId }) ?? vkPresets[0]
    }

    public func navigate(_ view: MobileView, deviceId: String? = nil) {
        if let deviceId { selectedDeviceId = deviceId }
        activeSheet = nil
        toastMessage = nil
        currentView = view
        if view == .terminal {
            connectOrResumeTerminal()
        } else if view == .fileHub {
            refreshRemoteFiles()
        }
    }

    public func openSheet(_ kind: SheetKind, deviceId: String? = nil) {
        if let deviceId { selectedDeviceId = deviceId }
        if kind == .screensaver { draftWallpaper = savedWallpaper }
        activeSheet = kind
    }

    public func closeSheet() {
        activeSheet = nil
    }

    public func showToast(_ text: String, durationSeconds: Double = 2.0) {
        toastTask?.cancel()
        toastMessage = text
        toastTask = Task {
            try? await Task.sleep(nanoseconds: UInt64(durationSeconds * 1_000_000_000))
            if !Task.isCancelled {
                toastMessage = nil
            }
        }
    }

    // MARK: - Real Discovery (Saved Hosts & Tailscale — Zero Mock Data)

    private var savedHostIps: [String] {
        UserDefaults.standard.stringArray(forKey: "aurora.savedDirectIps") ?? []
    }

    public func addDirectHost(_ rawIp: String) {
        let ip = rawIp.trimmingCharacters(in: .whitespacesAndNewlines).components(separatedBy: ":").first ?? ""
        guard !ip.isEmpty else {
            showToast("请输入电脑 IP 地址")
            return
        }
        Task {
            guard let info = await AuroraProtocolService.probeServerInfo(host: ip) else {
                showToast("无法连接 \(ip)，请确认电脑已开启 Aurora 被控服务")
                return
            }
            var ips = savedHostIps
            if !ips.contains(ip) {
                ips.insert(ip, at: 0)
                UserDefaults.standard.set(ips, forKey: "aurora.savedDirectIps")
            }
            let dev = AuroraDevice(
                id: "host-\(info.uniqueId)",
                name: info.hostname,
                online: true,
                canStream: true,
                lanAddress: ip,
                macAddress: info.mac?.isEmpty == false && info.mac != "00:00:00:00:00:00" ? info.mac : nil,
                hostUuid: info.uniqueId,
                serverCodecModeSupport: info.codecSupport
            )
            hostProfiles[dev.hostUuid] = profile(for: dev)
            devices.removeAll { $0.hostUuid == dev.hostUuid || $0.lanAddress == ip }
            devices.insert(dev, at: 0)
            selectedDeviceId = dev.id
            activeSheet = nil
            showToast("已添加「\(dev.name)」")
        }
    }

    public func removeDevice(_ device: AuroraDevice) {
        if let ip = device.lanAddress {
            let updated = savedHostIps.filter { $0 != ip }
            UserDefaults.standard.set(updated, forKey: "aurora.savedDirectIps")
        }
        devices.removeAll { $0.id == device.id }
        activeSheet = nil
        showToast("已移除「\(device.name)」")
    }

    private func discoverSavedHosts() async {
        var found: [AuroraDevice] = []
        for (idx, ip) in savedHostIps.enumerated() {
            let wp = WallpaperChoice.builtInPresets[idx % WallpaperChoice.builtInPresets.count].id
            if let info = await AuroraProtocolService.probeServerInfo(host: ip) {
                let dev = AuroraDevice(
                    id: "host-\(info.uniqueId)",
                    name: info.hostname,
                    online: true,
                    canStream: true,
                    lanAddress: ip,
                    macAddress: info.mac?.isEmpty == false && info.mac != "00:00:00:00:00:00" ? info.mac : nil,
                    hostUuid: info.uniqueId,
                    serverCodecModeSupport: info.codecSupport,
                    wallpaperId: wp
                )
                hostProfiles[dev.hostUuid] = profile(for: dev)
                found.append(dev)
            } else {
                found.append(AuroraDevice(id: "saved-\(ip)", name: ip, online: false, canStream: false, lanAddress: ip, wallpaperId: wp))
            }
        }
        devices = found
        if selectedDeviceId.isEmpty, let first = found.first {
            selectedDeviceId = first.id
        }
    }

    public func refreshDevices() {
        guard !devicesRefreshing else { return }
        devicesRefreshing = true
        Task {
            await discoverSavedHosts()
            try? await Task.sleep(nanoseconds: 350_000_000)
            devicesRefreshing = false
            showToast(devices.isEmpty ? "暂未发现在线电脑" : "设备列表已刷新")
        }
    }

    private struct AccountStatus: Decodable, Sendable {
        let backendState: String
        let authUrl: String
        let activeId: String
        let profiles: [AccountProfile]
    }

    public func refreshAccount() {
        readAccount(waitForLoginURL: false)
    }

    private func readAccount(waitForLoginURL: Bool) {
        accountRead?.cancel()
        browserLoginURL = nil
        accountRefreshing = true
        accountRead = Task {
            defer { if !Task.isCancelled { accountRefreshing = false } }
            let deadline = ContinuousClock.now + .seconds(15)
            repeat {
                let status = await Task.detached {
                    AuroraNativeBridge.shared.tailnetResult("account-status", id: 5, as: AccountStatus.self)
                }.value
                guard !Task.isCancelled else { return }
                guard let status else {
                    showToast("无法读取组网状态")
                    return
                }
                signedIn = status.backendState == "Running"
                accounts = status.profiles
                activeAccount = accounts.first { $0.id == status.activeId }
                guard waitForLoginURL, !signedIn else { return }
                if status.backendState == "NeedsMachineAuth" {
                    showToast("此设备正在等待 Tailscale 管理员批准")
                    return
                }
                if !status.authUrl.isEmpty, let url = URL(string: status.authUrl) {
                    browserLoginURL = url
                    return
                }
                do { try await Task.sleep(for: .seconds(1)) } catch { return }
            } while ContinuousClock.now < deadline
            showToast("暂未收到登录链接，请稍后重试")
        }
    }

    public func wakeDevice(_ device: AuroraDevice) {
        guard let mac = device.macAddress, !mac.isEmpty else {
            showToast("尚未记录该电脑的网卡物理地址")
            return
        }
        let sent = AuroraAgentClient.sendWakeOnLan(macAddress: mac)
        showToast(sent ? "已向「\(device.name)」发送开机唤醒包" : "发送唤醒包失败")
    }

    public func signIn() {
        guard let pending = bridge.tailnetResult("login", id: 1, as: [String: Bool].self)?["pending"] else {
            showToast("无法启动 Tailscale 登录")
            return
        }
        readAccount(waitForLoginURL: pending)
    }

    public func confirmLogout() {
        guard bridge.tailnetResult("logout", id: 2, as: [String: Bool].self) != nil else {
            showToast("无法退出 Tailscale 登录")
            return
        }
        signedIn = false
        accountRead?.cancel()
        accountRefreshing = false
        browserLoginURL = nil
        activeAccount = nil
        switchingAccountId = nil
        portForwards = []
        closeSheet()
        showToast("已退出 Tailscale 登录")
    }

    public func switchAccount(_ profile: AccountProfile) {
        guard switchingAccountId == nil, profile.id != activeAccount?.id else { return }
        switchingAccountId = profile.id
        Task {
            defer { switchingAccountId = nil }
            guard bridge.tailnetResult("switch-profile", id: 3, params: ["profileId": profile.id],
                                       as: [String: String].self)?["activeId"] == profile.id else {
                showToast("无法切换组网账户")
                return
            }
            portForwards = []
            currentView = .account
            refreshAccount()
        }
    }

    public func confirmAddAccount() {
        struct Added: Decodable {
            let profileId: String
            let login: [String: Bool]
        }
        let num = accounts.count + 1
        guard let added = bridge.tailnetResult("add-profile", id: 4, params: ["name": "账户 \(num)"], as: Added.self),
              !added.profileId.isEmpty, let pending = added.login["pending"] else {
            showToast("无法添加组网账户")
            return
        }
        portForwards = []
        closeSheet()
        readAccount(waitForLoginURL: pending)
    }

    // MARK: - Per-Host Settings & Global Defaults

    public func setDefaultInputMode(_ mode: TouchInputMode) {
        defaultInputMode = mode
    }

    public func setLowLatencyDecode(_ enabled: Bool) {
        lowLatencyDecode = enabled
        UserDefaults.standard.set(enabled, forKey: "aurora.lowLatencyDecode")
    }

    public func checkUpdates() {
        guard !checkingUpdate else { return }
        checkingUpdate = true
        Task {
            let message = await AuroraUpdateChecker.checkLatestRelease()
            checkingUpdate = false
            showToast(message)
        }
    }

    public func updateHostVideo(
        resolutionMode: HostResolutionMode? = nil,
        fps: Int? = nil,
        codec: VideoCodecOption? = nil,
        hdrEnabled: Bool? = nil,
        yuv444Enabled: Bool? = nil,
        muteHostSpeakers: Bool? = nil
    ) {
        guard let sess = activeSession else { return }
        var hp = profile(for: sess.device)
        if let resolutionMode { hp.resolutionMode = resolutionMode }
        if let fps { hp.fps = fps }
        if let codec { hp.codec = codec }
        if let hdrEnabled { hp.hdrEnabled = hdrEnabled }
        if let yuv444Enabled { hp.yuv444Enabled = yuv444Enabled }
        if let muteHostSpeakers { hp.muteHostSpeakers = muteHostSpeakers }
        saveHostProfile(hp)
        enterStream(device: sess.device, watchOnly: sess.watchOnly, app: sess.activeApp)
    }

    public func updateHostBitrateKbps(_ kbps: Int) {
        guard let sess = activeSession else { return }
        let target = ((max(500, min(150_000, kbps)) + 250) / 500) * 500
        var hp = profile(for: sess.device)
        guard hp.bitrateKbps != target else { return }
        hp.bitrateKbps = target
        saveHostProfile(hp)
        let epoch = streamEpoch
        bitrateTask?.cancel()
        bitrateTask = Task {
            do { try await Task.sleep(nanoseconds: 200_000_000) } catch { return }
            let applied = await AuroraProtocolService.updateBitrate(for: sess.device, target: target)
            guard !Task.isCancelled, streamEpoch == epoch else { return }
            guard let applied else {
                showToast("远端未确认码率，已保留设置")
                return
            }
            activeSession?.bitrateKbps = applied
        }
    }

    public func updateHostInputMode(_ mode: TouchInputMode) {
        onVkWheelVector(dx: 0, dy: 0)
        guard let sess = activeSession else { return }
        var hp = profile(for: sess.device)
        hp.inputMode = mode
        saveHostProfile(hp)
        bridge.resetTouchpad()
        showToast("已切换为「\(mode.rawValue)」")
    }

    public func updateHostPhoneAudio(_ enabled: Bool) {
        guard var sess = activeSession else { return }
        var hp = profile(for: sess.device)
        hp.playAudioOnPhone = enabled
        saveHostProfile(hp)
        sess.audioMuted = !enabled || hp.streamVolumePercent == 0
        streamEngine.setAudioMuted(!enabled)
        activeSession = sess
    }

    public func updateHostVolume(_ percent: Int) {
        guard let device = activeSession?.device else { return }
        var hp = profile(for: device)
        let volume = min(100, max(0, percent))
        guard hp.playAudioOnPhone, hp.streamVolumePercent != volume else { return }
        hp.streamVolumePercent = volume
        streamEngine.setStreamVolume(volume)
        activeSession?.audioMuted = volume == 0
        saveHostProfile(hp)
    }

    public func updateHostCornerStats(_ enabled: Bool) {
        guard let sess = activeSession else { return }
        var hp = profile(for: sess.device)
        hp.showCornerStats = enabled
        saveHostProfile(hp)
    }

    public func requestPower(_ action: PowerActionKind) {
        pendingPowerAction = action
        activeSheet = .devicePower
    }

    public func confirmPower() {
        guard let device = activeSession?.device ?? selectedDevice, let action = pendingPowerAction else { return }
        closeSheet()
        Task {
            var accepted = false
            if let host = device.lanAddress ?? device.tailscaleAddress {
                accepted = await agentClient.sendPowerAction(host: host, action: action.wireAction)
                if !accepted, action == .lock, activeSession != nil {
                    sendKeyTap(vk: 76, mod: 8, pressed: true)
                    sendKeyTap(vk: 76, mod: 8, pressed: false)
                    accepted = true
                }
                if !accepted, (action == .restart || action == .shutdown), let cert = device.certSha256Hex {
                    accepted = await AuroraProtocolService.sendPinnedControl(
                        host: host,
                        certSha256Hex: cert,
                        path: "aurora-power",
                        query: "action=\(action.wireAction)",
                        includeUniqueId: false
                    ) != nil
                }
            }
            showToast(accepted ? "已向「\(device.name)」执行\(action.rawValue)" : "电脑未响应\(action.rawValue)指令")
        }
    }

    // MARK: - Stream Session Lifecycle

    public func enterStream(device: AuroraDevice, watchOnly: Bool = false, app: SunshineAppEntry? = nil) {
        guard device.online else {
            showToast("电脑当前不在线")
            return
        }
        bridge.resetTouchpad()
        onVkWheelVector(dx: 0, dy: 0)
        selectedDeviceId = device.id

        streamEpoch = UUID()
        let epoch = streamEpoch
        bitrateTask?.cancel()
        privacyTask?.cancel()
        let hp = profile(for: device)
        savedWallpaper = wallpaperForHost(hp.hostKey)
        draftWallpaper = savedWallpaper
        savingWallpaper = false
        let targetApp = app ?? device.apps.first ?? AuroraDevice.defaultApps[0]
        let primaryDisp = device.displays.first ?? RemoteDisplay(id: "primary", name: "主显示器")
        let dims = hp.resolutionMode.resolveDimensions(hostWidth: primaryDisp.width, hostHeight: primaryDisp.height)
        let hw = AuroraAppleStreamEngine.detectHardwareCodecs()
        let resolvedCodec = hp.codec == .auto ? (hw.av1 ? "AV1" : (hw.hevc ? "HEVC" : "H.264")) : hp.codec.rawValue
        let effectiveHdr = hp.hdrEnabled && device.hostSupportsHdr10
        let effective444 = hp.yuv444Enabled && device.hostSupportsYuv444

        streamEngine.setStreamVolume(hp.streamVolumePercent)
        streamEngine.setAudioMuted(!hp.playAudioOnPhone)
        activeSession = ActiveStreamSession(
            device: device,
            activeApp: targetApp,
            watchOnly: watchOnly,
            resolutionLabel: "\(dims.width)×\(dims.height)",
            codecLabel: resolvedCodec,
            chromaLabel: effective444 ? "4:4:4" : "4:2:0",
            hdrActive: effectiveHdr,
            fps: hp.fps,
            bitrateKbps: hp.bitrateKbps,
            rttMs: 3
        )
        activeSession?.audioMuted = !hp.playAudioOnPhone || hp.streamVolumePercent == 0
        activeSheet = nil
        currentView = .stream

        Task {
            guard let host = device.lanAddress ?? device.tailscaleAddress else { return }
            let info = await AuroraProtocolService.probeServerInfo(host: host)
            guard epoch == streamEpoch else { return }
            if let info, var s = activeSession {
                s.rttMs = info.rttMs
                activeSession = s
            }
            if let cert = device.certSha256Hex {
                if let launch = await AuroraProtocolService.launchOrResumeApp(
                    host: host,
                    certSha256Hex: cert,
                    appId: targetApp.id,
                    width: dims.width,
                    height: dims.height,
                    fps: hp.fps,
                    hdrEnabled: effectiveHdr,
                    yuv444Enabled: effective444,
                    muteHostSpeakers: hp.muteHostSpeakers
                ) {
                    guard epoch == streamEpoch else { return }
                    streamEngine.startMoonlightStream(
                        address: host,
                        rtspUrl: launch.sessionUrl0,
                        appVersion: info?.appVersion ?? "7.1.431.-1",
                        serverCodecSupport: info?.codecSupport ?? 0x30301,
                        width: Int32(dims.width),
                        height: Int32(dims.height),
                        fps: Int32(hp.fps),
                        bitrateKbps: Int32(hp.bitrateKbps),
                        codecPref: hp.codec.coreCode,
                        hdrEnabled: effectiveHdr,
                        yuv444Enabled: effective444,
                        surround51: false,
                        watchOnly: watchOnly,
                        riAesKey16: launch.riKey16,
                        riAesIv16: launch.riIv16
                    )
                }
            }
        }
    }

    public func disconnectStream() {
        streamEpoch = UUID()
        bitrateTask?.cancel()
        privacyTask?.cancel()
        savingWallpaper = false
        onVkWheelVector(dx: 0, dy: 0)
        streamEngine.stopSession()
        activeSession = nil
        closeSheet()
        currentView = .devices
    }

    public func selectDisplay(_ display: RemoteDisplay) {
        guard var s = activeSession else { return }
        s.activeDisplay = display
        activeSession = s
        streamEngine.armDisplayBarrier(generation: 1, firstFrame: 1)
        showToast("已切换至「\(display.name)」")
    }

    public func selectPrivacy(_ mode: PrivacyProtectionMode) {
        guard let device = activeSession?.device, let host = device.lanAddress ?? device.tailscaleAddress,
              let cert = device.certSha256Hex else {
            showToast("无法连接被控端")
            return
        }
        let epoch = streamEpoch
        privacyTask?.cancel()
        privacyTask = Task {
            let data = await AuroraProtocolService.sendPinnedControl(host: host, certSha256Hex: cert,
                path: "aurora-session-privacy", query: "action=\(mode.wireAction)")
            guard !Task.isCancelled, epoch == streamEpoch else { return }
            let response = data.flatMap { String(data: $0, encoding: .utf8) }?.trimmingCharacters(in: .whitespacesAndNewlines)
            guard let confirmed = PrivacyProtectionMode.allCases.first(where: { $0.wireAction == response }) else {
                showToast("远端未确认隐私保护状态")
                return
            }
            activeSession?.privacyMode = confirmed
            if confirmed != mode { showToast("远端未应用此模式") }
        }
    }

    private func wallpaperForHost(_ key: String) -> WallpaperChoice {
        guard let id = UserDefaults.standard.string(forKey: "aurora.wallpaper.\(key)") else { return .auroraDefault }
        return WallpaperChoice.builtInPresets.first { $0.id == id } ?? .auroraDefault
    }

    public func savePrivacyScreensaver() {
        guard !savingWallpaper, let device = activeSession?.device else { return }
        let choice = draftWallpaper
        let epoch = streamEpoch
        let hostKey = profile(for: device).hostKey
        savingWallpaper = true
        Task {
            let saved = await AuroraProtocolService.saveAppearance(choice, for: device)
            guard epoch == streamEpoch else { return }
            savingWallpaper = false
            guard saved else {
                showToast("保存失败，已保留所选图片")
                return
            }
            savedWallpaper = choice
            UserDefaults.standard.set(choice.isCustom ? nil : choice.id, forKey: "aurora.wallpaper.\(hostKey)")
            if activeSheet == .screensaver { closeSheet() }
            showToast("隐私屏保已更新")
        }
    }

    // MARK: - Touchpad, Keyboard & `vkplan`

    public func handleTouchpadMove(delta: CGSize, dtMs: Float, stageWidth: CGFloat) {
        guard var s = activeSession, !s.watchOnly else { return }
        let step = bridge.stepTouchpad(
            deltaPt: delta,
            dtMs: dtMs,
            remoteWidth: s.activeDisplay.width,
            stageWidthPt: stageWidth
        )
        guard step.dx != 0 || step.dy != 0 else { return }
        streamEngine.sendRelativeMouse(dx: step.dx, dy: step.dy)
        s.cursorX = min(1, max(0, s.cursorX + CGFloat(step.dx) / CGFloat(max(1, s.activeDisplay.width))))
        s.cursorY = min(1, max(0, s.cursorY + CGFloat(step.dy) / CGFloat(max(1, s.activeDisplay.height))))
        activeSession = s
    }

    public func handleTouchpadClick(right: Bool = false) {
        guard let s = activeSession, !s.watchOnly else { return }
        streamEngine.sendMouseClick(rightButton: right)
    }

    public func handleTouchpadScroll(deltaY: CGFloat) {
        guard let s = activeSession, !s.watchOnly else { return }
        let units = bridge.scrollTouchpad(deltaPtY: deltaY, naturalScroll: true)
        if units != 0 {
            streamEngine.sendHighResScroll(units: units)
        }
    }

    public func toggleExtendedKeyboard() {
        guard var s = activeSession else { return }
        s.extendedKeyboardVisible.toggle()
        activeSession = s
    }

    public func switchKeyboardLayout(_ key: String) {
        guard var s = activeSession else { return }
        s.activeKeyboardKey = key
        activeSession = s
    }

    public func toggleStickyModifier(_ modBit: Int) {
        guard var s = activeSession else { return }
        s.stickyModifiers ^= modBit
        let pressed = (s.stickyModifiers & modBit) != 0
        let vk: Int16 = switch modBit {
        case 1: 16
        case 2: 17
        case 4: 18
        case 8: 91
        default: 0
        }
        if vk != 0 {
            streamEngine.sendVirtualKey(vkCode: vk, pressed: pressed, modifiers: Int8(s.stickyModifiers))
        }
        activeSession = s
    }

    public func sendKeyTap(vk: Int, mod: Int, pressed: Bool) {
        guard let s = activeSession, !s.watchOnly, vk > 0 else { return }
        streamEngine.sendVirtualKey(vkCode: Int16(vk), pressed: pressed, modifiers: Int8(mod | s.stickyModifiers))
    }

    public func selectVkPreset(_ preset: VkPlanPreset) {
        onVkWheelVector(dx: 0, dy: 0)
        guard let s = activeSession else { return }
        var hp = profile(for: s.device)
        hp.activeVkPresetId = preset.id
        hp.inputMode = .gamingVkPlan
        saveHostProfile(hp)
        showToast("已切换键位「\(preset.name)」")
    }

    public func toggleVkEditMode() {
        onVkWheelVector(dx: 0, dy: 0)
        guard var s = activeSession else { return }
        var hp = profile(for: s.device)
        hp.inputMode = .gamingVkPlan
        saveHostProfile(hp)
        s.editingVkLayout.toggle()
        activeSession = s
    }

    public func moveVkControl(id: String, relX: Double, relY: Double) {
        guard let s = activeSession else { return }
        let activeId = profile(for: s.device).activeVkPresetId
        guard let pIdx = vkPresets.firstIndex(where: { $0.id == activeId }),
              let cIdx = vkPresets[pIdx].controls.firstIndex(where: { $0.id == id }) else { return }
        vkPresets[pIdx].controls[cIdx].relX = min(94, max(6, relX))
        vkPresets[pIdx].controls[cIdx].relY = min(92, max(8, relY))
    }

    public func onVkWheelVector(dx: Float, dy: Float) {
        guard var s = activeSession, !s.watchOnly else { return }
        let nextMask = bridge.resolveVkWheel(normDx: dx, normDy: dy)
        let diff = lastWheelMask ^ nextMask
        guard diff != 0 else { return }

        let pairs: [(UInt8, Int16)] = [(1, 87), (2, 65), (4, 83), (8, 68), (16, 16)]
        for (bit, vk) in pairs where (diff & bit) != 0 {
            let down = (nextMask & bit) != 0
            streamEngine.sendVirtualKey(vkCode: vk, pressed: down, modifiers: (nextMask & 16) != 0 ? 1 : 0)
        }
        lastWheelMask = nextMask
        s.activeWheelMask = nextMask
        activeSession = s
    }

    public func sendKeyboardText(_ text: String) {
        let trimmed = text.trimmingCharacters(in: .newlines)
        guard !trimmed.isEmpty else { return }
        streamEngine.sendUtf8Text(trimmed)
        showToast("已发送文字到电脑")
    }

    // MARK: - Sidecar Productivity (`AuroraAgent` Terminal, Port-Forward, Files/Clipboard)

    public func connectOrResumeTerminal() {
        guard let device = selectedDevice else { return }
        Task {
            if let host = device.lanAddress ?? device.tailscaleAddress {
                let sessions = await agentClient.listTerminals(host: host)
                let target: AuroraAgentTerminalSession?
                if let existing = sessions.first(where: \.alive) {
                    target = existing
                } else {
                    target = await agentClient.createTerminal(host: host, name: "aurora-ios")
                }
                if let sess = target {
                    let chunk = await agentClient.readTerminal(host: host, sessionId: sess.sessionId, offset: 0)
                    terminalReadOffset = chunk?.nextOffset ?? 0
                    terminalSessionId = sess.sessionId
                    terminalConnected = true
                    lineSeq += 1
                    var lines: [TerminalLineItem] = [
                        TerminalLineItem(id: lineSeq, text: "已连接 \(device.name) 远程终端 (\(sess.shell))", isCommand: false, isSystem: true),
                    ]
                    if let raw = chunk?.data, !raw.isEmpty {
                        for l in raw.split(separator: "\n") {
                            lineSeq += 1
                            lines.append(TerminalLineItem(id: lineSeq, text: String(l), isCommand: false, isSystem: false))
                        }
                    }
                    terminalLines = lines
                    return
                }
            }
            terminalConnected = false
            terminalSessionId = nil
            lineSeq += 1
            terminalLines = [
                TerminalLineItem(id: lineSeq, text: "未能连接到电脑端 AuroraAgent (43827)，请确认电脑已启动伴生代理。", isCommand: false, isSystem: true),
            ]
        }
    }

    public func runTerminalCommand(_ raw: String) {
        let cmd = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !cmd.isEmpty, let device = selectedDevice else { return }
        let prefix = device.platform.caseInsensitiveCompare("macOS") == .orderedSame ? "zsh$ " : "PS> "
        lineSeq += 1
        terminalLines.append(TerminalLineItem(id: lineSeq, text: prefix + cmd, isCommand: true, isSystem: false))

        Task {
            guard let host = device.lanAddress ?? device.tailscaleAddress, let sid = terminalSessionId else {
                lineSeq += 1
                terminalLines.append(TerminalLineItem(id: lineSeq, text: "未建立终端会话，请先重连", isCommand: false, isSystem: true))
                return
            }
            if await agentClient.writeTerminal(host: host, sessionId: sid, data: cmd + "\n") {
                try? await Task.sleep(nanoseconds: 180_000_000)
                if let out = await agentClient.readTerminal(host: host, sessionId: sid, offset: terminalReadOffset), !out.data.isEmpty {
                    terminalReadOffset = out.nextOffset
                    for l in out.data.split(separator: "\n") {
                        lineSeq += 1
                        terminalLines.append(TerminalLineItem(id: lineSeq, text: String(l), isCommand: false, isSystem: false))
                    }
                }
            }
        }
    }

    public func createPortForward(label: String, remotePort: Int, localPort: Int) {
        guard let device = selectedDevice, let targetHost = device.tailscaleAddress ?? device.lanAddress,
              (1...65535).contains(remotePort), (0...65535).contains(localPort) else { return }
        let ruleId = "pf-\(device.id)-\(remotePort)"
        let params: [String: Any] = ["id": ruleId, "label": label, "deviceName": device.name,
                                     "targetHost": targetHost, "remotePort": remotePort, "localPort": localPort]
        guard let item = bridge.tailnetResult("port-forward-start", id: 99, params: params,
                                              as: PortForwardRuleItem.self) else {
            showToast("无法建立端口映射")
            return
        }
        portForwards.removeAll { $0.id == item.id || $0.localPort == item.localPort }
        portForwards.insert(item, at: 0)
        showToast("已映射至本机 127.0.0.1:\(item.localPort)")
    }

    public func stopPortForward(id: String) {
        guard let result = bridge.tailnetResult("port-forward-stop", id: 100, params: ["id": id],
                                                as: [String: Bool].self), let stopped = result["stopped"] else {
            showToast("无法关闭端口映射")
            return
        }
        portForwards.removeAll { $0.id == id }
        showToast(stopped ? "已关闭端口映射" : "端口映射已结束")
    }

    public func refreshRemoteFiles() {
        guard let device = selectedDevice, let host = device.lanAddress ?? device.tailscaleAddress else { return }
        Task {
            if let list = await agentClient.listFiles(host: host, remotePath: ".") {
                let mapped = list.filter { !$0.isDir }.map {
                    TransferQueueItem(id: "remote-\($0.path)", fileName: $0.name, sizeBytes: $0.size, directionUpload: false, statusLabel: "共享目录文件", sha256Short: nil)
                }
                remoteFiles = remoteFiles.filter(\.directionUpload) + mapped
            }
        }
    }

    public func pullRemoteClipboard() async -> String {
        guard let device = activeSession?.device ?? selectedDevice,
              let host = device.lanAddress ?? device.tailscaleAddress,
              let text = await agentClient.getClipboard(host: host) else {
            showToast("未能读取电脑剪贴板")
            return ""
        }
        remoteClipboardPreview = text
        showToast("已复制电脑剪贴板内容")
        return text
    }

    public func pushLocalClipboard(_ text: String) {
        guard !text.isEmpty, let device = activeSession?.device ?? selectedDevice else {
            showToast("本机剪贴板为空")
            return
        }
        Task {
            if let host = device.lanAddress ?? device.tailscaleAddress {
                let ok = await agentClient.setClipboard(host: host, text: text)
                if !ok, activeSession != nil {
                    streamEngine.sendUtf8Text(text)
                }
            }
            remoteClipboardPreview = text
            showToast("已发送剪贴板至「\(device.name)」")
        }
    }

    public func uploadFileData(fileName: String, data: Data) {
        guard let device = selectedDevice else { return }
        let shaShort = SHA256.hash(data: data).prefix(4).map { String(format: "%02x", $0) }.joined()
        Task {
            var ok = false
            if let host = device.lanAddress ?? device.tailscaleAddress {
                ok = await agentClient.uploadFile(host: host, remotePath: fileName, bytes: data)
            }
            guard ok else {
                showToast("上传失败，请确认电脑已启动 AuroraAgent")
                return
            }
            let item = TransferQueueItem(
                id: "up-\(UUID().uuidString.prefix(8))",
                fileName: fileName,
                sizeBytes: Int64(data.count),
                directionUpload: true,
                statusLabel: "已上传",
                sha256Short: shaShort
            )
            remoteFiles.insert(item, at: 0)
            showToast("已上传「\(fileName)」")
        }
    }
}
