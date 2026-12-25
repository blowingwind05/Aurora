// SPDX-License-Identifier: GPL-3.0-only
import Combine
import AuroraCoreC
import CryptoKit
import Foundation
import Network
import SwiftUI

extension AuroraAgentLockState {
    var ordinaryDesktop: Bool {
        sessionStateKnown && supported && locked == false && !passwordFocused
    }
}

@MainActor
public final class AuroraMobileStore: ObservableObject {
    let log = AuroraMobileLog.shared

    @Published public private(set) var currentView: MobileView = .devices {
        didSet { if currentView != oldValue { refreshClipboard() } }
    }
    @Published public var signedIn: Bool = false {
        didSet {
            if !signedIn {
                restartCovers()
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
    @Published var defaultHDR = false {
        didSet { UserDefaults.standard.set(defaultHDR, forKey: "aurora.defaultHDR") }
    }
    private var chromaSupport: ChromaSupport?
    private var applyInitialVideoIntent = false
    private var failedAV1: UInt32?
    private var attemptedAV1Recovery = false
    private var formatOperation: DisplayInventory.Resize?
    @Published public var lowLatencyDecode: Bool = true

    // Virtual game controls
    @Published public var vkPresets: [VkPlanPreset] = AuroraVkPlanRepository.loadBuiltInPresets()

    // Real Sidecar Productivity State (`AuroraAgent` + `tsnet` — zero mock history!)
    @Published public var terminalSessionId: String? = nil
    @Published public var terminalConnected: Bool = false
    @Published public var terminalLines: [TerminalLineItem] = []
    @Published public var portForwards: [PortForwardRuleItem] = []
    @Published public var remoteFiles: [TransferQueueItem] = []

    @Published public var activeSheet: SheetKind? = nil {
        didSet { if oldValue != activeSheet { refreshClipboard() } }
    }
    private(set) var unlockEnableOnSave = false
    @Published public var selectedDeviceId: String = ""
    @Published public var pendingPowerAction: PowerActionKind? = nil

    @Published public var savedWallpaper: WallpaperChoice = WallpaperChoice.screensavers[0]
    @Published public var draftWallpaper: WallpaperChoice = WallpaperChoice.screensavers[0]
    @Published public var savingWallpaper: Bool = false
    @Published private(set) var wallpaperFeedback: Bool?
    private var feedbackTask: Task<Void, Never>?

    var wallpaperButtonTitle: String {
        if savingWallpaper { return "保存中…" }
        guard let wallpaperFeedback else { return "保存并应用" }
        return wallpaperFeedback ? "已应用" : "重试"
    }

    func clearWallpaperFeedback() {
        feedbackTask?.cancel()
        wallpaperFeedback = nil
    }

    private func finishWallpaperSave(_ success: Bool) {
        clearWallpaperFeedback()
        wallpaperFeedback = success
        feedbackTask = Task { [weak self] in
            do { try await Task.sleep(for: .milliseconds(1500)) } catch { return }
            self?.wallpaperFeedback = nil
        }
    }

    @Published public var activeSession: ActiveStreamSession? = nil {
        didSet {
            if (oldValue == nil) != (activeSession == nil) { restartCovers() }
            if oldValue?.device != activeSession?.device || oldValue?.watchOnly != activeSession?.watchOnly ||
                oldValue?.playbackActive != activeSession?.playbackActive ||
                oldValue?.controlHost != activeSession?.controlHost ||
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
    private var startupTask: Task<Void, Never>?
    private var routeMonitor: Task<Void, Never>?
    private var grantMonitor: Task<Void, Never>?
    private var lastGrant: (target: AuroraTailnetGrant.Renewal, time: Int64)?
    private var keyboardState = aurora_ios_keys_t()
    private var keyboardOwner: (epoch: UUID, account: UUID, host: String, pin: String)?
    private var keyReleaseRetry: Task<Void, Never>?
    private var deferredKeyboardBlur = false
    private var streamEpoch = UUID() {
        willSet {
            releaseKeyboardModifiers(epoch: streamEpoch, hardware: true)
            resetDesktopKeyboard()
        }
        didSet {
            firstCoverTask?.cancel()
            firstCoverTask = nil
            log.resetStreamPolls()
            failedAV1 = nil
            startupTask?.cancel()
            startupTask = nil
            grantMonitor?.cancel()
            grantMonitor = nil
            routeMonitor?.cancel()
            routeMonitor = nil
            clearClipboardSession()
            stopUnlockPlayback()
        }
    }
    @Published private(set) var unlockBusy = false {
        didSet { refreshClipboard() }
    }
    @Published private(set) var unlockStatus: String?
    @Published private(set) var streamLockState: AuroraAgentLockState? {
        didSet { if oldValue?.locked != streamLockState?.locked { refreshClipboard() } }
    }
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
    private var clipboard: StreamClipboardSession?
    #if os(iOS)
    private weak var clipboardFocus: StreamClipboardFocusView?
    #endif
    private var safetyBinding: SessionSafetyBinding?
    private var safetyAppID: Int?
    private var safetyAccountEpoch: UUID?
    private var sessionSafety: SessionSafetyController?
    private var accountRead: Task<Void, Never>?
    @Published var home = HomeStartup() {
        didSet { if home.phase != oldValue.phase { restartCovers() } }
    }
    private var tailnetDir = ""
    private let homeStarted = MobileMediaRoute.uptimeMs
    private var discoveryDeadline = ContinuousClock.now

    var confirmedHomeAccount: AccountProfile? {
        guard signedIn, home.phase == .ready || home.phase == .discovering else { return nil }
        return activeAccount
    }

    func retryHomeStatus() async {
        while !Task.isCancelled && (home.phase == .checking || home.phase == .waiting || home.phase == .approval) {
            do { try await Task.sleep(for: .milliseconds(home.phase == .checking ? 600 : 3000)) }
            catch { return }
            guard !Task.isCancelled, !accountRefreshing, switchingAccountId == nil, activeSession == nil,
                  home.phase == .checking || home.phase == .waiting || home.phase == .approval else { continue }
            refreshAccount()
        }
    }
    private var lineSeq: Int64 = 1
    private var terminalReadOffset: Int64 = 0
    private var lastWheelMask: UInt8 = 0

    deinit {
        firstCoverTask?.cancel()
        coverTask?.cancel()
        pathMonitor.cancel()
    }

    private let pathMonitor = NWPathMonitor()
    private var networkUnavailable = false {
        didSet { if networkUnavailable != oldValue { restartCovers() } }
    }
    private var networkRevision: UInt64 = 0

    public init() {
        let defaults = UserDefaults.standard
        if let previous = defaults.string(forKey: "aurora.defaultInput") {
            let mode = TouchInputMode.saved(previous)
            defaultInputMode = mode
            if previous != mode.rawValue { defaults.set(mode.rawValue, forKey: "aurora.defaultInput") }
        }
        if defaults.object(forKey: "aurora.lowLatencyDecode") != nil {
            lowLatencyDecode = defaults.bool(forKey: "aurora.lowLatencyDecode")
        }
        defaultHDR = defaults.bool(forKey: "aurora.defaultHDR")

        let supportDir = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
            ?? URL(fileURLWithPath: NSTemporaryDirectory())
        tailnetDir = supportDir.appendingPathComponent("AuroraTailnet", isDirectory: true).path
        pathMonitor.pathUpdateHandler = { [weak self] path in
            Task { @MainActor [weak self] in
                guard let self else { return }
                if self.networkUnavailable != (path.status == .unsatisfied) {
                    self.log.record("network.path", path.status == .unsatisfied ? .failed("offline") : .ok)
                }
                self.networkUnavailable = path.status == .unsatisfied
                self.networkRevision &+= 1
                if self.networkUnavailable, self.activeSession == nil,
                   self.home.phase != .signedOut, self.home.phase != .approval {
                    self.home.phase = .waiting
                    return
                }
                guard self.coverForeground, self.currentView == .devices, self.activeSession == nil,
                      self.signedIn, !self.accountRefreshing, self.switchingAccountId == nil else { return }
                self.refreshDevices()
            }
        }
        Task { [weak self] in
            let result = await Task.detached(priority: .utility) { ChromaSupport.probe() }.value
            self?.chromaSupport = result
        }
        pathMonitor.start(queue: DispatchQueue(label: "Aurora.NetworkPath"))
        refreshAccount()

    }

    public var selectedDevice: AuroraDevice? {
        devices.first(where: { $0.id == selectedDeviceId }) ?? devices.first
    }

    public func profile(for device: AuroraDevice) -> HostStreamProfile {
        let key = device.hostUuid.isEmpty ? device.id : device.hostUuid
        var profile = HostStreamProfile.load(key: key, cached: hostProfiles[key], input: defaultInputMode,
                                             defaults: .standard)
        if profile.hdrLast == nil, UserDefaults.standard.object(forKey: "aurora.defaultHDR") != nil {
            profile.hdrEnabled = defaultHDR
        }
        return profile
    }

    public func saveHostProfile(_ profile: HostStreamProfile) {
        hostProfiles[profile.hostKey] = profile
        profile.save(to: .standard)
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
    private var firstCoverTask: Task<Void, Never>?
    private var coverTask: Task<Void, Never>?
    private var coverWake: ContinuousClock.Instant?
    private var fetchingCover: DeviceCoverTarget?
    private var coverTargets: [DeviceCoverTarget] = []
    private var coverForeground = false
    @Published private var previews: [String: DeviceCoverCache.Preview] = [:]

    @Published private var missingCovers: Set<String> = []

    func coverKey(for device: AuroraDevice) -> String? {
        home.liveLANKeys[device.id] ?? coverTargets.first(where: { $0.id == device.id })?.key
    }

    func coverImage(_ key: String?) -> CGImage? {
        key.flatMap { previews[$0]?.image }
    }

    func waitingForCover(_ key: String?) -> Bool {
        guard let key else { return false }
        return previews[key] == nil && !missingCovers.contains(key)
    }

    func loadStartupCover(_ key: String?) async {
        guard let key, waitingForCover(key) else { return }
        let cached = await coverCache.cached(key: key)
        guard !Task.isCancelled, previews[key] == nil,
              home.liveLANKeys.values.contains(key) || home.cards.contains(where: { $0.coverKey == key }) else { return }
        if let cached { previews[key] = cached }
        else { missingCovers.insert(key) }
    }

    func setCoverForeground(_ foreground: Bool) {
        // Foreground still gates path-triggered discovery, never the cover clock.
        coverForeground = foreground
        // The system may not have delivered a sleeping task's timer yet.
        if foreground, let coverWake, coverWake <= ContinuousClock.now { restartCovers() }
    }

    // Defer cover traffic during playback without resetting per-device deadlines.
    private var canRefreshCovers: Bool {
        activeSession == nil && !networkUnavailable && switchingAccountId == nil &&
            home.phase == .ready && confirmedHomeAccount != nil && !coverTargets.isEmpty
    }

    private func renewCover(_ target: DeviceCoverTarget) async -> String? {
        guard !Task.isCancelled, canRefreshCovers, coverTargets.contains(target),
              let device = devices.first(where: { $0.id == target.id && $0.online }),
              let account = confirmedHomeAccount,
              let (renewal, client) = await coverCache.renewalCredentials(for: target, device: device, account: account),
              !Task.isCancelled, canRefreshCovers, confirmedHomeAccount == account, coverTargets.contains(target),
              (try? await renewal.renew(client: client)) != nil,
              !Task.isCancelled, canRefreshCovers, coverTargets.contains(target) else { return nil }
        return renewal.address
    }

    private func restartCovers() {
        // Preserve an authenticated transfer on roster reorder, but cancel
        // stale routes and recompute the next wake for newly online devices.
        if canRefreshCovers, let fetchingCover, coverTargets.contains(fetchingCover) { return }
        coverTask?.cancel()
        coverTask = nil
        coverWake = nil
        fetchingCover = nil
        guard canRefreshCovers else { return }
        coverTask = Task(priority: .utility) { [weak self, coverCache] in
            while !Task.isCancelled, let targets = self?.coverTargets {
                for target in targets where self?.waitingForCover(target.key) == true {
                    guard !Task.isCancelled else { return }
                    let cached = await coverCache.cached(target)
                    guard !Task.isCancelled, self?.coverTargets.contains(target) == true else { continue }
                    if let cached { self?.previews[target.key] = cached }
                    else { self?.missingCovers.insert(target.key) }
                }
                let firstImages = Set(targets.filter { self?.previews[$0.key] == nil }.map(\.key))
                let ordered = targets.sorted { firstImages.contains($0.key) && !firstImages.contains($1.key) }
                for target in ordered where !target.routes.isEmpty {
                    guard !Task.isCancelled, self?.canRefreshCovers == true else { return }
                    guard self?.coverTargets.contains(target) == true else { continue }
                    let revision = self?.previews[target.key]?.revision ?? ""
                    self?.fetchingCover = target
                    let preview = await coverCache.refresh(target, revision: revision, renew: { [weak self] in
                        await self?.renewCover(target)
                    })
                    guard !Task.isCancelled else { return }
                    self?.fetchingCover = nil
                    if let preview, self?.coverTargets.contains(target) == true {
                        self?.previews[target.key] = preview
                    }
                }
                let revisions = self?.previews.mapValues(\.revision) ?? [:]
                let deadline = await coverCache.nextCheck(for: targets, revisions: revisions)
                guard !Task.isCancelled else { return }
                guard self?.coverTargets == targets else { continue }
                guard let deadline else {
                    self?.coverTask = nil
                    return
                }
                // ContinuousClock includes suspended time. Resume with one due pass.
                self?.coverWake = deadline
                do { try await Task.sleep(until: deadline, clock: .continuous) } catch { return }
                guard !Task.isCancelled else { return }
                self?.coverWake = nil
            }
        }
    }

    private var terminalTarget: String?
    private var filesTarget: String?

    private func stopDiscovery() {
        discoveryID = UUID()
        home.endLANScan()
        discoveryTask?.cancel()
        discoveryTask = nil
        devicesRefreshing = false
    }

    private func resetCompanions() {
        if activeSheet == .deviceMore { closeSheet() }
        firstCoverTask?.cancel()
        firstCoverTask = nil
        lastGrant = nil
        coverTargets = []
        restartCovers()
        let retained = Set(home.cards.compactMap(\.coverKey))
        previews = previews.filter { retained.contains($0.key) }
        missingCovers.formIntersection(retained)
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

    func offlineRemoval(for device: AuroraDevice) -> OfflineDeviceRemoval? {
        guard currentView == .devices, activeSheet == .deviceMore, activeSession == nil,
              switchingAccountId == nil, home.phase == .ready, let profile = confirmedHomeAccount,
              selectedDeviceId == device.id, let target = coverTargets.first(where: { $0.id == device.id })
        else { return nil }
        return OfflineDeviceRemoval(device: device, binding: target.binding, profile: profile, epoch: companionEpoch)
    }

    func removeOfflineDevice(_ request: OfflineDeviceRemoval) {
        guard let device = devices.first(where: { $0.id == request.deviceID }),
              offlineRemoval(for: device) == request, !accountRefreshing, let profile = confirmedHomeAccount,
              let removed = request.confirm(profile: profile, epoch: companionEpoch,
                                            selectedID: selectedDeviceId, devices: devices) else { return }
        // Invalidate in-flight LAN callbacks, mesh results and the polling
        // batch before the next suspension can publish an older inventory.
        stopDiscovery()
        closeSheet()
        let keys = Set(coverTargets.filter { removed.contains($0.id) }.map(\.key))
        home.removeCards(keys, for: profile)
        coverTargets.removeAll { removed.contains($0.id) }
        previews = previews.filter { !keys.contains($0.key) }
        missingCovers.subtract(keys)
        companionLockStates = companionLockStates.filter { !removed.contains($0.key) }
        devices.removeAll { removed.contains($0.id) }
        selectedDeviceId = devices.first?.id ?? ""
        restartCovers()
    }

    public func refreshDevices() {
        guard !devicesRefreshing, !accountRefreshing else { return }
        if home.phase != .ready { refreshAccount(); return }
        guard signedIn, let profile = activeAccount else {
            refreshAccount()
            return
        }
        discover(profile, peers: nil)
    }

    // Publish a real paired row, never a promoted snapshot. The full scan
    // alone persists routes, refreshes wallpapers and reconciles other peers.
    private func publishLAN(_ host: CompanionHost, profile: AccountProfile, inventory: CompanionInventory,
                            peers: [CompanionPeer], generation: UUID, started: Int64) {
        guard !Task.isCancelled, generation == discoveryID, !networkUnavailable,
              signedIn, switchingAccountId == nil, confirmedHomeAccount == profile,
              !profile.id.isEmpty, !profile.login.isEmpty, !profile.network.isEmpty,
              let peer = peers.first(where: { $0.id == host.binding.peerID && $0.isNode }),
              host.device.online, host.device.canStream, let address = host.device.lanAddress,
              inventory.known[peer.id]?.matches(host.binding) == true,
              home.phase == .discovering || !devices.contains(where: {
                  $0.id == host.device.id && $0.online && $0.canStream
              }) else { return }
        var scoped = inventory
        scoped.attach(address, to: host.binding)
        guard let target = DeviceCoverTarget(host, account: profile, inventory: scoped),
              home.stageLAN(id: host.device.id, coverKey: target.key, for: profile) else { return }
        // A tap on the early LAN card can precede the full catalog merge.
        coverTargets.removeAll { $0.id == target.id }
        coverTargets.append(target)
        var device = host.device
        device.tailscaleAddress = peer.ipv4
        if let cached = home.cards.first(where: { $0.coverKey == target.key }) {
            device.wallpaperId = cached.wallpaper
        }
        if let index = devices.firstIndex(where: { $0.id == device.id }) {
            devices[index] = device
        } else {
            devices.append(device)
        }
        if selectedDeviceId.isEmpty { selectedDeviceId = device.id }
        let now = MobileMediaRoute.uptimeMs
        log.record("discovery.publish", .ok, .init("stage", "paired_lan"), .init("online", home.liveLANKeys.count),
                   .init("elapsed_ms", now - started), .init("since_start_ms", now - homeStarted))
    }

    private func discover(_ profile: AccountProfile, peers: [CompanionPeer]?,
                          replies: [String: DecodedPresencePacket]? = nil) {
        stopDiscovery()
        let generation = discoveryID
        let started = MobileMediaRoute.uptimeMs
        let early = home.phase == .discovering || !devices.contains(where: { $0.online && $0.canStream })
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
                    log.poll(.discovery, .failed(status == nil ? "no_status" : "account_not_current"),
                             .init("stage", "before_discovery"))
                    resetCompanions()
                    home.phase = .waiting
                    refreshAccount()
                    return
                }
                candidates = status.peers ?? []
            }
            guard !Task.isCancelled, generation == discoveryID, confirmedHomeAccount == profile,
                  switchingAccountId == nil else { return }
            let saved = CompanionInventory.load(profile)
            let ready: CompanionInventory.LANReady = { [weak self] host in
                guard early else { return }
                self?.publishLAN(host, profile: profile, inventory: saved, peers: candidates,
                                 generation: generation, started: started)
            }
            let scanStart = MobileMediaRoute.uptimeMs
            async let localScan = saved.scanLAN(candidates, ready: ready)
            let mesh = await CompanionDiscovery.discover(candidates, known: saved.known, client: agentClient, replies: replies)
            guard !Task.isCancelled, generation == discoveryID else { return }
            if early {
                log.record("discovery.mesh", .ok, .init("peers", candidates.count), .init("devices", mesh.count),
                           .init("elapsed_ms", MobileMediaRoute.uptimeMs - scanStart))
            }
            let local = await localScan
            guard !Task.isCancelled, generation == discoveryID else { return }
            var inventory = saved
            // The first authenticated exchange may establish a direct path.
            // Read it after discovery so a cold connection need not wait for the next refresh.
            let latest = await Task.detached {
                AuroraNativeBridge.shared.tailnetResult("account-status", id: 79, as: AccountStatus.self)
            }.value
            guard !Task.isCancelled, generation == discoveryID else { return }
            guard let latest, latest.activeId == profile.id, latest.state == .connected,
                  latest.profiles.contains(profile) else {
                log.poll(.discovery, .failed(latest == nil ? "no_status" : "account_not_current"),
                         .init("stage", "after_discovery"))
                home.phase = .waiting
                return
            }
            let roster = latest.peers ?? []
            let members = Set(roster.filter(\.isNode).map(\.id))
            inventory.recordMesh(mesh, members: members)
            let revoked = Set(local.verified.filter { !members.contains($0.binding.peerID) }.map { $0.device.id })
            if !revoked.isEmpty {
                let staged = home.liveLANKeys
                devices.removeAll { revoked.contains($0.id) && staged[$0.id] != nil }
                home.removeLAN(revoked)
            }
            let refreshed = inventory
            let resolved = await inventory.merge(mesh, peers: roster, client: agentClient, previous: local,
                ready: { [weak self] host in
                    guard early else { return }
                    self?.publishLAN(host, profile: profile, inventory: refreshed, peers: roster,
                                     generation: generation, started: started)
                })
            guard !Task.isCancelled, generation == discoveryID, confirmedHomeAccount == profile,
                  switchingAccountId == nil else { return }
            inventory.save(profile)
            if let current = activeSession, home.liveLANKeys[current.device.id] != nil,
               let host = resolved.first(where: { $0.capabilitiesVerified &&
                   $0.device.hostUuid == current.device.hostUuid && $0.binding.pin == current.device.certSha256Hex &&
                   $0.device.lanAddress == current.controlHost }) {
                var enriched = current.device
                enriched.supportsClipboard = host.device.supportsClipboard
                enriched.supportsPower = host.device.supportsPower
                enriched.supportsFiles = host.device.supportsFiles
                enriched.supportsTerminal = host.device.supportsTerminal
                activeSession?.device = enriched
            }
            let targets = resolved.compactMap { DeviceCoverTarget($0, account: profile, inventory: inventory) }
            if targets != coverTargets {
                coverTargets = targets
                let keys = Set(targets.map(\.key))
                previews = previews.filter { keys.contains($0.key) }
                missingCovers.formIntersection(keys)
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
            log.poll(.discovery, .ok, .init("peers", candidates.count), .init("devices", devices.count),
                     .init("online", devices.filter(\.online).count), .init("lan", local.verified.count),
                     .init("elapsed_ms", MobileMediaRoute.uptimeMs - started))
            // An empty first mesh can precede the initial presence replies.
            let coverKeys = Dictionary(targets.map { ($0.id, $0.key) }, uniquingKeysWith: { first, _ in first })
            home.finish(devices, for: profile, warming: ContinuousClock.now < discoveryDeadline, coverKeys: coverKeys)
            if selectedDeviceId.isEmpty { selectedDeviceId = devices.first?.id ?? "" }
            if peers == nil && currentView == .devices { showToast(devices.isEmpty ? "暂未发现已授权的电脑" : "设备列表已刷新") }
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
        var warmUntil = ContinuousClock.now.advanced(by: .seconds(8))
        var observedNetwork = networkRevision
        var observedProfile = activeAccount
        var observedDiscovery = discoveryID
        while !Task.isCancelled {
            if observedNetwork != networkRevision || observedProfile != activeAccount || observedDiscovery != discoveryID {
                observedNetwork = networkRevision
                observedProfile = activeAccount
                observedDiscovery = discoveryID
                previous = nil
                announcements = [:]
                warmUntil = ContinuousClock.now.advanced(by: .seconds(8))
            }
            let warming = !devices.contains(where: { $0.online }) && ContinuousClock.now < warmUntil && activeSession == nil
            do { try await Task.sleep(for: .milliseconds(warming ? 400 : 3000)) } catch { return }
            guard observedDiscovery == discoveryID, currentView == .devices, !devicesRefreshing, !accountRefreshing,
                  home.phase == .ready || home.phase == .discovering,
                  signedIn, let profile = activeAccount, activeSession == nil else { continue }
            let pollStart = MobileMediaRoute.uptimeMs
            let status = await Task.detached {
                AuroraNativeBridge.shared.tailnetResult("account-status", id: 80, as: AccountStatus.self)
            }.value
            guard !Task.isCancelled, observedDiscovery == discoveryID, activeAccount == profile, currentView == .devices,
                  !devicesRefreshing, !accountRefreshing else { continue }
            guard let status, status.activeId == profile.id, status.profiles.contains(profile),
                  status.state == .connected else {
                log.poll(.devices, .failed(status == nil ? "no_status" : "account_not_current"),
                         .init("stage", "account_status"))
                home.phase = .waiting
                continue
            }
            if let updated = status.profiles.first(where: { $0.id == profile.id }), updated == profile,
               updated.avatarUrl != profile.avatarUrl {
                home.observe(.connected, profile: updated, discover: false)
                activeAccount = updated
                accounts = status.profiles
            }
            let revision = networkRevision
            let peers = status.peers ?? []
            // Presence is read-only. Do not issue a new client grant on every timer tick.
            // This account-status already confirmed the signed-in profile and
            // its roster. A newly arrived roster need not wait for a UDP round.
            if previous != peers, signedIn, switchingAccountId == nil, confirmedHomeAccount == profile,
               !devices.contains(where: { $0.online && $0.canStream }),
               !CompanionInventory.load(profile).localRoutes(peers).isEmpty {
                previous = peers
                announcements = [:]
                discover(profile, peers: peers)
                observedDiscovery = discoveryID
                continue
            }
            let current = await CompanionDiscovery.announcements(peers)
            guard !Task.isCancelled, observedDiscovery == discoveryID, revision == networkRevision, currentView == .devices,
                  home.phase == .ready || home.phase == .discovering,
                  activeSession == nil, activeAccount == profile, !devicesRefreshing, !accountRefreshing else { continue }
            // Wallpaper changes alone must not issue fresh grants or probe capabilities.
            let routing = current.mapValues(\.withoutWallpaper)
            let refresh = previous != peers || announcements != routing ||
                (home.phase == .discovering && ContinuousClock.now >= discoveryDeadline)
            log.poll(.devices, .ok, .init("peers", peers.count), .init("replies", current.count),
                     .init("refresh", refresh ? 1 : 0), .init("elapsed_ms", MobileMediaRoute.uptimeMs - pollStart))
            if refresh {
                previous = peers
                announcements = routing
                discover(profile, peers: peers, replies: current)
                observedDiscovery = discoveryID
            } else if confirmedHomeAccount == profile {
                var changed = false
                for index in coverTargets.indices {
                    let peer = coverTargets[index].binding.peerID
                    let hint = current[peer]?.wallpaperRevision ?? ""
                    if coverTargets[index].wallpaperRevision != hint {
                        coverTargets[index].wallpaperRevision = hint
                        changed = true
                    }
                }
                if changed { restartCovers() }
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
            let directory = tailnetDir
            let initStart = MobileMediaRoute.uptimeMs
            let initialized = await Task.detached {
                AuroraNativeBridge.shared.tailnetInit(rootDir: directory, deviceModel: "iPhone")
            }.value
            guard !Task.isCancelled else { return }
            if home.phase == .checking {
                log.record("home.tailnet_init", initialized ? .ok : .failed("unavailable"),
                           .init("elapsed_ms", MobileMediaRoute.uptimeMs - initStart))
            }
            guard initialized else {
                log.poll(.account, .failed("initialization_failed"), .init("stage", "tailnet_init"))
                home.phase = .waiting
                return
            }
            let deadline = ContinuousClock.now + .seconds(15)
            repeat {
                let pollStart = MobileMediaRoute.uptimeMs
                let status = await Task.detached {
                    AuroraNativeBridge.shared.tailnetResult("account-status", id: 5, as: AccountStatus.self)
                }.value
                guard !Task.isCancelled else { return }
                guard let status else {
                    log.poll(.account, .failed("no_status"), .init("stage", "account_status"))
                    home.phase = .waiting
                    return
                }
                let profile = status.profiles.first { $0.id == status.activeId }
                let running = status.state == .connected
                log.accountPoll(status.state, hasProfile: profile?.id.isEmpty == false, offline: networkUnavailable, elapsed: MobileMediaRoute.uptimeMs - pollStart)
                let scopeStart = MobileMediaRoute.uptimeMs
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
                if identityChanged { home.clear(.checking) }
                let pending = changed || home.phase != .ready
                if pending && (changed || home.phase != .discovering) {
                    discoveryDeadline = ContinuousClock.now + .seconds(8)
                }
                home.observe(status.state, profile: profile, discover: pending)
                if networkUnavailable && home.phase != .signedOut && home.phase != .approval {
                    home.phase = .waiting
                }
                if changed { resetCompanions() }
                signedIn = running
                accounts = status.profiles
                activeAccount = profile
                if unlockAccount != scope {
                    stopUnlockPlayback()
                    unlockAccount = scope
                    if scope != nil { startUnlockPlayback() }
                }
                if running, let profile, !profile.id.isEmpty, !networkUnavailable, pending || currentView == .devices {
                    if pending {
                        let now = MobileMediaRoute.uptimeMs
                        log.record("home.account_ready", .ok, .init("peers", status.peers?.count ?? 0),
                                   .init("scope_ms", now - scopeStart), .init("elapsed_ms", now - initStart),
                                   .init("since_start_ms", now - homeStarted))
                    }
                    discover(profile, peers: status.peers ?? [])
                }
                guard waitForLoginURL, !signedIn else { return }
                if status.state == .needsApproval {
                    showToast("此设备正在等待 Tailscale 管理员批准")
                    return
                }
                if !status.authUrl.isEmpty, let url = URL(string: status.authUrl) {
                    log.record("login.browser", .ok)
                    browserLoginURL = url
                    return
                }
                do { try await Task.sleep(for: .seconds(1)) } catch { return }
            } while ContinuousClock.now < deadline
            log.record("login.browser", .failed("timeout"))
            showToast("暂未收到登录链接，请稍后重试")
        }
    }

    public func signIn() {
        guard let pending = bridge.tailnetResult("login", id: 1, as: [String: Bool].self)?["pending"] else {
            log.record("login.request", .failed("no_confirmation"))
            showToast("无法启动 Tailscale 登录")
            return
        }
        log.record("login.request", pending ? .pending : .ok)
        readAccount(waitForLoginURL: pending)
    }

    public func confirmLogout() {
        guard bridge.tailnetResult("logout", id: 2, as: [String: Bool].self) != nil else {
            log.record("account.logout", .failed("no_confirmation"))
            showToast("无法退出 Tailscale 登录")
            return
        }
        log.record("account.logout", .ok)
        log.resetDevicePolls()
        home.clear(.signedOut)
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
                log.record("account.switch", .failed("no_confirmation"))
                showToast("无法切换组网账户")
                return
            }
            log.record("account.switch", .ok)
            log.resetDevicePolls()
            home.clear(.checking)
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
            log.record("account.add", .failed("no_confirmation"))
            showToast("无法添加组网账户")
            return
        }
        log.record("account.add", pending ? .pending : .ok)
        log.resetDevicePolls()
        home.clear(.checking)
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
            let start = ContinuousClock.now
            let result = await AuroraUpdateChecker.checkForUpdate()
            let elapsed = start.duration(to: .now).components
            log.updateCheck(result.message, source: result.source,
                            elapsedMs: elapsed.seconds * 1000 + elapsed.attoseconds / 1_000_000_000_000_000)
            checkingUpdate = false
            showToast(result.message)
        }
    }

    // A failed resize discards its inventory. Wait for a fresh list before rebuilding display commands.
    private func drainQuality() {
        while let session = activeSession, session.displayEpoch == streamEpoch,
              session.canRunAdaptiveBitrate, session.choices != .init() {
            var queue = session.choices
            guard let change = queue.takeNext(settled: session.displayInventory?.settled == true) else { return }
            activeSession?.choices = queue
            switch change {
            case .bitrate(let value): updateHostBitrateKbps(value)
            case .adaptive(let value): setAdaptiveBitrate(value, from: session)
            case .resolution(let value): updateHostVideo(resolutionMode: value, from: session)
            case .fps(let value): updateHostVideo(fps: value, from: session)
            case .video(let intent): applyVideo(intent, to: session)
            case .chroma(let value): updateHostVideo(yuv444Enabled: value == .c444, from: session)
            }
        }
    }

    private var localFormats: UInt32 {
        (chromaSupport ?? ChromaSupport()).formats(hardwareHEVC: AuroraAppleStreamEngine.detectHardwareCodecs().hevc)
    }

    private func applyVideo(_ intent: VideoIntent, to session: ActiveStreamSession) {
        guard let plan = session.videoPlan(intent, mode: profile(for: session.device).resolutionMode) else { return }
        monitorDisplays(.configure(plan))
    }

    public func updateHostVideo(
        resolutionMode: HostResolutionMode? = nil,
        fps: Int? = nil,
        hdrEnabled: Bool? = nil,
        yuv444Enabled: Bool? = nil,
        from source: ActiveStreamSession? = nil
    ) {
        guard let sess = activeSession, sess.displayEpoch == streamEpoch,
              (source ?? sess).displayEpoch == streamEpoch, !sess.watchOnly,
              sess.qualityPreview.canRunAdaptiveBitrate else { return }
        let queued = !sess.canRunAdaptiveBitrate
        if let resolutionMode {
            guard let plan = sess.qualityPreview.resizePlan(resolutionMode) else { return }
            if queued { activeSession?.choices.resolution = resolutionMode; return }
            guard sess.acceptsDisplayAction(from: source ?? sess) else { return }
            if plan.requiresWrite { monitorDisplays(.configure(plan)) }
            else { saveResolution(resolutionMode, for: sess.device) }
        } else if let fps {
            if queued {
                if sess.offersFps(fps) { activeSession?.choices.fps = fps }
                return
            }
            guard sess.acceptsDisplayAction(from: source ?? sess), let command = sess.cadenceCommand(fps) else { return }
            monitorDisplays(command)
        } else if hdrEnabled != nil || yuv444Enabled != nil {
            let chroma: VideoChroma? = yuv444Enabled.map { $0 ? .c444 : .c420 }
            let intent = sess.videoIntent(hdr: hdrEnabled, chroma: chroma)
            let mode = profile(for: sess.device).resolutionMode
            guard sess.qualityPreview.videoPlan(intent, mode: mode) != nil ||
                    (queued && (sess.pendingChroma != nil || sess.choices.video != nil)) else { return }
            applyInitialVideoIntent = false
            if queued {
                activeSession?.choices.video = intent
            } else if sess.acceptsDisplayAction(from: source ?? sess) {
                applyVideo(intent, to: sess)
            }
        }
    }

    private func saveResolution(_ mode: HostResolutionMode, for device: AuroraDevice) {
        var profile = profile(for: device)
        guard profile.resolutionMode != mode else { return }
        profile.resolutionMode = mode
        saveHostProfile(profile)
    }

    func setAdaptiveBitrate(_ enabled: Bool, from source: ActiveStreamSession) {
        let epoch = streamEpoch
        let account = companionEpoch
        guard let session = activeSession, session.displayEpoch == epoch, source.displayEpoch == epoch,
              session.qualityPreview.canRunAdaptiveBitrate, !source.watchOnly else { return }
        guard session.canRunAdaptiveBitrate else {
            activeSession?.choices.adaptive = enabled
            return
        }
        var saved = profile(for: session.device)
        guard saved.adaptiveBitrate != enabled else { return }
        if enabled {
            saved.adaptiveBitrate = true
            log.record("bitrate.adaptive.enable", .ok)
            saveHostProfile(saved)
            aurora_ml_adaptive_reset()
            restartAdaptiveBitrate()
            return
        }

        activeSession?.restoringBitrate = true
        let previous = adaptiveTask
        previous?.cancel()
        adaptiveTask = nil
        bitrateTask = Task { [weak self] in
            await previous?.value
            guard !Task.isCancelled, let self, self.streamEpoch == epoch, self.companionEpoch == account,
                  self.activeSession?.displayEpoch == epoch else { return }
            let restored = await AuroraProtocolService.restoreCeiling(session.bitrateKbps) { query in
                await AuroraProtocolService.bitrateRequest(for: session.controlDevice, query: query)
            }
            guard !Task.isCancelled, self.streamEpoch == epoch, self.companionEpoch == account,
                  self.activeSession?.displayEpoch == epoch else { return }
            defer { self.drainQuality() }
            self.activeSession?.restoringBitrate = false
            self.log.record("bitrate.adaptive.disable", restored ? .ok : .failed("ceiling_unconfirmed"))
            if restored {
                var current = self.profile(for: session.device)
                current.adaptiveBitrate = false
                self.saveHostProfile(current)
            } else {
                self.showToast("远端未能恢复手动码率，自适应码率仍开启")
                self.restartAdaptiveBitrate()
            }
        }
    }

    private func restartAdaptiveBitrate() {
        let previous = adaptiveTask
        previous?.cancel()
        adaptiveTask = nil
        let epoch = streamEpoch
        let account = companionEpoch
        guard let session = activeSession, session.displayEpoch == epoch, !session.watchOnly,
              !session.restoringBitrate, profile(for: session.device).adaptiveBitrate else { return }
        // Capture the endpoint selected by the authenticated launch, never a refreshed device list.
        let device = session.controlDevice
        adaptiveTask = Task { [weak self] in
            await previous?.value
            var status: Data?
            while !Task.isCancelled {
                do { try await Task.sleep(for: .seconds(1)) } catch { return }
                guard !Task.isCancelled, self?.streamEpoch == epoch, self?.companionEpoch == account,
                      let current = self?.activeSession, current.displayEpoch == epoch,
                      !current.watchOnly else { return }
                guard current.canRunAdaptiveBitrate else {
                    status = nil
                    continue
                }
                let target = AuroraProtocolService.adaptiveTarget(status: status, ceiling: current.bitrateKbps)
                status = await AuroraProtocolService.adaptiveTick(status: status, target: target) { [weak self] query in
                    // Recheck after every suspension, including delayed reconciliation polls.
                    guard !Task.isCancelled, await self?.adaptiveRequestAllowed(epoch, account: account) == true,
                          !Task.isCancelled else { return nil }
                    let reply = await AuroraProtocolService.bitrateRequest(for: device, query: query)
                    if !Task.isCancelled {
                        AuroraMobileLog.shared.poll(.adaptive, reply == nil ? .failed("no_reply") : .ok,
                                                    .init("stage", query == "action=status" ? "read" : "write"))
                    }
                    return reply
                }
            }
        }
    }

    private func adaptiveRequestAllowed(_ epoch: UUID, account: UUID) -> Bool {
        guard streamEpoch == epoch, companionEpoch == account, let current = activeSession,
              current.displayEpoch == epoch, current.canRunAdaptiveBitrate else { return false }
        return profile(for: current.device).adaptiveBitrate
    }

    public func updateHostBitrateKbps(_ kbps: Int) {
        guard let sess = activeSession, sess.displayEpoch == streamEpoch, sess.qualityPreview.canAdjustBitrate else { return }
        guard sess.canRunAdaptiveBitrate else {
            activeSession?.choices.bitrate = kbps
            return
        }
        let target = Int(aurora_rate_preview(Int32(sess.bitrateKbps), Int32(sess.pendingBitrateKbps ?? 0),
                                             Int32(clamping: kbps)))
        guard target > 0 else { return }
        let epoch = streamEpoch
        bitrateTask?.cancel()
        let previous = adaptiveTask
        activeSession?.pendingBitrateKbps = target
        restartAdaptiveBitrate()
        aurora_ml_adaptive_reset()
        bitrateTask = Task {
            await previous?.value
            do { try await Task.sleep(for: .milliseconds(Int(AURORA_RATE_DEBOUNCE_MS))) } catch { return }
            let reply = await AuroraProtocolService.updateBitrate(for: sess.controlDevice, target: target)
            guard !Task.isCancelled, streamEpoch == epoch else { return }
            let applied = Int(aurora_rate_finish(Int32(activeSession?.pendingBitrateKbps ?? 0),
                                                 Int32(target), Int32(reply ?? 0)))
            guard applied >= 0 else { return }
            defer { drainQuality() }
            if activeSession?.choices.bitrate == target { activeSession?.choices.bitrate = nil }
            activeSession?.pendingBitrateKbps = nil
            guard applied > 0 else {
                log.record("bitrate.set", .failed("no_confirmation"), .init("target_kbps", target))
                showToast("码率调整失败，已恢复原设置")
                return
            }
            var hp = profile(for: sess.device)
            hp.bitrateKbps = applied
            log.record("bitrate.set", .ok, .init("kbps", applied))
            saveHostProfile(hp)
            activeSession?.bitrateKbps = applied
        }
    }

    public func updateHostInputMode(_ mode: TouchInputMode) {
        guard let sess = activeSession, !sess.watchOnly, sess.effectiveInputMode(mode) == mode else { return }
        onVkWheelVector(dx: 0, dy: 0)
        var hp = profile(for: sess.device)
        hp.inputMode = mode
        saveHostProfile(hp)
        bridge.resetTouchpad()
        showToast("已切换为「\(mode.shortLabel)」")
    }

    public func updateHostPhoneAudio(_ enabled: Bool) {
        guard var sess = activeSession else { return }
        var hp = profile(for: sess.device)
        hp.playAudioOnPhone = enabled
        saveHostProfile(hp)
        sess.audioMuted = !enabled
        streamEngine.setAudioMuted(!enabled)
        activeSession = sess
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
        if connected {
            log.record("stream.connected", .ok, .route(host))
        } else if streamEngine.transportLost(epoch), routeMonitor != nil {
            log.record("stream.recovery", .started, .route(host))
        }
        if connected, let session = activeSession, !session.watchOnly,
           let pin = session.device.certSha256Hex, session.controlHost == host {
            keyboardOwner = (epoch, accountEpoch, host, pin)
        } else {
            resetDesktopKeyboard()
        }
        activeSession?.nativeTouchNegotiated = connected && streamEngine.connected(to: epoch) &&
            aurora_ml_supports_native_touch()
        activeSession?.playbackActive = connected
        if !connected {
            sessionSafety?.revoke()
            activeSession?.clearSettingChoices()
        }
        if !connected && (!streamEngine.transportLost(epoch) || routeMonitor == nil) {
            failStream(epoch, "串流连接已断开", stage: "playback", reason: "connection_lost")
            return
        }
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
              let session = activeSession, session.displayEpoch == target.epoch, session.playbackActive, !session.watchOnly,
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
        guard syncClipboard, let target = clipboardSession, canSyncClipboard, activeSheet == nil,
              !unlockBusy, streamLockState?.locked != true,
              clipboardFocus?.clipboardEpoch == target.epoch, clipboardFocus?.hasStreamFocus == true else {
            clipboard?.stop()
            clipboard = nil
            return
        }
        guard clipboard == nil else { return }
        clipboard = StreamClipboardSession(board: PhonePasteboard(), current: { [weak self] in
            guard let self else { return false }
            return self.clipboardSession == target && self.syncClipboard &&
                self.activeSheet == nil && !self.unlockBusy && self.streamLockState?.locked != true &&
                self.clipboardFocus?.clipboardEpoch == target.epoch &&
                self.clipboardFocus?.hasStreamFocus == true && self.canSyncClipboard
        })
        clipboard?.start(target)
        #endif
    }

    func canRequestPower(_ target: AuroraDevice) -> Bool {
        guard let device = companionDevice, device.id == target.id,
              device.certSha256Hex == target.certSha256Hex, device.supportsPower else { return false }
        guard let session = activeSession else { return true }
        return !session.watchOnly && session.playbackActive && session.displayEpoch == streamEpoch
    }

    public func confirmPower() {
        guard let action = pendingPowerAction else { return }
        closeSheet()
        pendingPowerAction = nil
        guard let device = companionDevice, canRequestPower(device), let pin = device.certSha256Hex else {
            log.record("power.request", .failed("unavailable"), .power(action))
            showToast("此设备未授权电源控制")
            return
        }
        let epoch = companionEpoch
        let playback = activeSession?.displayEpoch
        let routes = MobileMediaRoute.powerRoutes(active: activeSession?.controlHost,
                                                   lan: device.lanAddress, tailnet: device.tailscaleAddress)
        Task {
            @MainActor func current() -> Bool {
                self.companionEpoch == epoch && self.activeSession?.displayEpoch == playback &&
                    self.canRequestPower(device)
            }
            // Only probe alternate paths before dispatch. A lost reply must never replay a command.
            var selected: String?
            for address in routes {
                guard current() else { return }
                if routes.count == 1 { selected = address; break }
                if let caps = await agentClient.queryCapabilities(host: address, certSha256Hex: pin),
                   caps.declaration.power {
                    selected = address
                    break
                }
            }
            guard current() else { return }
            guard let host = selected else {
                log.record("power.request", .failed("no_route"), .power(action))
                showToast("暂时无法连接被控端的电源服务")
                return
            }
            let accepted = await agentClient.sendPowerAction(host: host, action: action.wireAction, certSha256Hex: pin)
            log.record("power.request", accepted ? .ok : .failed("no_confirmation"), .power(action), .route(host))
            guard epoch == companionEpoch, activeSession?.displayEpoch == playback else { return }
            showToast(accepted ? "「\(device.name)」已接受\(action.rawValue)请求" : "电脑未响应\(action.rawValue)请求")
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
                    let started = MobileMediaRoute.uptimeMs
                    let renewed = try await target.renew(client: client)
                    guard current() else { return }
                    self?.log.poll(.grant, .ok, .init("elapsed_ms", MobileMediaRoute.uptimeMs - started))
                    self?.lastGrant = (target, MobileMediaRoute.uptimeMs)
                    self?.activeSession?.device.publicIPv6 = renewed.publicIPv6
                    delay = Int(aurora_grant_delay_ms(true, 0))
                } catch {
                    guard current() else { return }
                    self?.log.grantFailure(error)
                    guard let retry = AuroraTailnetGrant.Renewal.retryDelay(error) else {
                        self?.lastGrant = nil
                        self?.activeSession?.device.publicIPv6 = nil
                        self?.clearClipboardSession()
                        return
                    }
                    self?.log.record("grant.retry", .pending, .init("retryInMs", retry))
                    delay = retry
                }
            }
        }
    }

    // MARK: - Stream Session Lifecycle

    public func enterStream(device requested: AuroraDevice, watchOnly: Bool = false, app: SunshineAppEntry? = nil) {
        // Resolve the tap against the current roster instead of trusting a
        // SwiftUI card captured before a profile switch or a refresh.
        guard signedIn, confirmedHomeAccount != nil, switchingAccountId == nil,
              let device = devices.first(where: { $0.id == requested.id && $0.hostUuid == requested.hostUuid &&
                  $0.certSha256Hex == requested.certSha256Hex }),
              home.phase == .ready || home.liveLANKeys[device.id] != nil else {
            showToast("设备状态已变化，请重新选择")
            return
        }
        let tapTime = MobileMediaRoute.uptimeMs
        let earlyLAN = home.liveLANKeys[device.id] != nil && device.lanAddress != nil
        let candidates = MobileMediaRoute.startupCandidates(lan: device.lanAddress, tailnet: device.tailscaleAddress)
        guard device.online, device.canStream,
              let host = candidates.first,
              let cert = device.certSha256Hex, let pin = AuroraHostPin(cert) else {
            log.record("stream.connect", .failed(device.online ? "no_paired_route" : "offline"),
                       .init("stage", "preflight"))
            showToast(device.online ? "当前没有可用的已配对串流路径" : "电脑当前不在线")
            return
        }
        bridge.resetTouchpad()
        onVkWheelVector(dx: 0, dy: 0)
        selectedDeviceId = device.id
        log.record("stream.connect", .started, .init("candidates", candidates.count),
                   .init("mode", watchOnly ? "watch" : "control"),
                   .init("early_lan", earlyLAN ? 1 : 0))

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
        clearWallpaperFeedback()
        savedWallpaper = ScreensaverPreferences(host: hp.hostKey).selection
        draftWallpaper = savedWallpaper
        savingWallpaper = false
        let targetApp = app.flatMap { $0.id > 0 ? $0 : nil } ?? AuroraDevice.defaultApps[0]
        let account = activeAccount?.id
        let accountEpoch = companionEpoch
        let freshConnection = activeSession == nil
        let previous = activeSession != nil && safetyAccountEpoch == accountEpoch ? safetyBinding : nil
        let initialBinding = watchOnly ? nil : SessionSafetyBinding(
            account: account, device: device.hostUuid, app: targetApp.id,
            host: host, fingerprint: cert,
            continuing: previous
        )
        // Rebuilding a transport for the same app must not request the host's end-of-session actions.
        let continuingSafety = initialBinding != nil && initialBinding?.id == previous?.id
        if !continuingSafety { unlockController.resetSession() }
        let continuingAppID = continuingSafety ? safetyAppID ?? targetApp.id : nil
        sessionSafety?.revoke()
        if activeSession != nil { streamEngine.stopSession() }
        mediaRoute?.close()
        mediaRoute = nil
        sessionSafety = nil
        // Only an accepted launch may supply a route for finish. Keep the old one during handoff.
        if !continuingSafety {
            safetyBinding = nil
            safetyAppID = nil
            safetyAccountEpoch = nil
        }
        let primaryDisp = device.displays.first ?? RemoteDisplay(id: "primary", name: "主显示器")
        let dims = hp.resolutionMode.resolveDimensions(hostWidth: primaryDisp.width, hostHeight: primaryDisp.height)
        streamEngine.setAudioMuted(!hp.playAudioOnPhone)
        let previousCoverTask = coverTask
        activeSession = ActiveStreamSession(
            device: device,
            activeApp: targetApp,
            watchOnly: watchOnly,
            resolutionLabel: "\(dims.width)×\(dims.height)",
            codecLabel: "—",
            chromaLabel: "4:2:0",
            hdrActive: false,
            fps: hp.fps,
            bitrateKbps: hp.bitrateKbps,
            rttMs: 0
        )
        #if os(iOS)
        if freshConnection { activeSession?.connectionPhase = .route }
        #endif
        activeSession?.audioMuted = !hp.playAudioOnPhone
        if initialBinding != nil { activeSession?.safety.phase = .checking }
        activeSheet = nil
        currentView = .stream

        startupTask = Task {
            defer { if streamEpoch == epoch { startupTask = nil } }
            await streamEngine.waitForSessionStop()
            @MainActor func current() -> Bool {
                !Task.isCancelled && epoch == streamEpoch && companionEpoch == accountEpoch && activeAccount?.id == account
            }
            guard current() else { return }
            guard let client = await Task.detached(priority: .userInitiated, operation: {
                try? AuroraClientIdentity.loadOrCreate()
            }).value else {
                failStream(epoch, "无法读取本机配对凭据", stage: "probe", reason: "not_verified")
                return
            }
            guard current() else { return }
            // Give a freshly verified LAN route its existing probe budget.
            // A negative result immediately releases the normal mesh fallback.
            let stagger = Duration.milliseconds(earlyLAN ? Int(AURORA_ROUTE_PROBE_MS) : 200)
            let selection = await AuroraProtocolService.selectStartup(candidates, stagger: stagger) { address, timeout in
                guard let connection = await AuroraProtocolService.startupConnection(
                    host: address, pin: pin, client: client) else { return (.unavailable, nil) }
                guard !Task.isCancelled, await MainActor.run(body: {
                    guard current() else { return false }
                    self.activeSession?.advanceConnection(to: .verify)
                    return true
                }) else { return (.unavailable, nil) }
                let probe = await AuroraProtocolService.startupProbe(connection, uuid: device.hostUuid, timeout: timeout)
                if case .paired = probe { return (probe, connection) }
                if case .unavailable = probe, !Task.isCancelled {
                    AuroraMobileLog.shared.record("route.probe", .failed("not_verified"), .route(address))
                }
                return (probe, nil)
            }
            guard current() else { return }
            let startup: AuroraProtocolService.StartupConnection
            let info: AuroraProtocolService.ServerInfo
            switch selection.probe {
            case .paired(let paired):
                guard let connection = selection.connection else {
                    failStream(epoch, "串流通道暂不可用", stage: "probe", reason: "not_verified")
                    return
                }
                startup = connection
                info = paired
            case .unauthorized:
                // The host closes rejected TLS connections. Reuse the new grant
                // confirmation connection for launch, never the rejected one.
                guard let target = renewalTarget(device),
                      let connection = await AuroraProtocolService.startupConnection(
                        host: target.address, pin: pin, client: client), current(),
                      let renewed = try? await target.renew(client: client.certificateDER, startup: connection) else {
                    if current() { failStream(epoch, "无法确认被控端授权", stage: "probe", reason: "not_verified") }
                    return
                }
                guard current() else { return }
                lastGrant = (target, MobileMediaRoute.uptimeMs)
                activeSession?.device.publicIPv6 = renewed.publicIPv6
                startup = connection
                info = renewed.info
            case .mismatch:
                failStream(epoch, "被控端证书或设备身份不匹配", stage: "probe", reason: "trust_mismatch")
                return
            case .unavailable:
                failStream(epoch, "无法确认被控端身份或配对状态", stage: "probe", reason: "not_verified")
                return
            }
            let host = startup.host
            if let target = coverTargets.first(where: {
                $0.id == device.id && $0.binding.hostUUID == device.hostUuid && $0.binding.pin == cert
            }), previews[target.key] == nil {
                firstCoverTask = Task(priority: .utility) { [weak self, coverCache] in
                    // Let any cancelled discovery fetch release its per-device slot.
                    await previousCoverTask?.value
                    guard !Task.isCancelled, self?.streamEpoch == epoch,
                          self?.companionEpoch == accountEpoch, self?.activeAccount?.id == account,
                          let preview = await coverCache.firstAfterAuthorization(target),
                          !Task.isCancelled, self?.streamEpoch == epoch,
                          self?.companionEpoch == accountEpoch, self?.activeAccount?.id == account,
                          self?.coverTargets.contains(where: { $0.key == target.key }) == true else { return }
                    self?.previews[target.key] = preview
                    self?.missingCovers.remove(target.key)
                }
            }
            log.record("route.selected", .ok, .route(host), .init("rtt_ms", info.rttMs),
                       .init("elapsed_ms", MobileMediaRoute.uptimeMs - tapTime))
            let launchAppID = info.launchAppID(requested: app.flatMap { $0.id > 0 ? $0.id : nil },
                                                continuing: continuingAppID)
            let action = AuroraProtocolService.StreamAction.resolve(currentGame: info.currentGame, appID: launchAppID)
            guard action != .busy else {
                failStream(epoch, "被控端正在串流其他应用", stage: "probe", reason: "host_busy")
                return
            }
            activeSession?.advanceConnection(to: .launch)
            // Bind controls to the verified media endpoint for this session only.
            activeSession?.controlHost = host
            let binding = initialBinding.flatMap {
                SessionSafetyBinding(account: account, device: device.hostUuid, app: targetApp.id,
                                     host: host, fingerprint: cert, continuing: $0)
            }
            let video = AuroraVideoCodec.automatic(server: info.codecSupport, local: localFormats, intent: hp.videoIntent)
            activeSession?.device.serverCodecModeSupport = info.codecSupport
            guard video.formats != 0 else {
                failStream(epoch, "当前设备与被控端没有共同的视频格式", stage: "probe", reason: "no_video_format")
                return
            }
            activeSession?.localFormats = localFormats
            activeSession?.rttMs = info.rttMs
            guard let route = await MobileMediaRoute.open(host) else {
                failStream(epoch, "串流通道暂不可用", stage: "open", reason: "route_unavailable")
                return
            }
            guard epoch == streamEpoch, companionEpoch == accountEpoch else {
                route.close()
                return
            }
            defer { if streamEpoch != epoch || mediaRoute == nil { route.close() } }
            let launchStart = MobileMediaRoute.uptimeMs
            log.record("stream.launch", .started, .init("action", action == .resume ? "resume" : "launch"),
                       .init("elapsed_ms", launchStart - tapTime))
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
                resume: action == .resume,
                safetySessionID: binding?.id, rtspBatchAdvertised: info.rtspBatch, startup: startup
            ) {
                guard epoch == streamEpoch, companionEpoch == accountEpoch, activeAccount?.id == account else { return }
                guard launch.safetySessionID == binding?.id else {
                    failStream(epoch, "会话已变化，请重新连接", stage: "launch", reason: "session_mismatch")
                    return
                }
                // Watch-only sessions have no safety binding. Keep their resolved
                // ID in the entry passed back on a settings-triggered restart.
                if binding == nil && launch.resolvedAppID != targetApp.id {
                    activeSession?.activeApp = SunshineAppEntry(id: launch.resolvedAppID, title: targetApp.title,
                        subtitle: targetApp.subtitle, isDesktop: targetApp.isDesktop, hdrSupported: targetApp.hdrSupported)
                }
                activeSession?.advanceConnection(to: .receive)
                mediaRoute = route
                log.record("stream.launch", .ok, .route(host), .init("elapsed_ms", MobileMediaRoute.uptimeMs - launchStart))
                installPlayback(launch, info: info, host: host, route: route, video: video, tapTime: tapTime)
                activateControls(binding, appID: launch.resolvedAppID)
                if let binding {
                    monitorRoutes(binding, appID: launch.resolvedAppID, first: true)
                }
            } else if epoch == streamEpoch, companionEpoch == accountEpoch {
                failStream(epoch, "电脑未响应串流请求", stage: "launch", reason: "no_confirmation")
            }
        }
    }

    private func installPlayback(_ launch: AuroraProtocolService.StreamLaunchSnapshot,
                                 info: AuroraProtocolService.ServerInfo, host: String,
                                 route: MobileMediaRoute, video: aurora_video_plan_t, tapTime: Int64? = nil) {
        guard let session = activeSession else { route.close(); return }
        let epoch = streamEpoch
        let accountEpoch = companionEpoch
        activeSession?.nativeTouchNegotiated = false
        activeSession?.playbackActive = false
        activeSession?.controlHost = host
        activeSession?.receiveStats = nil
        let attempt = UUID()
        playbackAttempt = attempt
        attemptedAV1Recovery = false
        failedAV1 = nil
        activeSession?.mediaPathLabel = route.initialPathLabel
        // Pass the validated URL through unchanged. Only its exact suffix confirms batching.
        log.record("stream.playback", .started, .route(host), .init("batchAdvertised", info.rtspBatch ? 1 : 0),
                   .init("batchConfirmed", launch.sessionUrl0.hasSuffix("?auroraBatch=1") ? 1 : 0),
                   .init("width", session.frameWidth),
                   .init("height", session.frameHeight), .init("fps", session.fps), .init("kbps", session.bitrateKbps))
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
            av1Failure: { [weak self] wire in
                guard let self, self.streamEpoch == epoch, self.companionEpoch == accountEpoch,
                      self.playbackAttempt == attempt, self.activeSession?.controlHost == host else { return }
                guard self.activeSession?.watchOnly == false else {
                    self.showToast("AV1 解码失败，观看模式无法调整远端格式")
                    return
                }
                if let change = self.formatOperation, change.format == wire, change.rollback != nil {
                    self.restoreVideo(change)
                    return
                }
                guard !self.attemptedAV1Recovery else { return }
                self.failedAV1 = wire
                self.applyInitialVideoIntent = false
                if !self.tryAV1Fallback() { self.displayPause?.cancel() }
            },
            firstPresentation: { [weak self] in
                guard let self, self.streamEpoch == epoch, self.companionEpoch == accountEpoch,
                      self.playbackAttempt == attempt else { return }
                if let tapTime {
                    self.log.record("stream.first_frame", .ok, .route(host),
                                    .init("elapsed_ms", MobileMediaRoute.uptimeMs - tapTime))
                }
                self.failedAV1 = nil
                if let actual = self.streamEngine.presentedFormat {
                    self.activeSession?.confirmVideoFormat(actual, hdrSignal: self.streamEngine.presentedHDR)
                }
                self.activeSession?.advanceConnection(to: nil)
            },
            connectionChanged: { [weak self] connected in
                guard let self, self.playbackAttempt == attempt, self.activeSession?.displayEpoch == epoch,
                      self.activeSession?.controlHost == host else { return }
                self.playbackConnected(connected, epoch: epoch, accountEpoch: accountEpoch, host: host)
            }
        )
        activeSession?.device.serverCodecModeSupport = info.codecSupport
        activeSession?.device.supportsPrivacy = info.privacy
        activeSession?.privacyDisplayOff = info.privacyDisplayOff
    }

