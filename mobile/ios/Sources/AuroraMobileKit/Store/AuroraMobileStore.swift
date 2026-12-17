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
    private var displayTask: Task<Void, Never>?
    private var mediaRoute: MobileMediaRoute?
    private var streamEpoch = UUID()
    private var safetyBinding: SessionSafetyBinding?
    private var safetyAppID: Int?
    private var safetyAccountEpoch: UUID?
    private var sessionSafety: SessionSafetyController?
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

    // MARK: - Authenticated device discovery

    @Published public private(set) var companionLockStates: [String: AuroraAgentLockState] = [:]
    private var discoveryTask: Task<Void, Never>?
    private var discoveryID = UUID()
    private var companionEpoch = UUID()
    private var terminalTarget: String?
    private var filesTarget: String?

    private func stopDiscovery() {
        discoveryID = UUID()
        discoveryTask?.cancel()
        discoveryTask = nil
        devicesRefreshing = false
    }

    private func resetCompanions() {
        stopDiscovery()
        if activeSession != nil { disconnectStream() }
        companionEpoch = UUID()
        devices = []
        selectedDeviceId = ""
        companionLockStates = [:]
        terminalTarget = nil
        terminalConnected = false
        terminalSessionId = nil
        terminalLines = []
        filesTarget = nil
        remoteFiles = []
        remoteClipboardPreview = ""
    }

    public func addDirectHost(_ rawIP: String) {
        guard let address = AuroraTLSRoute.literal(rawIP.trimmingCharacters(in: .whitespacesAndNewlines)),
              !AuroraTLSRoute.isTailnet(address) else {
            showToast("请输入电脑局域网 IP 地址")
            return
        }
        guard signedIn, let profile = activeAccount else {
            showToast("请先通过 Tailscale 授权电脑，再添加直连地址")
            return
        }
        let inventory = CompanionInventory.load(profile)
        let candidates = inventory.known.values.filter { binding in
            inventory.direct[address].map { $0 == binding.peerID } ?? true
        }
        guard !candidates.isEmpty else {
            showToast("请先刷新设备并完成 Tailscale 授权")
            return
        }
        let epoch = companionEpoch
        Task {
            for candidate in candidates {
                guard epoch == companionEpoch, activeSheet == .addHost else { return }
                guard let host = await CompanionDiscovery.direct(address, binding: candidate, client: agentClient) else {
                    continue
                }
                guard epoch == companionEpoch, activeSheet == .addHost, signedIn, activeAccount == profile else { return }
                var latest = CompanionInventory.load(profile)
                guard latest.known[candidate.peerID]?.matches(candidate) == true else { return }
                stopDiscovery()
                latest.attach(address, to: host.binding)
                latest.save(profile)
                var device = host.device
                if let previous = devices.first(where: { $0.id == device.id }) {
                    device.tailscaleAddress = previous.tailscaleAddress
                    device.wallpaperId = previous.wallpaperId
                }
                devices.removeAll { $0.id == device.id || $0.lanAddress == address }
                devices.insert(device, at: 0)
                companionLockStates[device.id] = host.lockState
                selectedDeviceId = device.id
                closeSheet()
                showToast("已添加「\(device.name)」")
                return
            }
            if epoch == companionEpoch { showToast("无法验证此地址的宿主证书、配对状态或设备身份") }
        }
    }

    public func removeDevice(_ device: AuroraDevice) {
        stopDiscovery()
        if let profile = activeAccount {
            var inventory = CompanionInventory.load(profile)
            inventory.direct = inventory.direct.filter { inventory.known[$0.value]?.hostUUID != device.hostUuid }
            inventory.save(profile)
        }
        devices.removeAll { $0.id == device.id }
        companionLockStates[device.id] = nil
        closeSheet()
        showToast("已移除「\(device.name)」")
    }

    public func refreshDevices() {
        guard !devicesRefreshing else { return }
        guard signedIn, let profile = activeAccount else {
            refreshAccount()
            return
        }
        discover(profile, peers: nil)
    }

    private func discover(_ profile: AccountProfile, peers: [CompanionPeer]?) {
        stopDiscovery()
        let generation = discoveryID
        devicesRefreshing = true
        discoveryTask = Task {
            defer { if generation == discoveryID { devicesRefreshing = false } }
            let candidates: [CompanionPeer]
            if let peers {
                candidates = peers
            } else {
                let status = await Task.detached {
                    AuroraNativeBridge.shared.tailnetResult("account-status", id: 73, as: AccountStatus.self)
                }.value
                guard generation == discoveryID else { return }
                guard let status, status.backendState == "Running", status.activeId == profile.id,
                      status.profiles.contains(profile) else {
                    resetCompanions()
                    showToast("无法确认当前 Tailscale 账户")
                    return
                }
                candidates = status.peers ?? []
            }
            var inventory = CompanionInventory.load(profile)
            let mesh = await CompanionDiscovery.discover(candidates, known: inventory.known, client: agentClient)
            guard !Task.isCancelled, generation == discoveryID else { return }
            for host in mesh where host.device.online { inventory.known[host.binding.peerID] = host.binding }
            let resolved = await inventory.merge(mesh, client: agentClient)
            guard !Task.isCancelled, generation == discoveryID, signedIn, activeAccount == profile else { return }
            inventory.save(profile)
            var states: [String: AuroraAgentLockState] = [:]
            devices = resolved.enumerated().map { index, host in
                var device = host.device
                let presets = WallpaperChoice.builtInPresets
                device.wallpaperId = presets[index % presets.count].id
                states[device.id] = host.lockState
                return device
            }
            companionLockStates = states
            if selectedDeviceId.isEmpty { selectedDeviceId = devices.first?.id ?? "" }
            if peers == nil { showToast(devices.isEmpty ? "暂未发现已授权的电脑" : "设备列表已刷新") }
        }
    }

    private struct AccountStatus: Decodable, Sendable {
        let backendState: String
        let authUrl: String
        let activeId: String
        let profiles: [AccountProfile]
        let peers: [CompanionPeer]?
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
                let profile = status.profiles.first { $0.id == status.activeId }
                let running = status.backendState == "Running"
                let changed = signedIn != running || activeAccount != profile
                if changed { resetCompanions() }
                signedIn = running
                accounts = status.profiles
                activeAccount = profile
                if running, let profile, changed || currentView == .devices {
                    discover(profile, peers: status.peers ?? [])
                }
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
        resetCompanions()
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
            resetCompanions()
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
        resetCompanions()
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

    private var companionDevice: AuroraDevice? {
        guard signedIn, let profile = activeAccount else { return nil }
        let id = activeSession?.device.id ?? selectedDeviceId
        guard let device = devices.first(where: { $0.id == id }), device.online,
              let pin = device.certSha256Hex, AuroraHostPin(pin) != nil,
              activeSession == nil || activeSession?.device.certSha256Hex == pin,
              CompanionInventory.load(profile).known.values.contains(where: {
                  $0.hostUUID == device.hostUuid && $0.pin == pin
              }) else { return nil }
        return device
    }

    private func stillSelected(_ device: AuroraDevice, epoch: UUID) -> Bool {
        guard epoch == companionEpoch, let current = companionDevice else { return false }
        return current.id == device.id && current.certSha256Hex == device.certSha256Hex
    }

    public func confirmPower() {
        guard let action = pendingPowerAction else { return }
        closeSheet()
        pendingPowerAction = nil
        guard let device = companionDevice, device.supportsPower, activeSession?.watchOnly != true,
              let host = device.lanAddress ?? device.tailscaleAddress, let pin = device.certSha256Hex else {
            showToast("此设备未授权电源控制")
            return
        }
        let epoch = companionEpoch
        Task {
            guard stillSelected(device, epoch: epoch) else { return }
            let accepted = await agentClient.sendPowerAction(host: host, action: action.wireAction, certSha256Hex: pin)
            guard epoch == companionEpoch else { return }
            showToast(accepted ? "「\(device.name)」已接受\(action.rawValue)请求" : "电脑未确认\(action.rawValue)请求")
        }
    }

    // MARK: - Stream Session Lifecycle

    public func enterStream(device: AuroraDevice, watchOnly: Bool = false, app: SunshineAppEntry? = nil) {
        guard device.online, device.canStream,
              let host = device.lanAddress ?? device.tailscaleAddress,
              let cert = device.certSha256Hex, AuroraHostPin(cert) != nil else {
            showToast(device.online ? "当前没有可用的已配对串流路径" : "电脑当前不在线")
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
        let account = activeAccount?.id
        let accountEpoch = companionEpoch
        let previous = activeSession != nil && safetyAccountEpoch == accountEpoch ? safetyBinding : nil
        let binding = watchOnly ? nil : SessionSafetyBinding(
            account: account, device: device.hostUuid, app: targetApp.id,
            host: host, fingerprint: cert,
            continuing: previous
        )
        // Rebuilding a transport for the same app must not request the host's end-of-session actions.
        let resuming = binding != nil && binding?.id == previous?.id
        let launchAppID = resuming ? safetyAppID ?? targetApp.id : targetApp.id
        sessionSafety?.revoke()
        if activeSession != nil { streamEngine.stopSession() }
        mediaRoute?.close()
        mediaRoute = nil
        sessionSafety = nil
        // Only an accepted launch may supply a route for finish. Keep the old one during handoff.
        if !resuming {
            safetyBinding = nil
            safetyAppID = nil
            safetyAccountEpoch = nil
        }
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
        if binding != nil { activeSession?.safety.phase = .checking }
        activeSheet = nil
        currentView = .stream

        Task {
            let info = await AuroraProtocolService.probeServerInfo(host: host, certSha256Hex: cert,
                                                                   expectedUUID: device.hostUuid)
            guard epoch == streamEpoch, companionEpoch == accountEpoch, activeAccount?.id == account else { return }
            guard let info else {
                activeSession?.safety.phase = .inactive
                showToast("无法确认被控端身份或配对状态")
                return
            }
            activeSession?.rttMs = info.rttMs
            guard let route = await MobileMediaRoute.open(host) else {
                if streamEpoch == epoch { showToast("串流通道暂不可用") }
                return
            }
            guard epoch == streamEpoch, companionEpoch == accountEpoch else {
                route.close()
                return
            }
            defer { if streamEpoch != epoch || mediaRoute == nil { route.close() } }
            if let launch = await AuroraProtocolService.launchOrResumeApp(
                host: host,
                certSha256Hex: cert,
                appId: launchAppID,
                width: dims.width,
                height: dims.height,
                fps: hp.fps,
                hdrEnabled: effectiveHdr,
                yuv444Enabled: effective444,
                muteHostSpeakers: !watchOnly && hp.muteHostSpeakers,
                resume: resuming,
                safetySessionID: binding?.id
            ) {
                guard epoch == streamEpoch, companionEpoch == accountEpoch, activeAccount?.id == account,
                      launch.safetySessionID == binding?.id else { return }
                mediaRoute = route
                streamEngine.startMoonlightStream(
                    address: route.address,
                    rtspUrl: launch.sessionUrl0,
                    appVersion: info.appVersion,
                    serverCodecSupport: info.codecSupport,
                    relayBasePort: route.basePort,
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
                monitorDisplays()
                if let binding {
                    safetyAccountEpoch = accountEpoch
                    safetyBinding = binding
                    safetyAppID = launch.resolvedAppID
                    beginSessionSafety(binding, epoch: epoch)
                }
            } else if epoch == streamEpoch, companionEpoch == accountEpoch {
                activeSession?.safety.phase = .inactive
                showToast("被控端未确认串流请求")
            }
        }
    }

    public func disconnectStream() {
        displayTask?.cancel()
        let accountEpoch = companionEpoch
        let ending = safetyAccountEpoch == accountEpoch ? safetyBinding : nil
        let acknowledged = sessionSafety?.state.snapshot != nil
        sessionSafety?.revoke()
        sessionSafety = nil
        safetyBinding = nil
        safetyAppID = nil
        safetyAccountEpoch = nil
        streamEpoch = UUID()
        let epoch = streamEpoch
        bitrateTask?.cancel()
        privacyTask?.cancel()
        savingWallpaper = false
        onVkWheelVector(dx: 0, dy: 0)
        streamEngine.stopSession()
        mediaRoute?.close()
        mediaRoute = nil
        activeSession = nil
        closeSheet()
        currentView = .devices
        // Sunshine also accepts finish after detach during the 45 s handoff grace period.
        if let ending, ending.scope.account == activeAccount?.id {
            Task {
                guard companionEpoch == accountEpoch, activeAccount?.id == ending.scope.account else { return }
                let reply = await ending.request(.finish)
                guard epoch == streamEpoch, companionEpoch == accountEpoch, acknowledged else { return }
                if case .ok = reply { return }
                showToast("被控端未确认结束请求，声音和锁屏策略可能延后执行")
            }
        }
    }

    private func beginSessionSafety(_ binding: SessionSafetyBinding, epoch: UUID) {
        let controller = SessionSafetyController(
            binding: binding, preferences: .load(for: binding),
            current: { [weak self] in
                guard let self, let session = self.activeSession, !session.watchOnly else { return false }
                return self.streamEpoch == epoch && self.safetyBinding == binding
                    && self.safetyAccountEpoch == self.companionEpoch
                    && self.activeAccount?.id == binding.scope.account
                    && session.device.hostUuid == binding.scope.device
                    && session.activeApp.id == binding.scope.app
                    && session.device.certSha256Hex?.lowercased() == binding.scope.fingerprint
                    && (session.device.lanAddress ?? session.device.tailscaleAddress) == binding.host
            },
            publish: { [weak self] in self?.activeSession?.safety = $0 },
            persist: { $0.save(for: binding) },
            report: { [weak self] in self?.showToast($0) },
            send: { await binding.request($0) }
        )
        sessionSafety = controller
        controller.refresh()
    }

    func refreshSessionSafety() { sessionSafety?.refresh() }
    func setSessionSafety(_ setting: SessionSafetySetting, enabled: Bool) {
        sessionSafety?.set(setting, enabled: enabled)
    }
    func setCaptureGain(_ percent: Int) { sessionSafety?.setGain(percent) }

    public func selectDisplay(_ display: RemoteDisplay) {
        guard let id = UInt32(display.id), display.selectable, activeSession?.activeDisplay.id != display.id else { return }
        monitorDisplays(.select(id))
    }

    func addDisplay() {
        guard activeSession?.canCreateDisplay == true else { return }
        monitorDisplays(.create)
    }

    func removeDisplay(_ display: RemoteDisplay) {
        guard let session = activeSession, display.isVirtual, let id = UInt32(display.id) else { return }
        if session.activeDisplay.id == display.id {
            guard let physical = session.sessionDisplays.first(where: { !$0.isVirtual && $0.selectable }),
                  let fallback = UInt32(physical.id) else { return }
            monitorDisplays(.select(fallback), removeAfterSwitch: id)
        } else if display.removable {
            monitorDisplays(.remove(id))
        }
    }

    private func monitorDisplays(_ initial: DisplayInventory.Command = .list, removeAfterSwitch: UInt32? = nil) {
        guard let session = activeSession, let host = session.device.lanAddress ?? session.device.tailscaleAddress,
              let cert = session.device.certSha256Hex,
              initial == .list || (!session.watchOnly && !session.switchingDisplay) else { return }
        displayTask?.cancel()
        let epoch = streamEpoch
        activeSession?.switchingDisplay = initial != .list
        displayTask = Task { [weak self] in
            var command = initial
            var retiring = removeAfterSwitch
            var requested: UInt32?
            var generation: UInt32?
            var attempts = 0
            var delay: UInt64 = initial == .list ? 800 : 0
            while !Task.isCancelled {
                do { try await Task.sleep(nanoseconds: delay * 1_000_000) } catch { return }
                guard self?.streamEpoch == epoch else { return }
                let result = await DisplayInventory.request(attempts == 0 ? command : .list, host: host, certificate: cert)
                guard let self, !Task.isCancelled, self.streamEpoch == epoch, var current = self.activeSession else { return }
                var pending = false
                if let result {
                    pending = result.pendingDisplayId != nil
                    if pending, let gen = result.switchGeneration, let frame = result.firstFrame, gen != generation {
                        generation = gen
                        self.streamEngine.armDisplayBarrier(generation: gen, firstFrame: frame)
                    }
                    current.sessionDisplays = result.displays.map { $0.display(canSelect: result.canSelect) }
                    current.canCreateDisplay = !pending && result.canCreate
                    if command == .create && attempts == 0 { requested = result.displayId }
                    if let active = result.active, !pending {
                        current.activeDisplay = active.display(canSelect: result.canSelect)
                        switch command {
                        case .select(let id) where active.id == id:
                            if let old = retiring, result.displays.contains(where: { $0.id == old && $0.removable }) {
                                retiring = nil
                                command = .remove(old)
                                attempts = 0
                                delay = 0
                                self.activeSession = current
                                continue
                            }
                            if retiring != nil { self.showToast("远端未允许移除这块显示器") }
                            command = .list
                        case .remove(let id) where !result.displays.contains(where: { $0.id == id }):
                            command = .list
                        case .create where result.displays.contains(where: { $0.id == requested && $0.ready }):
                            command = .list
                        default: break
                        }
                    }
                }
                attempts += 1
                if command != .list && (attempts >= 25 || (attempts == 1 && result == nil)) {
                    self.showToast("远端未确认显示器更改")
                    command = .list
                }
                current.switchingDisplay = pending || command != .list
                if current != self.activeSession { self.activeSession = current }
                delay = current.switchingDisplay ? 300 : 4000
            }
        }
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
        terminalTarget = nil
        terminalSessionId = nil
        terminalConnected = false
        terminalReadOffset = 0
        terminalLines = []
        guard let device = companionDevice, device.supportsTerminal, activeSession?.watchOnly != true,
              let host = device.lanAddress ?? device.tailscaleAddress, let pin = device.certSha256Hex else {
            showToast("此设备未提供终端")
            return
        }
        let epoch = companionEpoch
        Task {
            let sessions = await agentClient.listTerminals(host: host, certSha256Hex: pin)
            guard stillSelected(device, epoch: epoch), currentView == .terminal else { return }
            var target = sessions.first(where: \.alive)
            if target == nil {
                target = await agentClient.createTerminal(host: host, name: "aurora-ios", certSha256Hex: pin)
            }
            guard stillSelected(device, epoch: epoch), currentView == .terminal else { return }
            guard let session = target, session.alive else {
                showToast("未能建立终端会话")
                return
            }
            let chunk = await agentClient.readTerminal(host: host, sessionId: session.sessionId, offset: 0, certSha256Hex: pin)
            guard stillSelected(device, epoch: epoch), currentView == .terminal else { return }
            terminalTarget = device.id
            terminalSessionId = session.sessionId
            terminalConnected = true
            lineSeq += 1
            terminalLines = [TerminalLineItem(id: lineSeq, text: "已连接 \(device.name) 远程终端 (\(session.shell))",
                                              isCommand: false, isSystem: true)]
            if let chunk { appendTerminal(chunk) }
        }
    }

    private func appendTerminal(_ chunk: AuroraAgentTerminalChunk) {
        terminalReadOffset = chunk.nextOffset
        for line in chunk.data.split(separator: "\n") {
            lineSeq += 1
            terminalLines.append(TerminalLineItem(id: lineSeq, text: String(line), isCommand: false, isSystem: false))
        }
    }

    public func runTerminalCommand(_ raw: String) {
        let cmd = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !cmd.isEmpty, let device = companionDevice, device.supportsTerminal,
              terminalTarget == device.id, let sid = terminalSessionId, activeSession?.watchOnly != true,
              let host = device.lanAddress ?? device.tailscaleAddress, let pin = device.certSha256Hex else {
            showToast("未建立终端会话，请先重连")
            return
        }
        let epoch = companionEpoch
        let prefix = device.platform.caseInsensitiveCompare("macOS") == .orderedSame ? "zsh$ " : "PS> "
        lineSeq += 1
        terminalLines.append(TerminalLineItem(id: lineSeq, text: prefix + cmd, isCommand: true, isSystem: false))
        Task {
            guard stillSelected(device, epoch: epoch), terminalSessionId == sid else { return }
            guard await agentClient.writeTerminal(host: host, sessionId: sid, data: cmd + "\n", certSha256Hex: pin) else {
                if stillSelected(device, epoch: epoch) { showToast("电脑未确认终端写入") }
                return
            }
            try? await Task.sleep(nanoseconds: 180_000_000)
            guard stillSelected(device, epoch: epoch), terminalSessionId == sid,
                  let chunk = await agentClient.readTerminal(host: host, sessionId: sid, offset: terminalReadOffset,
                                                              certSha256Hex: pin),
                  stillSelected(device, epoch: epoch), terminalSessionId == sid else { return }
            appendTerminal(chunk)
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
        guard let device = companionDevice, device.supportsFiles,
              let host = device.lanAddress ?? device.tailscaleAddress, let pin = device.certSha256Hex else {
            filesTarget = nil
            remoteFiles = []
            return
        }
        if filesTarget != device.id { remoteFiles = [] }
        filesTarget = device.id
        let epoch = companionEpoch
        Task {
            let list = await agentClient.listFiles(host: host, remotePath: ".", certSha256Hex: pin)
            guard stillSelected(device, epoch: epoch), filesTarget == device.id else { return }
            remoteFiles = remoteFiles.filter(\.directionUpload)
            guard let list else {
                showToast("无法读取共享目录，请刷新设备授权")
                return
            }
            remoteFiles += list.filter { !$0.isDir }.map {
                TransferQueueItem(id: "remote-\($0.path)", fileName: $0.name, sizeBytes: $0.size,
                                  directionUpload: false, statusLabel: "共享目录文件", sha256Short: nil)
            }
        }
    }

    public func pullRemoteClipboard() async -> String {
        let epoch = companionEpoch
        guard let device = companionDevice, device.supportsClipboard, activeSession?.watchOnly != true,
              let host = device.lanAddress ?? device.tailscaleAddress, let pin = device.certSha256Hex,
              let text = await agentClient.getClipboard(host: host, certSha256Hex: pin),
              stillSelected(device, epoch: epoch) else {
            if epoch == companionEpoch { showToast("未能读取电脑剪贴板") }
            return ""
        }
        remoteClipboardPreview = text
        showToast(text.isEmpty ? "电脑剪贴板为空" : "已读取电脑剪贴板内容")
        return text
    }

    public func pushLocalClipboard(_ text: String) {
        guard !text.isEmpty, AuroraAgentClient.validClipboard(text) else {
            showToast("剪贴板为空、含无效字符或超过 256 KiB")
            return
        }
        guard let device = companionDevice, device.supportsClipboard, activeSession?.watchOnly != true,
              let host = device.lanAddress ?? device.tailscaleAddress, let pin = device.certSha256Hex else {
            showToast("此设备未授权剪贴板同步")
            return
        }
        let epoch = companionEpoch
        Task {
            guard stillSelected(device, epoch: epoch) else { return }
            let accepted = await agentClient.setClipboard(host: host, text: text, certSha256Hex: pin)
            guard stillSelected(device, epoch: epoch) else { return }
            guard accepted else {
                showToast("电脑未确认剪贴板写入")
                return
            }
            remoteClipboardPreview = text
            showToast("已发送剪贴板至「\(device.name)」")
        }
    }

    public func uploadFileData(fileName: String, data: Data) {
        guard let device = companionDevice, device.supportsFiles, activeSession?.watchOnly != true,
              let host = device.lanAddress ?? device.tailscaleAddress, let pin = device.certSha256Hex else {
            showToast("此设备未授权文件传输")
            return
        }
        let epoch = companionEpoch
        let shaShort = SHA256.hash(data: data).prefix(4).map { String(format: "%02x", $0) }.joined()
        Task {
            guard stillSelected(device, epoch: epoch) else { return }
            let ok = await agentClient.uploadFile(host: host, remotePath: fileName, bytes: data, certSha256Hex: pin)
            guard stillSelected(device, epoch: epoch) else { return }
            guard ok else {
                showToast("上传失败，请检查电脑共享目录和设备授权")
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
