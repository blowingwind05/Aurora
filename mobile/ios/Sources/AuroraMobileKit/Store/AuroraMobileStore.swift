// SPDX-License-Identifier: GPL-3.0-only
import Combine
import AuroraCoreC
import CryptoKit
import Foundation
import Network
import SwiftUI

@MainActor
public final class AuroraMobileStore: ObservableObject {

    @Published public private(set) var currentView: MobileView = .devices {
        didSet { if currentView != oldValue { restartCovers(); refreshClipboard() } }
    }
    @Published public var signedIn: Bool = false {
        didSet {
            if !signedIn {
                clearClipboardSession()
                stopUnlockPlayback()
                unlockAccount = nil
                unlockController.resetSession()
            }
        }
    }
    @Published public var activeAccount: AccountProfile? = nil {
        didSet {
            if activeAccount.map(CompanionInventory.key) != oldValue.map(CompanionInventory.key) {
                clearClipboardSession()
                stopUnlockPlayback()
                unlockAccount = nil
                unlockController.resetSession()
            }
        }
    }
    @Published public var accounts: [AccountProfile] = []
    @Published public var switchingAccountId: String? = nil {
        didSet {
            restartCovers()
            refreshClipboard()
            if switchingAccountId != nil { stopUnlockPlayback() }
        }
    }
    @Published var browserLoginURL: URL?

    @Published public var devices: [AuroraDevice] = [] {
        didSet { refreshClipboard() }
    }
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

    @Published public var activeSheet: SheetKind? = nil
    private(set) var unlockEnableOnSave = false
    @Published public var selectedDeviceId: String = ""
    @Published public var pendingPowerAction: PowerActionKind? = nil

    @Published public var savedWallpaper: WallpaperChoice = .auroraDefault
    @Published public var draftWallpaper: WallpaperChoice = .auroraDefault
    @Published public var savingWallpaper: Bool = false

    @Published public var activeSession: ActiveStreamSession? = nil {
        didSet {
            if oldValue?.device != activeSession?.device || oldValue?.watchOnly != activeSession?.watchOnly ||
                oldValue?.displayEpoch != activeSession?.displayEpoch { refreshClipboard() }
        }
    }
    @Published public var toastMessage: String? = nil

    public let streamEngine = AuroraAppleStreamEngine()
    public let agentClient = AuroraAgentClient()
    private let bridge = AuroraNativeBridge.shared
    private var toastTask: Task<Void, Never>?
    private var bitrateTask: Task<Void, Never>?
    private var adaptiveTask: Task<Void, Never>?
    private var privacyTask: Task<Void, Never>?
    private var privacy = aurora_privacy_initial()
    private var displayTask: Task<Void, Never>?
    private var displayPause: Task<Void, Never>?
    private var resizeTimeout: Task<Void, Never>?
    private var topology = DisplayInventory.Topology()
    private var mediaRoute: MobileMediaRoute?
    private var playbackAttempt = UUID()
    private var routeMonitor: Task<Void, Never>?
    private var grantMonitor: Task<Void, Never>?
    private var lastGrant: (target: AuroraTailnetGrant.Renewal, time: Int64)?
    private var streamEpoch = UUID() {
        didSet {
            grantMonitor?.cancel()
            grantMonitor = nil
            routeMonitor?.cancel()
            routeMonitor = nil
            clearClipboardSession()
            stopUnlockPlayback()
        }
    }
    @Published private(set) var unlockBusy = false
    @Published private(set) var unlockStatus: String?
    @Published private(set) var streamLockState: AuroraAgentLockState?
    @Published private var unlockAccount: AuroraUnlockAccountScope?
    private let unlockSecrets = AuroraKeychainUnlockSecretStore()
    private var unlockPoll: Task<Void, Never>?
    private var unlockRevision = UUID()
    private var unlockForeground = true
    private lazy var unlockController = AuroraUnlockController(secrets: unlockSecrets,
        publish: { [weak self] busy, status in
            guard let self else { return }
            if busy != self.unlockBusy {
                if busy { self.unlockRevision = UUID() }
                self.unlockBusy = busy
            }
            if status != self.unlockStatus { self.unlockStatus = status }
        }, lockChanged: { [weak self] state in self?.publishStreamLock(state) })
    @Published private(set) var syncClipboard = false
    @Published private var clipboardSession: StreamClipboardTarget?
    private var clipboard: StreamClipboard?
    #if os(iOS)
    private weak var clipboardFocus: StreamClipboardFocusView?
    #endif
    private var safetyBinding: SessionSafetyBinding?
    private var safetyAppID: Int?
    private var safetyAccountEpoch: UUID?
    private var sessionSafety: SessionSafetyController?
    private var accountRead: Task<Void, Never>?
    private var lineSeq: Int64 = 1
    private var terminalReadOffset: Int64 = 0
    private var lastWheelMask: UInt8 = 0

    deinit { pathMonitor.cancel() }

    private let pathMonitor = NWPathMonitor()
    private var networkRevision: UInt64 = 0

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
        pathMonitor.pathUpdateHandler = { [weak self] _ in
            Task { @MainActor [weak self] in
                guard let self else { return }
                self.networkRevision &+= 1
                guard self.coverForeground, self.currentView == .devices, self.activeSession == nil,
                      self.signedIn, !self.accountRefreshing, self.switchingAccountId == nil else { return }
                self.refreshDevices()
            }
        }
        pathMonitor.start(queue: DispatchQueue(label: "Aurora.NetworkPath"))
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

    // Use the authenticated stable peer ID and the raw tailnet account scope.
    func unlockSecretKey(for device: AuroraDevice) -> AuroraUnlockSecretKey? {
        guard signedIn, switchingAccountId == nil, let account = activeAccount,
              let scope = unlockAccount, scope.profileKey == CompanionInventory.key(account),
              !device.hostUuid.isEmpty else { return nil }
        let bindings = CompanionInventory.load(account).known.filter { peer, binding in
            peer == binding.peerID && binding.hostUUID == device.hostUuid &&
                (device.certSha256Hex == nil || binding.pin == device.certSha256Hex)
        }
        guard bindings.count == 1, let peer = bindings.first?.key, !peer.isEmpty else { return nil }
        return scope.key(for: peer)
    }

    func hasUnlockPassword(for device: AuroraDevice) -> Bool {
        guard let key = unlockSecretKey(for: device) else { return false }
        return (try? unlockSecrets.hasPassword(for: key)) == true
    }

    func autoUnlockEnabled(for device: AuroraDevice) -> Bool {
        guard let key = unlockSecretKey(for: device) else { return false }
        return UserDefaults.standard.bool(forKey: key.preferenceKey)
    }

    func setAutoUnlockEnabled(_ enabled: Bool, for device: AuroraDevice) {
        guard let key = unlockSecretKey(for: device), !enabled || hasUnlockPassword(for: device) else { return }
        persistAutoUnlockEnabled(enabled, key: key, device: device)
    }

    private func persistAutoUnlockEnabled(_ enabled: Bool, key: AuroraUnlockSecretKey, device: AuroraDevice) {
        objectWillChange.send()
        UserDefaults.standard.set(enabled, forKey: key.preferenceKey)
        guard activeSession?.device.id == device.id else { return }
        if enabled {
            if let target = unlockTarget() { unlockController.startAuto(target) }
        } else {
            unlockController.disable()
        }
    }