    private func activateControls(_ binding: SessionSafetyBinding?, appID: Int,
                                  restoring mode: PrivacyProtectionMode = .off) {
        activeSession?.displayEpoch = streamEpoch
        applyInitialVideoIntent = true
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
        let lanHint: PlaybackRoutes.Hint = { [log] in
            guard let peer else { return nil }
            let status = await Task.detached(priority: .utility) {
                AuroraNativeBridge.shared.tailnetResult("account-status", id: 87, as: AccountStatus.self)
            }.value
            guard stillCurrent() else { return nil }
            guard status?.state == .connected, status?.activeId == profile.id else {
                log.poll(.lanHint, .failed(status == nil ? "no_status" : "account_not_current"))
                return nil
            }
            let hint = status?.peers?.first { $0.id == peer && $0.ipv4 == mesh && $0.online }?.lanCandidate
            log.poll(.lanHint, .ok, .init("available", hint == nil ? 0 : 1))
            return hint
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
                if let winner {
                    self.log.record("route.alternate", prepared == nil ? .failed("open_failed") : .ok,
                                    .route(winner.address))
                } else {
                    self.log.record("route.alternate", .failed("no_winner"))
                }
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
        activeSession?.connectionPhase = nil
        cancelDisplayMonitoring()
        adaptiveTask?.cancel()
        bitrateTask?.cancel()
        privacyTask?.cancel()
        aurora_privacy_revoke(&privacy)
        sessionSafety?.revoke()
        sessionSafety = nil
        activeSession?.nativeTouchNegotiated = false
        activeSession?.playbackActive = false
        activeSession?.displayEpoch = nil
        activeSession?.clearSettingChoices()
        activeSession?.pendingFps = nil
        activeSession?.pendingBitrateKbps = nil
        activeSession?.restoringBitrate = false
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
                log.record("route.handoff", .started, .route(address),
                           .init("target", address == previous.host ? "original" : "alternate"))
                let deadline = ContinuousClock.now.advanced(by: .seconds(10))
                guard let info = await AuroraProtocolService.probeServerInfo(host: address,
                    certSha256Hex: previous.scope.fingerprint, expectedUUID: previous.scope.device),
                    info.currentGame == appID, current(), ContinuousClock.now < deadline,
                    let binding = previous.moving(to: address) else {
                    if current() { log.record("route.handoff", .failed("not_verified"), .init("stage", "probe")) }
                    continue
                }
                let video = AuroraVideoCodec.automatic(server: info.codecSupport, local: localFormats,
                                                       intent: hp.videoIntent)
                guard video.formats != 0, let launch = await AuroraProtocolService.launchOrResumeApp(
                    host: address, certSha256Hex: previous.scope.fingerprint, appId: appID,
                    width: session.frameWidth, height: session.frameHeight, fps: session.fps,
                    hdrEnabled: video.hdr, yuv444Enabled: video.yuv444,
                    muteHostSpeakers: hp.muteHostSpeakers, resume: true, safetySessionID: previous.id,
                    timeoutSeconds: 4, rtspBatchAdvertised: info.rtspBatch),
                    current(), ContinuousClock.now < deadline, launch.safetySessionID == previous.id,
                    launch.resolvedAppID == appID else {
                    if current() { log.record("route.handoff", .failed("no_confirmation"), .init("stage", "resume")) }
                    continue
                }
                safetyBinding = binding
                installPlayback(launch, info: info, host: address, route: route, video: video)
                while current() && (streamEngine.starting(epoch) || streamEngine.connected(to: epoch)) {
                    if ContinuousClock.now >= deadline { break }
                    if streamEngine.connected(to: epoch), streamEngine.hasVideo {
                        log.record("route.handoff", .ok, .route(address))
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
                log.record("route.handoff", .failed(ContinuousClock.now >= deadline ? "timeout" : "disconnected"),
                           .init("stage", "first_frame"))
                mediaRoute = nil
                streamEngine.stopSession()
            }
            await streamEngine.waitForSessionStop()
            if current() { failStream(epoch, "未能恢复原来的远控会话", stage: "handoff", reason: "routes_exhausted") }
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
            log.pathPoll(value, elapsed: MobileMediaRoute.uptimeMs - requested)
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
            if let sample {
                log.poll(.metrics, sample.poor ? .failed("poor_network") : .ok,
                         .init("rttMs", sample.rttMs ?? -1), .init("fps100", sample.fpsHundredths),
                         .init("kbps", sample.receivedKbps), .init("loss100", sample.lossHundredths ?? -1),
                         .init("decodeUs", sample.decodeUs ?? -1))
            } else if activeSession?.receiveStats != nil {
                log.poll(.metrics, .failed("stale"))
            }
            // Expire stale evidence even while the next Go request is still in flight.
            if mediaRoute?.lease != nil { updateMediaPath() }
            if activeSession?.receiveStats != sample { activeSession?.receiveStats = sample }
            do { try await Task.sleep(for: .seconds(1)) } catch { return }
        }
    }

    private func failStream(_ epoch: UUID, _ message: String, stage: StaticString, reason: StaticString) {
        guard streamEpoch == epoch, activeSession != nil else { return }
        log.record("stream.failure", .failed(reason), .init("stage", stage))
        closeStream(finish: false)
        showToast(message)
    }

    func cancelStreamStartup() {
        guard activeSession?.connectionPhase != nil else { return }
        closeStream(finish: false)
    }

    public func disconnectStream() { closeStream(finish: true) }

    private func closeStream(finish: Bool) {
        if activeSession != nil { log.record("stream.disconnect", .started, .init("cause", finish ? "stop" : "error")) }
        cancelDisplayMonitoring()
        topology = DisplayInventory.Topology()
        let accountEpoch = companionEpoch
        let ending = finish && safetyAccountEpoch == accountEpoch ? safetyBinding : nil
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
        if activeSession != nil { log.record("stream.detach", .ok) }
        activeSession = nil
        closeSheet()
        currentView = .devices
        // Sunshine also accepts finish after detach during the 45 s handoff grace period.
        if let ending, ending.scope.account == activeAccount?.id {
            Task {
                guard companionEpoch == accountEpoch, activeAccount?.id == ending.scope.account else { return }
                let reply = await ending.request(.finish)
                log.safetyReply(.finish, reply)
                guard epoch == streamEpoch, companionEpoch == accountEpoch, acknowledged else { return }
                if case .ok = reply { return }
                showToast("连接已断开，电脑可能稍后恢复声音或锁屏")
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
            send: { [log] action in
                let reply = await binding.request(action)
                if !Task.isCancelled { log.safetyReply(action, reply) }
                return reply
            }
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

    @discardableResult
    private func tryAV1Fallback() -> Bool {
        guard let failedAV1, let session = activeSession, session.displayEpoch == streamEpoch,
              session.canRunAdaptiveBitrate, session.canEditDisplays, !session.watchOnly,
              let inventory = session.displayInventory, inventory.settled else { return false }
        guard let plan = inventory.av1Fallback(failed: failedAV1, mode: profile(for: session.device).resolutionMode,
                                                local: localFormats) else {
            self.failedAV1 = nil
            showToast("AV1 解码失败，未找到可切换的视频格式")
            return false
        }
        monitorDisplays(.configure(plan))
        guard formatOperation == plan else { return false }
        attemptedAV1Recovery = true
        self.failedAV1 = nil
        showToast("AV1 解码失败，正在切换视频格式")
        return true
    }

    private func cancelDisplayMonitoring() {
        formatOperation = nil
        resizeTimeout?.cancel()
        resizeTimeout = nil
        displayTask?.cancel()
        displayPause?.cancel()
        if activeSession?.pendingResolution != nil {
            streamEngine.finishResize(applied: false)
            activeSession?.pendingResolution = nil
            activeSession?.pendingChroma = nil
            activeSession?.pendingVideo = nil
        }
    }

    // A target IDR can beat the control reply. Re-authorize the old VF on the
    // same pinned endpoint and wait for its own generation, never replay the
    // failed request or replace the transport. A rollback cannot recurse.
    private func restoreVideo(_ failed: DisplayInventory.Resize) {
        cancelDisplayMonitoring()
        activeSession?.switchingDisplay = false
        applyInitialVideoIntent = false
        if let old = failed.rollback, let session = activeSession,
           session.displayEpoch == streamEpoch, session.canSwitchDisplay, session.playbackActive,
           session.displayInventory?.active?.id == old.id, !session.watchOnly {
            showToast("视频格式切换失败，正在恢复原画质")
            monitorDisplays(.configure(old))
            return
        }
        activeSession?.displayInventory = nil
        monitorDisplays()
        restartAdaptiveBitrate()
        showToast("未能确认视频格式，正在核对远端状态")
    }

    private func monitorDisplays(_ initial: DisplayInventory.Command = .list, removeAfterSwitch: UInt32? = nil) {
        guard let session = activeSession, let host = session.controlHost,
              let cert = session.device.certSha256Hex, session.displayEpoch == streamEpoch,
              session.pendingResolution == nil, initial == .list || session.canSwitchDisplay else { return }
        if case .configure(let plan) = initial {
            // A stale inventory must never choose the decoder used for rollback.
            guard plan.format == 0 || plan.restoring || failedAV1 == plan.previousFormat ||
                    streamEngine.presentedFormat == plan.previousFormat else {
                log.record("display.change", .failed("stale_format"), .display(initial))
                displayPause?.cancel()
                return
            }
            guard streamEngine.prepareResize(width: plan.width, height: plan.height, fps: plan.fps, chroma: plan.chroma, format: plan.format) else {
                log.record("display.change", .failed("prepare_failed"), .display(initial))
                if plan.restoring {
                    restoreVideo(plan)
                } else {
                    showToast(plan.chroma == nil ? "当前串流无法调整分辨率" : "当前串流无法调整视频格式")
                }
                return
            }
            bridge.resetTouchpad()
            formatOperation = plan
            activeSession?.pendingVideo = plan.intent
            activeSession?.pendingResolution = plan.mode
            activeSession?.pendingChroma = plan.chroma
        }
        displayTask?.cancel()
        displayPause?.cancel()
        let epoch = streamEpoch
        let operation = DisplayInventory.Flow(initial, retiring: removeAfterSwitch,
                                               interruptedFps: session.pendingFps.flatMap { Int32(exactly: $0) })
        activeSession?.pendingFps = operation.pendingFps.map { Int($0) }
        activeSession?.switchingDisplay = initial != .list && !operation.waitingForCadence
        let drainingAdaptive = operation.resize?.chroma == nil ? nil : adaptiveTask
        if initial != .list { restartAdaptiveBitrate() }
        if operation.resize != nil, let deadline = operation.deadline {
            // The request task group can still be draining a cancelled TLS read at the deadline.
            resizeTimeout = Task { [weak self] in
                do { try await Task.sleep(until: deadline, clock: ContinuousClock()) } catch { return }
                guard !Task.isCancelled, let self, self.streamEpoch == epoch,
                      self.activeSession?.displayEpoch == epoch, self.activeSession?.pendingResolution != nil else { return }
                self.log.record("display.change", .failed("timeout"), .display(initial))
                if let plan = operation.resize, plan.format != 0 { self.restoreVideo(plan); return }
                self.cancelDisplayMonitoring()
                self.activeSession?.displayInventory = nil
                self.activeSession?.switchingDisplay = false
                self.monitorDisplays()
                self.showToast(operation.resize?.chroma == nil ? "分辨率调整失败" : "色度采样切换超时，串流继续")
            }
        }
        displayTask = Task { [weak self] in
            await drainingAdaptive?.value
            guard !Task.isCancelled, self?.streamEpoch == epoch else { return }
            var command = initial
            var change = initial
            var flow = operation
            var delay: UInt64 = initial == .list ? 800 : 0
            if case .select(let id) = initial, let previous = session.displayInventory?.active?.id,
               operation.pendingFps != nil {
                let ready = await DisplayInventory.waitForSelection(from: previous, to: id) { deadline in
                    let snapshot = await DisplayInventory.request(.list, host: host, certificate: cert, deadline: deadline)
                    if !Task.isCancelled { AuroraMobileLog.shared.displayPoll(.list, snapshot, deadline: deadline) }
                    return snapshot
                }
                guard !Task.isCancelled, self?.streamEpoch == epoch else { return }
                if !ready {
                    self?.log.record("display.change", .failed("selection_changed"), .display(initial))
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
                self.log.displayPoll(command, result, deadline: flow.deadline)
                if !self.topology.accept(&result, requestedAt: revision) {
                    self.log.record("display.snapshot", .ignored, .init("reason", "topology_changed"))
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
                let presented = resize?.chroma != nil && self.streamEngine.confirmedChromaFrame &&
                    (resize?.format == 0 || self.streamEngine.presentedFormat == resize?.format)
                let (step, next) = flow.advance(result, chromaPresented: presented)
                if let resize {
                    if step.present, let gen = result?.switchGeneration, let frame = result?.firstFrame {
                        guard self.streamEngine.armResize(generation: gen, firstFrame: frame, width: resize.width,
                                                          height: resize.height, fps: resize.fps) else {
                            self.log.record("display.change", .failed("decoder_resize"), .display(change))
                            if resize.format != 0 { self.restoreVideo(resize); return }
                            self.cancelDisplayMonitoring()
                            self.activeSession?.switchingDisplay = false
                            self.activeSession?.displayInventory = nil
                            self.monitorDisplays()
                            self.showToast(resize.chroma == nil ? "未能切换解码尺寸，串流继续" : "未能切换色度采样，串流继续")
                            return
                        }
                    }
                    if !step.busy {
                        self.resizeTimeout?.cancel()
                        self.resizeTimeout = nil
                        if step.failed && resize.format != 0 {
                            self.log.record("display.change", .failed("format_unconfirmed"), .display(change))
                            self.restoreVideo(resize)
                            return
                        }
                        self.formatOperation = nil
                        self.streamEngine.finishResize(applied: !step.failed)
                        if !step.failed {
                            if resize.format != 0 {
                                current.confirmVideoFormat(resize.format, hdrSignal: self.streamEngine.presentedHDR)
                                if let intent = resize.intent {
                                    var profile = self.profile(for: current.device)
                                    profile.hdrEnabled = intent.hdr
                                    profile.hdrLast = intent.hdrLast
                                    profile.yuv444Enabled = intent.chroma == .c444
                                    self.saveHostProfile(profile)
                                }
                            } else if let chroma = resize.chroma {
                                var profile = self.profile(for: current.device)
                                profile.yuv444Enabled = chroma == .c444
                                self.saveHostProfile(profile)
                            } else {
                                self.saveResolution(resize.mode, for: current.device)
                            }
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
                if change != .list && (!step.busy || step.failed || next != .list) {
                    self.log.record("display.change", step.failed ? .failed("not_applied") : .ok, .display(change))
                    change = .list
                }
                if next != .list { change = next }
                current.updateDisplays(result, flow: flow, busy: step.busy)
                if let fps = flow.confirmedFps {
                    self.streamEngine.confirmCadence(fps)
                    current.fps = Int(fps)
                    var profile = self.profile(for: current.device)
                    profile.fps = current.fps
                    self.saveHostProfile(profile)
                }
                if !step.busy, result?.settled == true, let actual = self.streamEngine.presentedFormat,
                   result?.videoFormat == actual {
                    current.confirmVideoFormat(actual, hdrSignal: self.streamEngine.presentedHDR)
                }
                current.localFormats = self.localFormats
                let codec = self.streamEngine.liveCodec
                current.supports444 = codec.map {
                    self.chromaSupport?.available($0, hdr: current.hdrActive) == true &&
                        aurora_video_plan_build(Int32($0.coreCode), UInt32(bitPattern: current.device.serverCodecModeSupport),
                                                $0 == .av1, $0 == .hevc, current.hdrActive, true).yuv444
                } ?? false
                if current != self.activeSession { self.activeSession = current }
                if !step.busy && next == .list {
                    if self.tryAV1Fallback() { return }
                    self.drainQuality()
                    if Task.isCancelled { return }
                }
                if self.applyInitialVideoIntent, self.activeSession?.canRunAdaptiveBitrate == true,
                   codec != nil, self.streamEngine.hasVideo, self.chromaSupport != nil, current.canEditDisplays, result?.videoChroma != nil, !step.failed {
                    self.applyInitialVideoIntent = false
                    let profile = self.profile(for: current.device)
                    if let plan = current.videoPlan(profile.videoIntent, mode: profile.resolutionMode) {
                        self.monitorDisplays(.configure(plan))
                        if Task.isCancelled { return }
                    }
                }
                if step.failed && resize?.chroma != nil {
                    self.showToast("色度采样切换失败")
                } else if step.failed {
                    self.showToast(resize == nil ? "显示器操作失败" : "分辨率调整失败")
                }
                command = next
                delay = next == .list ? min(UInt64(step.delay_ms), UInt64(self.topology.pollMilliseconds)) : 0
            }
        }
    }

    public func selectPrivacy(_ mode: PrivacyProtectionMode) {
        guard let session = activeSession, session.displayEpoch == streamEpoch,
              session.device.supportsPrivacy, !session.watchOnly, !savingWallpaper,
              session.controlHost != nil, session.device.certSha256Hex != nil,
              mode != .displayOff || session.privacyDisplayOff else { return }
        activeSession?.desiredPrivacy = mode
        if !session.privacyBusy { requestPrivacy(mode.protocolMode) }
    }

    private func requestPrivacy(_ action: Int32) {
        let epoch = streamEpoch
        let account = companionEpoch
        guard let session = activeSession, session.displayEpoch == epoch,
              let host = session.controlHost,
              let cert = session.device.certSha256Hex else { return }
        let ticket = aurora_privacy_begin(&privacy, action,
            session.device.supportsPrivacy && !session.watchOnly && !savingWallpaper, session.privacyDisplayOff)
        guard ticket != 0 else {
            activeSession?.desiredPrivacy = nil
            return
        }
        privacyTask?.cancel()
        activeSession?.privacyBusy = true
        privacyTask = Task {
            let reply = await AuroraProtocolService.privacyRequest(host: host, certificate: cert, action: action)
            guard !Task.isCancelled, epoch == streamEpoch, account == companionEpoch,
                  activeSession?.displayEpoch == epoch else { return }
            let now = Int64(DispatchTime.now().uptimeNanoseconds / 1_000_000)
            let result = aurora_privacy_finish(&privacy, ticket, reply, now)
            guard result.accepted else { return }
            log.privacyReply(action: action, reply: reply, mismatch: result.mismatch)
            let confirmed = PrivacyProtectionMode.allCases.first { $0.protocolMode == privacy.mode }
            if let confirmed {
                if confirmed != session.privacyMode || (!session.privacyConfirmed && confirmed == .displayOff) {
                    topology.begin(previous: session.displayInventory?.activeDisplayId, displayOff: confirmed == .displayOff)
                    displayPause?.cancel()
                }
            }
            activeSession?.privacyRestoring = privacy.restore_until_ms != 0
            if privacy.mode == Int32(AURORA_PRIVACY_UNSUPPORTED) { activeSession?.device.supportsPrivacy = false }
            if let target = activeSession?.settlePrivacy(action: action, confirmed: confirmed) {
                requestPrivacy(target.protocolMode)
                return
            }
            if result.mismatch { showToast(confirmed == nil ? "隐私模式切换失败" : "远端未应用此模式") }
            let delay = aurora_privacy_next_read(&privacy, now)
            guard delay > 0 else { return }
            do { try await Task.sleep(nanoseconds: UInt64(delay) * 1_000_000) } catch { return }
            guard !Task.isCancelled, epoch == streamEpoch, account == companionEpoch else { return }
            requestPrivacy(Int32(AURORA_PRIVACY_STATUS))
        }
    }

    public func savePrivacyScreensaver() {
        let epoch = streamEpoch
        let account = companionEpoch
        guard !savingWallpaper, let session = activeSession, session.displayEpoch == epoch,
              let certificate = session.device.certSha256Hex else { return }
        let device = session.device
        let ticket = aurora_privacy_begin(&privacy, Int32(AURORA_PRIVACY_WRITE_IMAGE),
            device.supportsPrivacy && !session.watchOnly, session.privacyDisplayOff)
        guard ticket != 0 else { finishWallpaperSave(false); return }
        let choice = draftWallpaper
        let preferences = ScreensaverPreferences(host: profile(for: device).hostKey)
        clearWallpaperFeedback()
        savingWallpaper = true
        privacyTask = Task {
            let reply = await AuroraProtocolService.saveAppearance(choice, for: session.controlDevice,
                lastDigest: preferences.lastDigest(certificate))
            guard !Task.isCancelled, epoch == streamEpoch, account == companionEpoch,
                  activeSession?.displayEpoch == epoch else { return }
            let result = aurora_privacy_finish(&privacy, ticket, reply.receipt,
                Int64(DispatchTime.now().uptimeNanoseconds / 1_000_000))
            savingWallpaper = false
            guard result.accepted else { finishWallpaperSave(false); return }
            log.screensaverReceipt(result.receipt)
            let success = preferences.commit(choice, receipt: result.receipt,
                certificate: certificate, uploaded: reply.uploaded)
            if success { savedWallpaper = choice }
            finishWallpaperSave(success)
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
        guard profile(for: s.device).inputMode == .touchpad else {
            streamEngine.sendRelativeMouse(dx: step.dx, dy: step.dy)
            return
        }
        guard s.playbackActive, s.displayEpoch != nil else { return }
        s.cursorX = min(1, max(0, s.cursorX + CGFloat(step.dx) / CGFloat(max(1, s.frameWidth))))
        s.cursorY = min(1, max(0, s.cursorY + CGFloat(step.dy) / CGFloat(max(1, s.frameHeight))))
        streamEngine.sendAbsoluteMouse(x: Float(s.cursorX), y: Float(s.cursorY))
        activeSession = s
    }

    public func handleTouchpadClick(right: Bool = false) {
        guard let s = activeSession, !s.watchOnly, s.pendingResolution == nil else { return }
        guard s.playbackActive, s.displayEpoch != nil else { return }
        streamEngine.sendAbsoluteMouse(x: Float(s.cursorX), y: Float(s.cursorY))
        streamEngine.sendMouseClick(rightButton: right)
    }

    public func handleTouchpadScroll(deltaY: CGFloat) {
        guard let s = activeSession, !s.watchOnly, s.pendingResolution == nil else { return }
        let units = bridge.scrollTouchpad(deltaPtY: deltaY, naturalScroll: true)
        if units != 0 {
            if profile(for: s.device).inputMode == .touchpad {
                guard s.playbackActive, s.displayEpoch != nil else { return }
                streamEngine.sendAbsoluteMouse(x: Float(s.cursorX), y: Float(s.cursorY))
            }
            streamEngine.sendHighResScroll(units: units)
        }
    }

    public func toggleExtendedKeyboard() {
        guard let session = activeSession, !session.watchOnly else { return }
        if session.extendedKeyboardVisible { releaseKeyboardModifiers(epoch: session.displayEpoch) }
        activeSession?.extendedKeyboardVisible.toggle()
    }

    private func resetDesktopKeyboard() {
        sessionSafety?.cancelWindowsSecurity()
        keyReleaseRetry?.cancel()
        keyReleaseRetry = nil
        keyboardOwner = nil
        deferredKeyboardBlur = false
        keyboardState = aurora_ios_keys_t()
    }

    private func ordinaryKeyboard(_ epoch: UUID, releasing: Bool = false, hardware: Bool = false) -> Bool {
        guard let owner = keyboardOwner, owner.epoch == epoch, owner.account == companionEpoch,
              let session = activeSession, session.displayEpoch == epoch, streamEpoch == epoch,
              session.controlHost == owner.host, session.device.certSha256Hex == owner.pin,
              session.playbackActive, !session.watchOnly, !unlockBusy, switchingAccountId == nil,
              streamLockState?.ordinaryDesktop == true else { return false }
        return releasing || (currentView == .stream && unlockForeground && (hardware || session.extendedKeyboardVisible) &&
            session.connectionPhase == nil && !session.editingVkLayout && session.pendingResolution == nil &&
            activeSheet == nil)
    }

    private var pendingKeyUps: Bool {
        keyboardState.pending
    }

    private func requestWindowsSecurity(epoch: UUID, hardware: Bool) {
        guard let session = activeSession, session.device.isWindowsHost else {
            showToast("仅 Windows 被控端支持此操作")
            return
        }
        guard !session.watchOnly, let controller = sessionSafety, controller.binding == safetyBinding,
              !keyboardState.active, !pendingKeyUps, !deferredKeyboardBlur else {
            showToast("当前会话无法请求 Windows 安全界面")
            return
        }
        let attempt = playbackAttempt
        controller.requestWindowsSecurity(focused: { [weak self, weak controller] in
            guard let self, let controller, self.sessionSafety === controller,
                  self.playbackAttempt == attempt, let current = self.activeSession,
                  WindowsSecurityRequest.eligible(current, epoch: epoch, hardware: hardware),
                  self.ordinaryKeyboard(epoch, hardware: hardware), self.streamEngine.connected(to: epoch)
            else { return false }
            return self.streamEngine.touchSurface?.hasKeyboardFocus(epoch: epoch, hardware: hardware) == true
        }, sendOnce: { request in
            await AuroraProtocolService.postWindowsSecurity(request)
        })
    }

    private func desktopKeys(_ operation: Int32, vk: Int = 0, mods: Int = 0, epoch: UUID, chord: [UInt8] = []) {
        let draining = operation == Int32(AIK_DRAIN)
        let releasing = draining || operation == Int32(AIK_CLOSE) || operation == Int32(AIK_BLUR) ||
            operation == Int32(AIK_UP) || operation == Int32(AIK_TOUCH_UP) || operation == Int32(AIK_RELEASE_MOD)
        guard epoch == streamEpoch, keyboardOwner?.epoch == epoch else { return }
        // Explicit button, sticky keys + Delete, or a physical forward Delete.
        // Do not synthesize a security sequence or treat key-up as another tap.
        if (operation == Int32(AIK_TAP) || operation == Int32(AIK_DOWN)),
           WindowsSecurityRequest.matches(vk: vk, modifiers: mods, sticky: Int(keyboardState.sticky)) {
            requestWindowsSecurity(epoch: epoch, hardware: operation == Int32(AIK_DOWN))
            return
        }
        guard ordinaryKeyboard(epoch, releasing: releasing, hardware: operation == Int32(AIK_DOWN)) else {
            // Focus loss can race the lock-state poll. Never send cleanup
            // into an unknown desktop or carry it to another playback.
            if releasing { deferredKeyboardBlur = true }
            else if activeSession?.extendedKeyboardVisible == true { showToast("当前桌面暂不可用") }
            return
        }
        if deferredKeyboardBlur && operation != Int32(AIK_BLUR) {
            desktopKeys(Int32(AIK_BLUR), epoch: epoch)
            guard !deferredKeyboardBlur, !pendingKeyUps else { return }
        }
        guard let code = Int32(exactly: vk), let mask = Int32(exactly: mods) else { return }
        let engine = streamEngine
        guard let result = engine.enqueueDesktopKeys(&keyboardState, operation: operation,
                                                     vk: code, mods: mask, epoch: epoch, chord: chord) else {
            log.record("keyboard.send", .failed("disconnected"), .init("stage", "queue"))
            return
        }
        if operation == Int32(AIK_BLUR) { deferredKeyboardBlur = false }
        if result.error != 0 {
            let stage: StaticString
            switch result.stage {
            case Int32(AIK_MOD_DOWN): stage = "modifier_down"
            case Int32(AIK_KEY_DOWN): stage = "primary_down"
            case Int32(AIK_KEY_UP): stage = "primary_up"
            case Int32(AIK_MOD_UP): stage = "modifier_up"
            default: stage = "validation"
            }
            log.record("keyboard.send", .failed("enqueue"), .init("stage", stage), .init("code", result.error))
            if !releasing { showToast("按键未完整发送") }
        }
        guard !draining, pendingKeyUps else { return }
        keyReleaseRetry?.cancel()
        keyReleaseRetry = Task { [weak self] in
            for delay in [25, 75, 200] {
                do { try await Task.sleep(for: .milliseconds(delay)) } catch { return }
                guard let self, self.streamEpoch == epoch, self.pendingKeyUps, !Task.isCancelled else { return }
                self.desktopKeys(Int32(AIK_DRAIN), epoch: epoch)
            }
        }
    }

    func releaseKeyboardModifiers(epoch: UUID?, hardware: Bool = false) {
        guard let epoch, epoch == streamEpoch else { return }
        sessionSafety?.cancelWindowsSecurity()
        guard keyboardState.sticky != 0 || pendingKeyUps || keyboardState.active else { return }
        desktopKeys(Int32(hardware ? AIK_BLUR : AIK_CLOSE), epoch: epoch)
    }

    func canUseHardwareKeyboard(_ epoch: UUID) -> Bool {
        ordinaryKeyboard(epoch, hardware: true) && streamEngine.connected(to: epoch)
    }

    func resumeKeyboardFocus(epoch: UUID) {
        if deferredKeyboardBlur && canUseHardwareKeyboard(epoch) {
            desktopKeys(Int32(AIK_BLUR), epoch: epoch)
        }
    }

    func hardwareKey(vk: Int, mods: Int, down: Bool, epoch: UUID) {
        desktopKeys(Int32(down ? AIK_DOWN : AIK_UP), vk: vk, mods: mods, epoch: epoch)
    }

    func remoteKeyboard(_ event: StreamPCPresses.Event, epoch: UUID, mac: Bool) {
        guard let session = activeSession, session.displayEpoch == epoch,
              session.device.isMacHost == mac, !session.watchOnly else { return }
        switch event {
        case .release:
            releaseKeyboardModifiers(epoch: epoch)
        case let .modifier(bit, down):
            if down && session.switchingDisplay { return }
            desktopKeys(Int32(down ? AIK_PRESS_MOD : AIK_RELEASE_MOD), mods: bit, epoch: epoch)
        case let .key(vk, down, mods):
            if down && session.switchingDisplay { return }
            desktopKeys(Int32(down ? AIK_TOUCH_DOWN : AIK_TOUCH_UP), vk: Int(vk), mods: mods, epoch: epoch)
        case .action(let action):
            guard ordinaryKeyboard(epoch), !session.switchingDisplay,
                  streamEngine.connected(to: epoch), !keyboardState.active, !pendingKeyUps else { return }
            switch action {
            case .lock:
                guard (mac || session.device.isWindowsHost), canRequestPower(session.device) else {
                    showToast("此设备未授权电源控制")
                    return
                }
                toggleExtendedKeyboard()
                requestPower(.lock)
            case .security:
                requestWindowsSecurity(epoch: epoch, hardware: false)
            case .chord(let keys, let mask):
                desktopKeys(Int32(AIK_CHORD), mods: mask, epoch: epoch, chord: keys)
            }
        }
    }

    func tapDesktopKey(vk: Int, mods: Int, epoch: UUID?) {
        guard let epoch, epoch == streamEpoch, activeSession?.extendedKeyboardVisible == true,
              activeSession?.watchOnly == false else { return }
        desktopKeys(Int32(AIK_TAP), vk: vk, mods: mods, epoch: epoch)
    }

    public func sendKeyTap(vk: Int, mod: Int, pressed: Bool) {
        guard let s = activeSession, !s.watchOnly, vk > 0 else { return }
        streamEngine.sendVirtualKey(vkCode: Int16(vk), pressed: pressed, modifiers: Int8(mod))
    }

    public func selectVkPreset(_ preset: VkPlanPreset) {
        guard let s = activeSession, !s.watchOnly, s.virtualControls == .keys else { return }
        onVkWheelVector(dx: 0, dy: 0)
        var hp = profile(for: s.device)
        hp.activeVkPresetId = preset.id
        saveHostProfile(hp)
        showToast("已切换键位「\(preset.name)」")
    }

    public func toggleVkEditMode() {
        guard let s = activeSession, !s.watchOnly, s.virtualControls == .keys else { return }
        onVkWheelVector(dx: 0, dy: 0)
        activeSession?.editingVkLayout.toggle()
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

    func forwardSystemInput(_ event: StreamIMEEvent, epoch: UUID) {
        guard ordinaryKeyboard(epoch), streamEngine.connected(to: epoch),
              activeSession?.switchingDisplay == false, !deferredKeyboardBlur,
              !keyboardState.active, !pendingKeyUps else { return }
        switch event {
        case .text(let text): sendKeyboardText(text, epoch: epoch)
        case .key(let vk): tapDesktopKey(vk: vk, mods: 0, epoch: epoch)
        }
    }

    func sendKeyboardText(_ text: String, epoch: UUID?) {
        let trimmed = text.trimmingCharacters(in: .newlines)
        guard !trimmed.isEmpty, let epoch, ordinaryKeyboard(epoch), !pendingKeyUps,
              let result = streamEngine.enqueueDesktopText(trimmed, epoch: epoch) else { return }
        if result != 0 {
            log.record("keyboard.send", .failed("enqueue"), .init("stage", "text"), .init("code", result))
            showToast("文字发送失败")
        }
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
                if stillSelected(device, epoch: epoch) { showToast("终端写入失败") }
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