    func saveUnlockPassword(_ password: String, for device: AuroraDevice,
                            expectedKey: AuroraUnlockSecretKey, enable: Bool) throws {
        guard unlockSecretKey(for: device) == expectedKey else { throw AuroraUnlockSecretError.invalidKey }
        if activeSession?.device.id == device.id { unlockController.disable() }
        try unlockSecrets.savePassword(password, for: expectedKey)
        persistAutoUnlockEnabled(enable, key: expectedKey, device: device)
    }

    func saveUnlockPreference(_ enabled: Bool, for device: AuroraDevice,
                              expectedKey: AuroraUnlockSecretKey) throws {
        guard unlockSecretKey(for: device) == expectedKey else { throw AuroraUnlockSecretError.invalidKey }
        if enabled {
            guard try unlockSecrets.hasPassword(for: expectedKey) else {
                throw AuroraUnlockSecretError.invalidPassword
            }
        }
        persistAutoUnlockEnabled(enabled, key: expectedKey, device: device)
    }

    func clearUnlockPassword(for device: AuroraDevice, expectedKey: AuroraUnlockSecretKey) throws {
        guard unlockSecretKey(for: device) == expectedKey else { throw AuroraUnlockSecretError.invalidKey }
        try unlockSecrets.clearPassword(for: expectedKey)
        persistAutoUnlockEnabled(false, key: expectedKey, device: device)
    }

    private func publishStreamLock(_ state: AuroraAgentLockState?) {
        if streamLockState != state { streamLockState = state }
        if let id = activeSession?.device.id, companionLockStates[id] != state {
            companionLockStates[id] = state
        }
    }

    private func unlockTarget() -> AuroraUnlockController.Target? {
        guard unlockForeground, currentView == .stream, let session = activeSession, !session.watchOnly,
              let epoch = session.displayEpoch, epoch == streamEpoch, streamEngine.connected(to: epoch),
              let host = session.controlHost, let pin = session.device.certSha256Hex,
              let key = unlockSecretKey(for: session.device) else { return nil }
        let attempt = playbackAttempt
        let account = companionEpoch
        let current: @MainActor () -> Bool = { [weak self] in
            guard let self, let session = self.activeSession else { return false }
            return self.unlockForeground && self.currentView == .stream && !session.watchOnly &&
                self.streamEpoch == epoch && session.displayEpoch == epoch &&
                self.companionEpoch == account && self.playbackAttempt == attempt &&
                self.streamEngine.connected(to: epoch) && session.controlHost == host &&
                session.device.certSha256Hex == pin && self.unlockSecretKey(for: session.device) == key
        }
        return .init(key: key, remoteWindows: session.device.platform.lowercased().hasPrefix("windows"),
            current: current,
            queryLockState: { [agentClient] in await agentClient.queryLockState(host: host, certSha256Hex: pin) },
            sendKey: { [weak self] vk, down in
                current() && self?.streamEngine.sendKey(vk, down: down, epoch: epoch) == true
            },
            sendUtf8Text: { [weak self] text in
                current() && self?.streamEngine.sendUtf8Text(text, epoch: epoch) == true
            })
    }

    var canUnlockStream: Bool {
        guard let session = activeSession, unlockTarget() != nil else { return false }
        return hasUnlockPassword(for: session.device)
    }

    func unlockStreamNow() {
        guard let target = unlockTarget() else { return }
        unlockController.startManual(target)
    }

    func openUnlockPasswordSheet(enableOnSave: Bool = false) {
        guard let session = activeSession, !session.watchOnly, unlockSecretKey(for: session.device) != nil else { return }
        unlockEnableOnSave = enableOnSave
        openSheet(.unlockPassword, deviceId: session.device.id)
    }

    private func startUnlockPlayback() {
        guard let session = activeSession, let target = unlockTarget() else { return }
        if autoUnlockEnabled(for: session.device) { unlockController.startAuto(target) }
        unlockPoll?.cancel()
        unlockPoll = Task { [weak self] in
            while !Task.isCancelled, target.current() {
                if let self, !self.unlockBusy {
                    let revision = self.unlockRevision
                    let state = await target.queryLockState()
                    guard !Task.isCancelled, target.current() else { return }
                    if revision == self.unlockRevision, !self.unlockBusy { self.publishStreamLock(state) }
                }
                do { try await Task.sleep(for: .seconds(2)) } catch { return }
            }
        }
    }

    private func stopUnlockPlayback() {
        unlockPoll?.cancel()
        unlockPoll = nil
        unlockController.playbackLost()
        streamLockState = nil
    }

    func setUnlockForeground(_ active: Bool) {
        guard unlockForeground != active else { return }
        unlockForeground = active
        if active { startUnlockPlayback() } else { stopUnlockPlayback() }
    }

    public func activeVkPreset(for profile: HostStreamProfile) -> VkPlanPreset {
        vkPresets.first(where: { $0.id == profile.activeVkPresetId }) ?? vkPresets[0]
    }

    public func navigate(_ view: MobileView, deviceId: String? = nil) {
        guard view.isAvailable else { return }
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
    private let coverCache = DeviceCoverCache()
    private var coverTask: Task<Void, Never>?
    private var coverTargets: [DeviceCoverTarget] = []
    private var coverForeground = false
    @Published private var previews: [String: DeviceCoverCache.Preview] = [:]

    func coverImage(for device: AuroraDevice) -> CGImage? {
        guard let target = coverTargets.first(where: { $0.id == device.id }) else { return nil }
        return previews[target.key]?.image
    }

    func setCoverForeground(_ foreground: Bool) {
        guard foreground != coverForeground else { return }
        coverForeground = foreground
        restartCovers()
    }

    private var canRefreshCovers: Bool {
        coverForeground && currentView == .devices && activeSession == nil &&
            signedIn && switchingAccountId == nil && !coverTargets.isEmpty
    }

    private func restartCovers() {
        coverTask?.cancel()
        coverTask = nil
        guard canRefreshCovers else { return }
        coverTask = Task(priority: .utility) { [weak self, coverTargets, coverCache] in
            // Load all offline previews before waiting for even the first network request.
            for target in coverTargets {
                guard !Task.isCancelled else { return }
                if self?.previews[target.key] == nil, let cached = await coverCache.cached(target),
                   !Task.isCancelled { self?.previews[target.key] = cached }
            }
            while !Task.isCancelled {
                for target in coverTargets where !target.routes.isEmpty {
                    guard !Task.isCancelled, self?.canRefreshCovers == true else { return }
                    let revision = self?.previews[target.key]?.revision ?? ""
                    if let preview = await coverCache.refresh(target, revision: revision),
                       !Task.isCancelled, self?.canRefreshCovers == true {
                        self?.previews[target.key] = preview
                    }
                }
                do { try await Task.sleep(for: .seconds(30)) } catch { return }
            }
        }
    }
    private var terminalTarget: String?
    private var filesTarget: String?

    private func stopDiscovery() {
        discoveryID = UUID()
        discoveryTask?.cancel()
        discoveryTask = nil
        devicesRefreshing = false
    }

    private func resetCompanions() {
        lastGrant = nil
        coverTargets = []
        restartCovers()
        previews = [:]
        stopDiscovery()
        if activeSession != nil { disconnectStream() }
        companionEpoch = UUID()
        devices = []
        selectedDeviceId = ""
        companionLockStates = [:]
        unlockAccount = nil
        terminalTarget = nil
        terminalConnected = false
        terminalSessionId = nil
        terminalLines = []
        filesTarget = nil
        remoteFiles = []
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
                guard let status, status.state == .connected, status.activeId == profile.id,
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
            // The first authenticated exchange may establish a direct path.
            // Read it after discovery so a cold connection need not wait for the next refresh.
            let latest = await Task.detached {
                AuroraNativeBridge.shared.tailnetResult("account-status", id: 79, as: AccountStatus.self)
            }.value
            guard !Task.isCancelled, generation == discoveryID else { return }
            if let latest, latest.activeId != profile.id || latest.state != .connected { return }
            let resolved = await inventory.merge(mesh, peers: latest?.peers ?? candidates, client: agentClient)
            guard !Task.isCancelled, generation == discoveryID, signedIn, activeAccount == profile else { return }
            inventory.save(profile)
            let targets = resolved.compactMap { DeviceCoverTarget($0, account: profile, inventory: inventory) }
            if targets != coverTargets {
                coverTargets = targets
                let keys = Set(targets.map(\.key))
                previews = previews.filter { keys.contains($0.key) }
                restartCovers()
            }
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
        var state: MobileTailnetState { MobileTailnetState(backendState) }
        let authUrl: String
        let activeId: String
        let profiles: [AccountProfile]
        let peers: [CompanionPeer]?
    }

    func refreshVisibleRoutes() async {
        var previous: [CompanionPeer]?
        var announcements: [String: DecodedPresencePacket] = [:]
        while !Task.isCancelled {
            do { try await Task.sleep(for: .seconds(3)) } catch { return }
            guard currentView == .devices, !devicesRefreshing, !accountRefreshing,
                  signedIn, let profile = activeAccount, activeSession == nil else { continue }
            let status = await Task.detached {
                AuroraNativeBridge.shared.tailnetResult("account-status", id: 80, as: AccountStatus.self)
            }.value
            guard !Task.isCancelled, activeAccount == profile, currentView == .devices,
                  !devicesRefreshing, !accountRefreshing, let status, status.activeId == profile.id,
                  status.state == .connected else { continue }
            if let updated = status.profiles.first(where: { $0.id == profile.id }), updated == profile,
               updated.avatarUrl != profile.avatarUrl {
                activeAccount = updated
                accounts = status.profiles
            }
            let revision = networkRevision
            let peers = status.peers ?? []
            // Presence is read-only. Do not issue a new client grant on every timer tick.
            let current = await CompanionDiscovery.announcements(peers)
            guard !Task.isCancelled, revision == networkRevision, currentView == .devices,
                  activeSession == nil, activeAccount == profile, !devicesRefreshing, !accountRefreshing else { continue }
            if previous != peers || announcements != current {
                previous = peers
                announcements = current
                discover(profile, peers: peers)
            }
        }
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
                let running = status.state == .connected
                var scope: AuroraUnlockAccountScope? = nil
                if running, let profile {
                    scope = await Task.detached { () -> AuroraUnlockAccountScope? in
                        guard let raw = AuroraNativeBridge.shared.tailnetResult("status", id: 88,
                            as: AuroraUnlockAccountScope.Status.self) else { return nil }
                        return AuroraUnlockAccountScope(status: raw, profile: profile)
                    }.value
                }
                guard !Task.isCancelled else { return }
                let identityChanged = unlockAccount != nil && scope != nil && unlockAccount != scope
                let changed = signedIn != running || activeAccount != profile || identityChanged
                if changed { resetCompanions() }
                signedIn = running
                accounts = status.profiles
                activeAccount = profile
                if unlockAccount != scope {
                    stopUnlockPlayback()
                    unlockAccount = scope
                    if scope != nil { startUnlockPlayback() }
                }
                if running, let profile, changed || currentView == .devices {
                    discover(profile, peers: status.peers ?? [])
                }
                guard waitForLoginURL, !signedIn else { return }
                if status.state == .needsApproval {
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
        muteHostSpeakers: Bool? = nil,
        from source: ActiveStreamSession? = nil
    ) {
        guard let sess = activeSession else { return }
        if let resolutionMode, fps == nil, codec == nil, hdrEnabled == nil, yuv444Enabled == nil, muteHostSpeakers == nil {
            guard sess.acceptsDisplayAction(from: source ?? sess), let plan = sess.resizePlan(resolutionMode) else { return }
            if !plan.requiresWrite {
                saveResolution(resolutionMode, for: sess.device)
            } else {
                monitorDisplays(.configure(plan))
            }
            return
        }
        if let fps, resolutionMode == nil, codec == nil, hdrEnabled == nil, yuv444Enabled == nil, muteHostSpeakers == nil {
            guard sess.acceptsDisplayAction(from: source ?? sess), let command = sess.cadenceCommand(fps) else { return }
            monitorDisplays(command)
            return
        }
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

    private func saveResolution(_ mode: HostResolutionMode, for device: AuroraDevice) {
        var profile = profile(for: device)
        guard profile.resolutionMode != mode else { return }
        profile.resolutionMode = mode
        saveHostProfile(profile)
    }

    private func restartAdaptiveBitrate() {
        adaptiveTask?.cancel()
        let epoch = streamEpoch
        let account = companionEpoch
        guard let session = activeSession, session.displayEpoch == epoch, !session.watchOnly else { return }
        // Capture the endpoint selected by the authenticated launch, never a refreshed device list.
        let device = session.controlDevice
        adaptiveTask = Task { [weak self] in
            var status: Data?
            while !Task.isCancelled {
                do { try await Task.sleep(for: .seconds(1)) } catch { return }
                guard !Task.isCancelled, self?.streamEpoch == epoch, self?.companionEpoch == account,
                      let current = self?.activeSession, current.displayEpoch == epoch,
                      !current.watchOnly else { return }
                guard !current.switchingDisplay, current.pendingFps == nil, current.pendingResolution == nil,
                      current.pendingBitrateKbps == nil else {
                    status = nil
                    continue
                }
                let target = AuroraProtocolService.adaptiveTarget(status: status, ceiling: current.bitrateKbps)
                status = await AuroraProtocolService.adaptiveTick(status: status, target: target) {
                    await AuroraProtocolService.bitrateRequest(for: device, query: $0)
                }
            }
        }
    }

    public func updateHostBitrateKbps(_ kbps: Int) {
        guard let sess = activeSession, sess.displayEpoch == streamEpoch, !sess.watchOnly else { return }
        let target = Int(aurora_rate_preview(Int32(sess.bitrateKbps), Int32(sess.pendingBitrateKbps ?? 0),
                                             Int32(clamping: kbps)))
        guard target > 0 else { return }
        let epoch = streamEpoch
        bitrateTask?.cancel()
        activeSession?.pendingBitrateKbps = target
        restartAdaptiveBitrate()
        aurora_ml_adaptive_reset()
        bitrateTask = Task {
            do { try await Task.sleep(for: .milliseconds(Int(AURORA_RATE_DEBOUNCE_MS))) } catch { return }
            let reply = await AuroraProtocolService.updateBitrate(for: sess.controlDevice, target: target)
            guard !Task.isCancelled, streamEpoch == epoch else { return }
            let applied = Int(aurora_rate_finish(Int32(activeSession?.pendingBitrateKbps ?? 0),
                                                 Int32(target), Int32(reply ?? 0)))
            guard applied >= 0 else { return }
            activeSession?.pendingBitrateKbps = nil
            guard applied > 0 else {
                showToast("远端未确认码率，已恢复原设置")
                return
            }
            var hp = profile(for: sess.device)
            hp.bitrateKbps = applied
            saveHostProfile(hp)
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

    private func clearClipboardSession() {
        clipboard?.stop()
        clipboard = nil
        clipboardSession = nil
        syncClipboard = false
    }

    private func playbackConnected(_ connected: Bool, epoch: UUID, accountEpoch: UUID, host: String) {
        guard streamEpoch == epoch, companionEpoch == accountEpoch else { return }
        grantMonitor?.cancel()
        grantMonitor = nil
        if connected { monitorGrant(epoch: epoch, accountEpoch: accountEpoch) }
        if connected { startUnlockPlayback() } else { stopUnlockPlayback() }
        clearClipboardSession()
        guard connected, streamEngine.connected(to: epoch), let account = activeAccount, !account.id.isEmpty,
              let device = activeSession?.device, !device.hostUuid.isEmpty,
              let pin = device.certSha256Hex else { return }
        let key = StreamClipboardTarget.key(account: account, device: device.hostUuid)
        clipboardSession = StreamClipboardTarget(epoch: epoch, accountEpoch: accountEpoch,
                                                 preference: key, host: host, pin: pin)
        syncClipboard = UserDefaults.standard.bool(forKey: key)
        refreshClipboard()
    }

    var canSyncClipboard: Bool {
        guard let target = clipboardSession, currentView == .stream, switchingAccountId == nil,
              target.epoch == streamEpoch, target.accountEpoch == companionEpoch,
              streamEngine.connected(to: target.epoch), let account = activeAccount,
              let session = activeSession, session.displayEpoch == target.epoch, !session.watchOnly,
              session.device.supportsClipboard, session.device.certSha256Hex == target.pin,
              session.controlHost == target.host,
              target.preference == StreamClipboardTarget.key(account: account, device: session.device.hostUuid),
              let device = companionDevice, device.hostUuid == session.device.hostUuid,
              device.supportsClipboard else { return false }
        return true
    }

    func updateClipboardSync(_ enabled: Bool) {
        guard let target = clipboardSession, !enabled || canSyncClipboard else { return }
        UserDefaults.standard.set(enabled, forKey: target.preference)
        syncClipboard = enabled
        refreshClipboard()
    }

    #if os(iOS)
    func clipboardWindow(_ view: StreamClipboardFocusView, focused: Bool) {
        guard focused || clipboardFocus === view else { return }
        if clipboardFocus !== view || !focused {
            clipboard?.stop()
            clipboard = nil
        }
        clipboardFocus = focused ? view : nil
        refreshClipboard()
    }

    func clipboardChanged() { clipboard?.changed() }
    #endif

    private func refreshClipboard() {
        #if os(iOS)
        guard syncClipboard, let target = clipboardSession, canSyncClipboard,
              clipboardFocus?.focused == true else {
            clipboard?.stop()
            clipboard = nil
            return
        }
        guard clipboard?.enabled != true else { return }
        let client = agentClient
        clipboard = StreamClipboard(board: PhonePasteboard(), current: { [weak self] in
            guard let self else { return false }
            return self.clipboardSession == target && self.syncClipboard &&
                self.clipboardFocus?.focused == true && self.canSyncClipboard
        }, get: {
            await client.getClipboard(host: target.host, certSha256Hex: target.pin)
        }, set: { text in
            await client.setClipboard(host: target.host, text: text, certSha256Hex: target.pin)
        })
        clipboard?.start()
        #endif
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

    private func renewalTarget(_ device: AuroraDevice) -> AuroraTailnetGrant.Renewal? {
        guard signedIn, let account = activeAccount else { return nil }
        return .init(device: device, inventory: CompanionInventory.load(account))
    }

    private func monitorGrant(epoch: UUID, accountEpoch: UUID) {
        guard let device = activeSession?.device, let target = renewalTarget(device),
              let account = activeAccount?.id else { return }
        let elapsed = lastGrant.flatMap { $0.target == target ? MobileMediaRoute.uptimeMs - $0.time : nil }
        grantMonitor = Task { [weak self] in
            guard let client = await Task.detached(priority: .utility, operation: {
                try? AuroraClientIdentity.existing()?.certificateDER
            }).value else { return }
            var delay = elapsed.map { Int(aurora_grant_delay_ms(true, $0)) } ?? 0
            @MainActor func current() -> Bool {
                guard let self else { return false }
                return !Task.isCancelled && self.streamEpoch == epoch && self.companionEpoch == accountEpoch &&
                    self.signedIn && self.activeAccount?.id == account && self.switchingAccountId == nil &&
                    self.activeSession?.device.certSha256Hex == device.certSha256Hex &&
                    self.streamEngine.connected(to: epoch)
            }
            while current() {
                do {
                    if delay > 0 { try await Task.sleep(for: .milliseconds(delay)) }
                    guard current() else { return }
                    let renewed = try await target.renew(client: client)
                    guard current() else { return }
                    self?.lastGrant = (target, MobileMediaRoute.uptimeMs)
                    self?.activeSession?.device.publicIPv6 = renewed.publicIPv6
                    delay = Int(aurora_grant_delay_ms(true, 0))
                } catch {
                    guard current() else { return }
                    guard let retry = AuroraTailnetGrant.Renewal.retryDelay(error) else {
                        self?.lastGrant = nil
                        self?.activeSession?.device.publicIPv6 = nil
                        self?.clearClipboardSession()
                        return
                    }
                    delay = retry
                }
            }
        }
    }

    // MARK: - Stream Session Lifecycle

    public func enterStream(device: AuroraDevice, watchOnly: Bool = false, app: SunshineAppEntry? = nil) {
        let candidates = MobileMediaRoute.candidates(lan: device.lanAddress, tailnet: device.tailscaleAddress)
        guard device.online, device.canStream,
              let host = candidates.first,
              let cert = device.certSha256Hex, AuroraHostPin(cert) != nil else {
            showToast(device.online ? "当前没有可用的已配对串流路径" : "电脑当前不在线")
            return
        }
        bridge.resetTouchpad()
        onVkWheelVector(dx: 0, dy: 0)
        selectedDeviceId = device.id

        cancelDisplayMonitoring()
        topology = DisplayInventory.Topology()
        streamEpoch = UUID()
        let epoch = streamEpoch
        bitrateTask?.cancel()
        adaptiveTask?.cancel()
        adaptiveTask = nil
        privacyTask?.cancel()
        aurora_privacy_revoke(&privacy)
        let hp = profile(for: device)
        savedWallpaper = wallpaperForHost(hp.hostKey)
        draftWallpaper = savedWallpaper
        savingWallpaper = false
        let targetApp = app ?? device.apps.first ?? AuroraDevice.defaultApps[0]
        let account = activeAccount?.id
        let accountEpoch = companionEpoch
        let previous = activeSession != nil && safetyAccountEpoch == accountEpoch ? safetyBinding : nil
        let initialBinding = watchOnly ? nil : SessionSafetyBinding(
            account: account, device: device.hostUuid, app: targetApp.id,
            host: host, fingerprint: cert,
            continuing: previous
        )
        // Rebuilding a transport for the same app must not request the host's end-of-session actions.
        let resuming = initialBinding != nil && initialBinding?.id == previous?.id
        if !resuming { unlockController.resetSession() }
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
        streamEngine.setStreamVolume(hp.streamVolumePercent)
        streamEngine.setAudioMuted(!hp.playAudioOnPhone)
        activeSession = ActiveStreamSession(
            device: device,
            activeApp: targetApp,
            watchOnly: watchOnly,
            resolutionLabel: "\(dims.width)×\(dims.height)",
            codecLabel: hp.codec.rawValue,
            chromaLabel: "4:2:0",
            hdrActive: false,
            fps: hp.fps,
            bitrateKbps: hp.bitrateKbps,
            rttMs: 0
        )
        activeSession?.audioMuted = !hp.playAudioOnPhone || hp.streamVolumePercent == 0
        if initialBinding != nil { activeSession?.safety.phase = .checking }
        activeSheet = nil
        currentView = .stream

        Task {
            await streamEngine.waitForSessionStop()
            var verified: (String, AuroraProtocolService.ServerInfo)?
            for candidate in candidates {
                guard epoch == streamEpoch, companionEpoch == accountEpoch, activeAccount?.id == account else { return }
                if let info = await AuroraProtocolService.probeServerInfo(host: candidate, certSha256Hex: cert,
                                                                          expectedUUID: device.hostUuid) {
                    verified = (candidate, info)
                    break
                }
            }
            guard epoch == streamEpoch, companionEpoch == accountEpoch, activeAccount?.id == account else { return }
            if verified == nil, let target = renewalTarget(device),
               let client = try? AuroraClientIdentity.existing()?.certificateDER,
               let renewed = try? await target.renew(client: client) {
                guard epoch == streamEpoch, companionEpoch == accountEpoch, activeAccount?.id == account else { return }
                lastGrant = (target, MobileMediaRoute.uptimeMs)
                activeSession?.device.publicIPv6 = renewed.publicIPv6
                verified = (target.address, renewed.info)
            }
            guard epoch == streamEpoch, companionEpoch == accountEpoch, activeAccount?.id == account else { return }
            guard let (host, info) = verified else {
                activeSession?.safety.phase = .inactive
                showToast("无法确认被控端身份或配对状态")
                return
            }
            // Bind controls to the verified media endpoint for this session only.
            activeSession?.controlHost = host
            let binding = initialBinding.flatMap {
                SessionSafetyBinding(account: account, device: device.hostUuid, app: targetApp.id,
                                     host: host, fingerprint: cert, continuing: $0)
            }
            let video = AuroraVideoCodec.plan(preference: hp.codec.coreCode, server: info.codecSupport,
                                              hdr: hp.hdrEnabled, hevc: AuroraAppleStreamEngine.detectHardwareCodecs().hevc)
            let codec = VideoCodecOption.allCases.first { Int32($0.coreCode) == video.codec } ?? .h264
            activeSession?.device.serverCodecModeSupport = info.codecSupport
            activeSession?.codecLabel = codec.rawValue
            activeSession?.hdrActive = video.hdr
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
                hdrEnabled: video.hdr,
                yuv444Enabled: video.yuv444,
                muteHostSpeakers: !watchOnly && hp.muteHostSpeakers,
                resume: resuming,
                safetySessionID: binding?.id
            ) {
                guard epoch == streamEpoch, companionEpoch == accountEpoch, activeAccount?.id == account,
                      launch.safetySessionID == binding?.id else { return }
                mediaRoute = route
                installPlayback(launch, info: info, host: host, route: route, video: video)
                activateControls(binding, appID: launch.resolvedAppID)
                if let binding {
                    monitorRoutes(binding, appID: launch.resolvedAppID, first: true)
                }
            } else if epoch == streamEpoch, companionEpoch == accountEpoch {
                activeSession?.safety.phase = .inactive
                showToast("被控端未确认串流请求")
            }
        }
    }

    private func installPlayback(_ launch: AuroraProtocolService.StreamLaunchSnapshot,
                                 info: AuroraProtocolService.ServerInfo, host: String,
                                 route: MobileMediaRoute, video: aurora_video_plan_t) {
        guard let session = activeSession else { route.close(); return }
        let epoch = streamEpoch
        let accountEpoch = companionEpoch
        activeSession?.controlHost = host
        activeSession?.receiveStats = nil
        let attempt = UUID()
        playbackAttempt = attempt
        activeSession?.mediaPathLabel = route.initialPathLabel
        streamEngine.startMoonlightStream(
            address: route.address,
            rtspUrl: launch.sessionUrl0,
            appVersion: info.appVersion,
            serverCodecSupport: info.codecSupport,
            relayBasePort: route.basePort,
            width: Int32(session.frameWidth),
            height: Int32(session.frameHeight),
            fps: Int32(session.fps),
            bitrateKbps: Int32(session.bitrateKbps),
            video: video,
            surround51: false,
            watchOnly: session.watchOnly,
            riAesKey16: launch.riKey16,
            riAesIv16: launch.riIv16,
            epoch: epoch,
            connectionChanged: { [weak self] connected in
                guard let self, self.playbackAttempt == attempt, self.activeSession?.displayEpoch == epoch,
                      self.activeSession?.controlHost == host else { return }
                self.playbackConnected(connected, epoch: epoch, accountEpoch: accountEpoch, host: host)
            }
        )
        activeSession?.device.supportsPrivacy = info.privacy
        activeSession?.privacyDisplayOff = info.privacyDisplayOff
    }

    private func activateControls(_ binding: SessionSafetyBinding?, appID: Int,
                                  restoring mode: PrivacyProtectionMode = .off) {
        activeSession?.displayEpoch = streamEpoch
        requestPrivacy(mode == .off ? Int32(AURORA_PRIVACY_STATUS) : mode.protocolMode)
        monitorDisplays()
        restartAdaptiveBitrate()
        if let binding {
            safetyAccountEpoch = companionEpoch
            safetyBinding = binding
            safetyAppID = appID
            beginSessionSafety(binding, epoch: streamEpoch)
        }
    }

    // Route changes reuse the session ID and resolved app. The discovery
    // record stays intact even when the stream moves to a public address.
    private func monitorRoutes(_ binding: SessionSafetyBinding, appID: Int, first: Bool) {
        guard let profile = activeAccount, let session = activeSession,
              let mesh = session.device.tailscaleAddress, appID > 0 else { return }
        let epoch = streamEpoch
        let account = companionEpoch
        let device = session.device
        let peer = CompanionInventory.load(profile).known.first {
            $0.value.hostUUID == binding.scope.device && $0.value.pin == binding.scope.fingerprint
        }?.key
        let stillCurrent: PlaybackRoutes.Current = { [weak self] in
            guard let self else { return false }
            return self.streamEpoch == epoch && self.companionEpoch == account &&
                self.signedIn && self.activeAccount?.id == profile.id && self.safetyBinding == binding &&
                self.activeSession?.displayEpoch == epoch && self.currentView == .stream
        }
        let lanHint: PlaybackRoutes.Hint = {
            guard let peer else { return nil }
            let status = await Task.detached(priority: .utility) {
                AuroraNativeBridge.shared.tailnetResult("account-status", id: 87, as: AccountStatus.self)
            }.value
            guard stillCurrent(), status?.state == .connected, status?.activeId == profile.id else { return nil }
            return status?.peers?.first { $0.id == peer && $0.ipv4 == mesh && $0.online }?.lanCandidate
        }
        var observedNetwork = networkRevision
        routeMonitor = Task { [weak self] in
            var routes: PlaybackRoutes?
            while !Task.isCancelled && stillCurrent() {
                do { try await Task.sleep(for: .milliseconds(500)) } catch { return }
                guard let self, stillCurrent(), !Task.isCancelled else { return }
                let lost = self.streamEngine.transportLost(epoch)
                if !lost {
                    if self.streamEngine.starting(epoch) { continue }
                    guard self.streamEngine.connected(to: epoch) else { return }
                    if !self.streamEngine.hasVideo { continue }
                }
                if routes == nil {
                    routes = PlaybackRoutes(active: binding.host, lan: device.lanAddress, tailnet: mesh,
                        publicIPv6: device.publicIPv6.map { [$0] } ?? [], hostUUID: binding.scope.device,
                        certSha256Hex: binding.scope.fingerprint, appID: appID, first: first)
                }
                let offered = self.activeSession?.device.publicIPv6
                await routes?.replaceOffer(offered)
                let revision = self.networkRevision
                let eligible: PlaybackRoutes.Current = { [weak self] in
                    guard let self, stillCurrent(), let current = self.activeSession else { return false }
                    return self.networkRevision == revision && self.switchingAccountId == nil && !self.savingWallpaper &&
                        current.device.publicIPv6 == offered &&
                        (lost ? self.streamEngine.transportLost(epoch) :
                            self.streamEngine.connected(to: epoch) && current.allowsRouteSwitch)
                }
                guard eligible() else { continue }
                let winner = await routes?.survey(recovery: lost, networkChanged: observedNetwork != revision,
                                                  lanHint: lanHint, isCurrent: eligible)
                observedNetwork = revision
                guard !Task.isCancelled, stillCurrent() else { return }
                guard eligible(), winner != nil || lost else { continue }
                var prepared: MobileMediaRoute?
                if let winner { prepared = await MobileMediaRoute.open(winner.address) }
                guard !Task.isCancelled, eligible() else { prepared?.close(); continue }
                if !lost && prepared == nil { continue }
                self.handoff(to: winner?.address ?? binding.host, prepared: prepared, previous: binding, appID: appID)
                return
            }
        }
    }

    private func handoff(to host: String, prepared: MobileMediaRoute?,
                         previous: SessionSafetyBinding, appID: Int) {
        guard let session = activeSession, let old = mediaRoute else { prepared?.close(); return }
        let account = companionEpoch
        let hp = profile(for: session.device)
        let epoch = UUID()
        streamEpoch = epoch
        cancelDisplayMonitoring()
        adaptiveTask?.cancel()
        bitrateTask?.cancel()
        privacyTask?.cancel()
        aurora_privacy_revoke(&privacy)
        sessionSafety?.revoke()
        sessionSafety = nil
        activeSession?.displayEpoch = nil
        activeSession?.pendingFps = nil
        activeSession?.pendingBitrateKbps = nil
        activeSession?.switchingDisplay = false
        activeSession?.privacyBusy = false
        activeSession?.privacyRestoring = false
        mediaRoute = nil
        streamEngine.stopSession()

        // Keep the original relay alive until the replacement has delivered
        // a frame. A failed replacement gets exactly one resume on the old path.
        routeMonitor = Task {
            var kept: String?
            defer {
                if kept != host { prepared?.close() }
                if kept != previous.host { old.close() }
            }
            @MainActor func current() -> Bool {
                !Task.isCancelled && epoch == streamEpoch && account == companionEpoch &&
                    signedIn && activeAccount?.id == previous.scope.account && activeSession != nil
            }
            var attempts = [(previous.host, old)]
            if let prepared { attempts.insert((host, prepared), at: 0) }
            for (address, route) in attempts {
                await streamEngine.waitForSessionStop()
                guard current() else { return }
                let deadline = ContinuousClock.now.advanced(by: .seconds(10))
                guard let info = await AuroraProtocolService.probeServerInfo(host: address,
                    certSha256Hex: previous.scope.fingerprint, expectedUUID: previous.scope.device),
                    info.currentGame == appID, current(), ContinuousClock.now < deadline,
                    let binding = previous.moving(to: address) else { continue }
                let video = AuroraVideoCodec.plan(preference: hp.codec.coreCode, server: info.codecSupport,
                    hdr: hp.hdrEnabled, hevc: AuroraAppleStreamEngine.detectHardwareCodecs().hevc)
                guard let launch = await AuroraProtocolService.launchOrResumeApp(
                    host: address, certSha256Hex: previous.scope.fingerprint, appId: appID,
                    width: session.frameWidth, height: session.frameHeight, fps: session.fps,
                    hdrEnabled: video.hdr, yuv444Enabled: video.yuv444,
                    muteHostSpeakers: hp.muteHostSpeakers, resume: true, safetySessionID: previous.id,
                    timeoutSeconds: 4),
                    current(), ContinuousClock.now < deadline, launch.safetySessionID == previous.id,
                    launch.resolvedAppID == appID else { continue }
                safetyBinding = binding
                installPlayback(launch, info: info, host: address, route: route, video: video)
                while current() && (streamEngine.starting(epoch) || streamEngine.connected(to: epoch)) {
                    if ContinuousClock.now >= deadline { break }
                    if streamEngine.connected(to: epoch), streamEngine.hasVideo {
                        kept = address
                        mediaRoute = route
                        let mode = session.privacyConfirmed ? session.privacyMode : .off
                        activateControls(binding, appID: appID, restoring: mode)
                        playbackConnected(true, epoch: epoch, accountEpoch: account, host: address)
                        monitorRoutes(binding, appID: appID, first: false)
                        return
                    }
                    do { try await Task.sleep(for: .milliseconds(100)) } catch { return }
                }
                guard current() else { return }
                mediaRoute = nil
                streamEngine.stopSession()
            }
            await streamEngine.waitForSessionStop()
            if current() { showToast("未能恢复原来的远控会话") }
        }
    }

    func pollMediaPath(epoch: UUID) async {
        guard let route = mediaRoute, let lease = route.lease else { return }
        while !Task.isCancelled, streamEpoch == epoch, activeSession?.displayEpoch == epoch,
              mediaRoute?.lease == lease {
            let next = ContinuousClock.now.advanced(by: .seconds(3))
            let requested = MobileMediaRoute.uptimeMs
            let value = await route.samplePath()
            guard !Task.isCancelled, streamEpoch == epoch, activeSession?.displayEpoch == epoch,
                  mediaRoute?.lease == lease else { return }
            if let value { updateMediaPath(value, requested: requested) }
            do { try await Task.sleep(until: next, clock: .continuous) } catch { return }
        }
    }

    private func updateMediaPath(_ value: String? = nil, requested: Int64 = 0) {
        let now = MobileMediaRoute.uptimeMs
        let text: UnsafePointer<CChar>?
        if let value {
            text = value.withCString { aurora_ml_path_label($0, requested, now) }
        } else {
            text = aurora_ml_path_label(nil, 0, now)
        }
        guard let text else { return }
        let label = String(cString: text)
        if activeSession?.mediaPathLabel != label { activeSession?.mediaPathLabel = label }
    }

    func pollReceiveStats(epoch: UUID) async {
        defer {
            if streamEpoch == epoch, activeSession?.receiveStats != nil {
                activeSession?.receiveStats = nil
            }
        }
        while !Task.isCancelled, streamEpoch == epoch, activeSession?.displayEpoch == epoch {
            let sample = StreamReceiveStats.current()
            // Expire stale evidence even while the next Go request is still in flight.
            if mediaRoute?.lease != nil { updateMediaPath() }
            if activeSession?.receiveStats != sample { activeSession?.receiveStats = sample }
            do { try await Task.sleep(for: .seconds(1)) } catch { return }
        }
    }

    public func disconnectStream() {
        cancelDisplayMonitoring()
        topology = DisplayInventory.Topology()
        let accountEpoch = companionEpoch
        let ending = safetyAccountEpoch == accountEpoch ? safetyBinding : nil
        let acknowledged = sessionSafety?.state.snapshot != nil
        sessionSafety?.revoke()
        sessionSafety = nil
        safetyBinding = nil
        safetyAppID = nil
        safetyAccountEpoch = nil
        streamEpoch = UUID()
        unlockController.resetSession()
        let epoch = streamEpoch
        bitrateTask?.cancel()
        adaptiveTask?.cancel()
        adaptiveTask = nil
        privacyTask?.cancel()
        aurora_privacy_revoke(&privacy)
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
                    && session.controlHost == binding.host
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

    public func selectDisplay(_ display: RemoteDisplay, from source: ActiveStreamSession? = nil) {
        guard let session = activeSession, session.acceptsDisplayAction(from: source ?? session),
              session.sessionDisplays.contains(display), let id = UInt32(display.id),
              display.selectable, session.activeDisplay.id != display.id else { return }
        monitorDisplays(.select(id))
    }

    func addDisplay(from source: ActiveStreamSession) {
        guard let session = activeSession, session.acceptsDisplayAction(from: source),
              session.canEditDisplays, session.canCreateDisplay else { return }
        monitorDisplays(.create)
    }

    func removeDisplay(_ display: RemoteDisplay, from source: ActiveStreamSession) {
        guard let session = activeSession, session.acceptsDisplayAction(from: source),
              session.canRemove(display), let id = UInt32(display.id) else { return }
        if session.activeDisplay.id == display.id {
            guard let physical = session.physicalFallback, let fallback = UInt32(physical.id) else { return }
            monitorDisplays(.select(fallback), removeAfterSwitch: id)
        } else {
            monitorDisplays(.remove(id))
        }
    }

    private func cancelDisplayMonitoring() {
        resizeTimeout?.cancel()
        resizeTimeout = nil
        displayTask?.cancel()
        displayPause?.cancel()
        if activeSession?.pendingResolution != nil {
            streamEngine.finishResize(applied: false)
            activeSession?.pendingResolution = nil
        }
    }

    private func monitorDisplays(_ initial: DisplayInventory.Command = .list, removeAfterSwitch: UInt32? = nil) {
        guard let session = activeSession, let host = session.controlHost,
              let cert = session.device.certSha256Hex, session.displayEpoch == streamEpoch,
              session.pendingResolution == nil, initial == .list || session.canSwitchDisplay else { return }
        if case .configure(let plan) = initial {
            guard streamEngine.prepareResize(width: plan.width, height: plan.height, fps: plan.fps) else {
                showToast("当前串流无法调整分辨率")
                return
            }
            bridge.resetTouchpad()
            activeSession?.pendingResolution = plan.mode
        }
        displayTask?.cancel()
        displayPause?.cancel()
        let epoch = streamEpoch
        let operation = DisplayInventory.Flow(initial, retiring: removeAfterSwitch,
                                               interruptedFps: session.pendingFps.flatMap { Int32(exactly: $0) })
        activeSession?.pendingFps = operation.pendingFps.map { Int($0) }
        activeSession?.switchingDisplay = initial != .list && !operation.waitingForCadence
        if initial != .list { restartAdaptiveBitrate() }
        if operation.resize != nil, let deadline = operation.deadline {
            // The request task group can still be draining a cancelled TLS read at the deadline.
            resizeTimeout = Task { [weak self] in
                do { try await Task.sleep(until: deadline, clock: ContinuousClock()) } catch { return }
                guard !Task.isCancelled, let self, self.streamEpoch == epoch,
                      self.activeSession?.displayEpoch == epoch, self.activeSession?.pendingResolution != nil else { return }
                self.cancelDisplayMonitoring()
                self.activeSession?.displayInventory = nil
                self.activeSession?.switchingDisplay = false
                self.monitorDisplays()
                self.showToast("远端未确认分辨率更改，串流继续")
            }
        }
        displayTask = Task { [weak self] in
            var command = initial
            var flow = operation
            var delay: UInt64 = initial == .list ? 800 : 0
            if case .select(let id) = initial, let previous = session.displayInventory?.active?.id,
               operation.pendingFps != nil {
                let ready = await DisplayInventory.waitForSelection(from: previous, to: id) { deadline in
                    await DisplayInventory.request(.list, host: host, certificate: cert, deadline: deadline)
                }
                guard !Task.isCancelled, self?.streamEpoch == epoch else { return }
                if !ready {
                    self?.activeSession?.displayInventory = nil
                    self?.showToast("显示器状态已变化，请重新选择")
                    self?.monitorDisplays()
                    return
                }
            }
            while !Task.isCancelled {
                if delay > 0 {
                    // Privacy changes wake only the poll timer, never cancel a write or its frame barrier.
                    let pause = Task { [delay] in
                        do { try await Task.sleep(nanoseconds: delay * 1_000_000) } catch { return }
                    }
                    self?.displayPause = pause
                    await pause.value
                }
                guard !Task.isCancelled, self?.streamEpoch == epoch, self?.activeSession?.displayEpoch == epoch,
                      let revision = self?.topology.revision else { return }
                var result = await DisplayInventory.request(command, host: host, certificate: cert,
                                                           deadline: flow.deadline)
                guard let self, !Task.isCancelled, self.streamEpoch == epoch,
                      var current = self.activeSession, current.displayEpoch == epoch else { return }
                if !self.topology.accept(&result, requestedAt: revision) {
                    // Never resend a mutation. Preserve a create receipt for subsequent list polling.
                    if command == .create { flow.recordCreatedID(result?.displayId) }
                    if flow.resize == nil {
                        command = .list
                        delay = 0
                        continue
                    }
                    // A topology change invalidates the snapshot, not the resize deadline.
                    if result?.rejected != true { result = nil }
                }
                let resize = flow.resize
                let (step, next) = flow.advance(result)
                if let resize {
                    if step.present, let gen = result?.switchGeneration, let frame = result?.firstFrame {
                        guard self.streamEngine.armResize(generation: gen, firstFrame: frame, width: resize.width,
                                                          height: resize.height, fps: resize.fps) else {
                            self.cancelDisplayMonitoring()
                            self.activeSession?.switchingDisplay = false
                            self.activeSession?.displayInventory = nil
                            self.monitorDisplays()
                            self.showToast("未能切换解码尺寸，串流继续")
                            return
                        }
                    }
                    if !step.busy {
                        self.resizeTimeout?.cancel()
                        self.resizeTimeout = nil
                        self.streamEngine.finishResize(applied: !step.failed)
                        if !step.failed {
                            self.saveResolution(resize.mode, for: current.device)
                            if let fps = result?.videoFps {
                                current.fps = Int(fps)
                                if fps != resize.fps { self.streamEngine.confirmCadence(fps) }
                            }
                        } else {
                            // Don't publish speculative dimensions after a rejected or timed-out write.
                            result = nil
                        }
                    }
                } else if step.present, let gen = result?.switchGeneration, let frame = result?.firstFrame {
                    self.streamEngine.armDisplayBarrier(generation: gen, firstFrame: frame)
                }
                current.updateDisplays(result, flow: flow, busy: step.busy)
                if let fps = flow.confirmedFps {
                    self.streamEngine.confirmCadence(fps)
                    current.fps = Int(fps)
                    var profile = self.profile(for: current.device)
                    profile.fps = current.fps
                    self.saveHostProfile(profile)
                }
                if current != self.activeSession { self.activeSession = current }
                if step.failed {
                    self.showToast(resize == nil ? "远端未确认显示器更改" : "远端未确认分辨率更改，串流继续")
                }
                command = next
                delay = next == .list ? min(UInt64(step.delay_ms), UInt64(self.topology.pollMilliseconds)) : 0
            }
        }
    }

    public func selectPrivacy(_ mode: PrivacyProtectionMode) {
        requestPrivacy(mode.protocolMode)
    }

    private func requestPrivacy(_ action: Int32) {
        let epoch = streamEpoch
        let account = companionEpoch
        guard let session = activeSession, session.displayEpoch == epoch,
              let host = session.controlHost,
              let cert = session.device.certSha256Hex else { return }
        let ticket = aurora_privacy_begin(&privacy, action,
            session.device.supportsPrivacy && !session.watchOnly && !savingWallpaper, session.privacyDisplayOff)
        guard ticket != 0 else { return }
        privacyTask?.cancel()
        activeSession?.privacyBusy = true
        privacyTask = Task {
            let reply = await AuroraProtocolService.privacyRequest(host: host, certificate: cert, action: action)
            guard !Task.isCancelled, epoch == streamEpoch, account == companionEpoch,
                  activeSession?.displayEpoch == epoch else { return }
            let now = Int64(DispatchTime.now().uptimeNanoseconds / 1_000_000)
            let result = aurora_privacy_finish(&privacy, ticket, reply, now)
            guard result.accepted else { return }
            let confirmed = PrivacyProtectionMode.allCases.first { $0.protocolMode == privacy.mode }
            if let confirmed {
                if confirmed != session.privacyMode || (!session.privacyConfirmed && confirmed == .displayOff) {
                    topology.begin(previous: session.displayInventory?.activeDisplayId, displayOff: confirmed == .displayOff)
                    displayPause?.cancel()
                }
                activeSession?.privacyMode = confirmed
            }
            activeSession?.privacyConfirmed = confirmed != nil
            activeSession?.privacyBusy = false
            activeSession?.privacyRestoring = privacy.restore_until_ms != 0
            if privacy.mode == Int32(AURORA_PRIVACY_UNSUPPORTED) { activeSession?.device.supportsPrivacy = false }
            if result.mismatch { showToast(confirmed == nil ? "远端未确认隐私保护状态" : "远端未应用此模式") }
            let delay = aurora_privacy_next_read(&privacy, now)
            guard delay > 0 else { return }
            do { try await Task.sleep(nanoseconds: UInt64(delay) * 1_000_000) } catch { return }
            guard !Task.isCancelled, epoch == streamEpoch, account == companionEpoch else { return }
            requestPrivacy(Int32(AURORA_PRIVACY_STATUS))
        }
    }

    private func wallpaperForHost(_ key: String) -> WallpaperChoice {
        guard let id = UserDefaults.standard.string(forKey: "aurora.wallpaper.\(key)") else { return .auroraDefault }
        return WallpaperChoice.builtInPresets.first { $0.id == id } ?? .auroraDefault
    }

    public func savePrivacyScreensaver() {
        let epoch = streamEpoch
        let account = companionEpoch
        guard !savingWallpaper, let session = activeSession, session.displayEpoch == epoch else { return }
        let device = session.device
        let ticket = aurora_privacy_begin(&privacy, Int32(AURORA_PRIVACY_WRITE_IMAGE),
            device.supportsPrivacy && !session.watchOnly, session.privacyDisplayOff)
        guard ticket != 0 else { return }
        let choice = draftWallpaper
        let hostKey = profile(for: device).hostKey
        savingWallpaper = true
        privacyTask = Task {
            let reply = await AuroraProtocolService.saveAppearance(choice, for: session.controlDevice)
            guard !Task.isCancelled, epoch == streamEpoch, account == companionEpoch,
                  activeSession?.displayEpoch == epoch else { return }
            let result = aurora_privacy_finish(&privacy, ticket, reply, Int64(DispatchTime.now().uptimeNanoseconds / 1_000_000))
            guard result.accepted else { return }
            savingWallpaper = false
            switch result.receipt {
            case Int32(AURORA_PRIVACY_SAVED), Int32(AURORA_PRIVACY_SAVED_LIVE): break
            case Int32(AURORA_PRIVACY_IMAGE_UNSUPPORTED): showToast("被控端暂不支持自定义屏保"); return
            case Int32(AURORA_PRIVACY_UNCONFIRMED): showToast("保存结果待确认，已保留所选图片"); return
            default: showToast("保存失败，已保留所选图片"); return
            }
            savedWallpaper = choice
            UserDefaults.standard.set(choice.isCustom ? nil : choice.id, forKey: "aurora.wallpaper.\(hostKey)")
            if activeSheet == .screensaver { closeSheet() }
            showToast(result.receipt == Int32(AURORA_PRIVACY_SAVED_LIVE)
                ? "样式已保存，正在更新当前屏保" : "样式已保存，下次开启隐私屏保时生效")
        }
    }

    // MARK: - Touchpad, Keyboard & `vkplan`

    public func handleTouchpadMove(delta: CGSize, dtMs: Float, stageWidth: CGFloat) {
        guard var s = activeSession, !s.watchOnly, s.pendingResolution == nil else { return }
        let step = bridge.stepTouchpad(
            deltaPt: delta,
            dtMs: dtMs,
            remoteWidth: s.frameWidth,
            stageWidthPt: stageWidth
        )
        guard step.dx != 0 || step.dy != 0 else { return }
        streamEngine.sendRelativeMouse(dx: step.dx, dy: step.dy)
        s.cursorX = min(1, max(0, s.cursorX + CGFloat(step.dx) / CGFloat(max(1, s.frameWidth))))
        s.cursorY = min(1, max(0, s.cursorY + CGFloat(step.dy) / CGFloat(max(1, s.frameHeight))))
        activeSession = s
    }

    public func handleTouchpadClick(right: Bool = false) {
        guard let s = activeSession, !s.watchOnly, s.pendingResolution == nil else { return }
        streamEngine.sendMouseClick(rightButton: right)
    }

    public func handleTouchpadScroll(deltaY: CGFloat) {
        guard let s = activeSession, !s.watchOnly, s.pendingResolution == nil else { return }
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

    // MARK: - Sidecar Productivity (`AuroraAgent` Terminal, Port-Forward, Files)

    public func connectOrResumeTerminal() {
        guard MobileView.terminal.isAvailable else { return }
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
        guard MobileView.terminal.isAvailable else { return }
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
        guard MobileView.portForward.isAvailable else { return }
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
        guard MobileView.portForward.isAvailable else { return }
        guard let result = bridge.tailnetResult("port-forward-stop", id: 100, params: ["id": id],
                                                as: [String: Bool].self), let stopped = result["stopped"] else {
            showToast("无法关闭端口映射")
            return
        }
        portForwards.removeAll { $0.id == id }
        showToast(stopped ? "已关闭端口映射" : "端口映射已结束")
    }

    public func refreshRemoteFiles() {
        guard MobileView.fileHub.isAvailable else { return }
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

    public func uploadFileData(fileName: String, data: Data) {
        guard MobileView.fileHub.isAvailable else { return }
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
