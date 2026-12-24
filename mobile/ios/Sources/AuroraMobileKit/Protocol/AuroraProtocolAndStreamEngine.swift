// SPDX-License-Identifier: GPL-3.0-only
import AVFoundation
import AuroraCoreC
import CryptoKit
import Foundation
import Network
import Security
import VideoToolbox
#if canImport(CoreHaptics)
import CoreHaptics
#endif
#if canImport(CoreMotion) && os(iOS)
import CoreMotion
#endif

/// iOS/iPadOS/macOS Moonlight + Sunshine-Aurora Stream Engine:
/// - Driven by shared C17 `moonlight-common-c-aurora` (`AuroraNativeBridge.shared`)
/// - VideoToolbox H.264 / HEVC decoding and immediate AVSampleBufferDisplayLayer output
/// - Low-latency `AVAudioEngine` Opus audio pipeline + `CoreHaptics` controller rumble + `CoreMotion` 100Hz gyro aiming
/// - Native Apple Pencil pressure/altitude/azimuth -> `LiSendPenEvent` & 10-point `LiSendTouchEvent`
public final class AuroraAppleStreamEngine: AuroraMoonlightSessionDelegate, @unchecked Sendable {

    @MainActor public var displayLayer: AVSampleBufferDisplayLayer { video.layer }
    private let video: AuroraStreamVideo
    private let streamAudio = AuroraStreamAudio()
    private let connectionLock = NSLock()
    @MainActor private var playbackCookie: UInt?
    @MainActor weak var touchSurface: StreamTouchSurface?
    private var attempt = UUID()
    private var pendingStream: UUID?
    private var connectedStream: UUID?
    private var lostTransport: UUID?

    @MainActor var hasVideo: Bool { video.hasVideo }
    func transportLost(_ epoch: UUID) -> Bool { connectionLock.withLock { lostTransport == epoch } }
    private var connectionChanged: (@MainActor @Sendable (Bool) -> Void)?

    func connected(to epoch: UUID) -> Bool {
        connectionLock.withLock { connectedStream == epoch }
    }

    func starting(_ epoch: UUID) -> Bool {
        connectionLock.withLock { pendingStream == epoch }
    }

    public func onStreamTerminated() {
        onStreamTerminated(error: 0)
    }

    public func onStreamTerminated(error: Int32) {
        if error != 0 { AuroraMobileLog.shared.streamTermination(error) }
        connectionLock.withLock {
            lostTransport = aurora_route_transport_lost(error) ? connectedStream : nil
            pendingStream = nil
            connectedStream = nil
            notify(connectionChanged, connected: false, attempt: attempt)
            connectionChanged = nil
        }
    }

    private var watchOnly: Bool = false
    private var gyroEnabled: Bool = false

    #if canImport(CoreHaptics)
    private var hapticEngine: CHHapticEngine?
    #endif
    #if canImport(CoreMotion) && os(iOS)
    private let motionManager = CMMotionManager()
    #endif

    @MainActor public init() {
        video = AuroraStreamVideo()
        prepareHaptics()
    }

    public static func detectHardwareCodecs() -> (av1: Bool, hevc: Bool) {
        (AuroraVideoCodec.hardwareAV1, VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC))
    }

    private func prepareHaptics() {
        #if canImport(CoreHaptics)
        guard CHHapticEngine.capabilitiesForHardware().supportsHaptics else { return }
        hapticEngine = try? CHHapticEngine()
        try? hapticEngine?.start()
        #endif
    }

    private func notify(_ changed: (@MainActor @Sendable (Bool) -> Void)?,
                        connected: Bool, attempt id: UUID) {
        Task { @MainActor [weak self] in
            guard let self, self.connectionLock.withLock({
                self.attempt == id && (self.connectedStream != nil) == connected
            }) else { return }
            #if os(iOS)
            self.refreshGamepad()
            #endif
            changed?(connected)
        }
    }

    @MainActor public func startMoonlightStream(
        address: String,
        rtspUrl: String,
        appVersion: String = "7.1.431.-1",
        serverCodecSupport: Int32 = 0x30301,
        relayBasePort: UInt16 = 0,
        width: Int32,
        height: Int32,
        fps: Int32,
        bitrateKbps: Int32,
        video plan: aurora_video_plan_t,
        surround51: Bool = false,
        watchOnly: Bool = false,
        riAesKey16: Data,
        riAesIv16: Data,
        epoch: UUID = UUID(),
        av1Failure: (@MainActor @Sendable (UInt32) -> Void)? = nil,
        firstPresentation: (@MainActor @Sendable () -> Void)? = nil,
        connectionChanged: (@MainActor @Sendable (Bool) -> Void)? = nil
    ) {
        if playbackCookie != nil { stopSession() }
        let id = UUID()
        connectionLock.withLock {
            attempt = id
            pendingStream = epoch
            lostTransport = nil
            connectedStream = nil
            self.connectionChanged = connectionChanged
        }
        self.watchOnly = watchOnly
        streamAudio.beginSession(watchOnly: watchOnly)
        video.begin()
        video.av1Failure = av1Failure
        video.onFirstPresentation = firstPresentation
        let mask = plan.formats
        let hdr = plan.hdr
        let wide = plan.yuv444

        let bridge = AuroraNativeBridge.shared
        playbackCookie = bridge.playback.start({ [weak self] cookie in
            guard let self else { return -1 }
            return bridge.startMoonlightSession(
                cookie: cookie,
                address: address,
                appVersion: appVersion,
                rtspUrl: rtspUrl,
                serverCodecSupport: serverCodecSupport,
                relayBasePort: relayBasePort,
                width: width,
                height: height,
                fps: fps,
                bitrateKbps: bitrateKbps,
                supportedFormats: mask,
                hdrEnabled: hdr,
                yuv444Enabled: wide,
                surround51: surround51,
                remoteStream: relayBasePort > 0 || MobileAddressKind(address) == .publicIPv6,
                riAesKey16: riAesKey16,
                riAesIv16: riAesIv16,
                delegate: self
            )
        }, completion: { [weak self] result in
            guard let self else { return }
            self.connectionLock.withLock {
                guard self.attempt == id, self.pendingStream == epoch else { return }
                self.pendingStream = nil
                if result == 0 { self.connectedStream = epoch }
                else {
                    AuroraMobileLog.shared.record("stream.start", .failed("moonlight_start"), .init("code", result))
                    self.connectionChanged = nil
                }
                self.notify(connectionChanged, connected: result == 0, attempt: id)
            }
        })
    }

    public func setAudioMuted(_ muted: Bool) {
        streamAudio.setMuted(muted)
    }

    public func setGyroAimingEnabled(_ enabled: Bool) {
        gyroEnabled = enabled
        updateMotionUpdates(shouldRun: enabled)
    }

    private func updateMotionUpdates(shouldRun: Bool) {
        #if canImport(CoreMotion) && os(iOS)
        if shouldRun && motionManager.isDeviceMotionAvailable && !motionManager.isDeviceMotionActive {
            motionManager.deviceMotionUpdateInterval = 1.0 / 100.0
            motionManager.startDeviceMotionUpdates(to: .main) { [weak self] motion, _ in
                guard let self, !self.watchOnly, let motion else { return }
                let radToDeg: Float = 57.29578
                _ = AuroraNativeBridge.shared.sendGamepadMotion(
                    motionType: 2, // GYRO
                    x: Float(motion.rotationRate.x) * radToDeg,
                    y: Float(motion.rotationRate.y) * radToDeg,
                    z: Float(motion.rotationRate.z) * radToDeg
                )
            }
        } else if !shouldRun && motionManager.isDeviceMotionActive {
            motionManager.stopDeviceMotionUpdates()
        }
        #endif
    }

    // MARK: - `AuroraMoonlightSessionDelegate`

    public func onVideoSetup(videoFormat: Int32, width: Int32, height: Int32, fps: Int32) {
        video.setup(format: videoFormat, fps: fps, width: width, height: height)
    }

    public func onVideoFrame(
        annexB: Data,
        frameNumber: Int32,
        isIdr: Bool,
        ptsMs: UInt64,
        hostLatencyTenthMs: UInt16,
        hdrActive: Bool,
        videoFormat: UInt32
    ) -> Int32 {
        video.submit(annexB, number: frameNumber, isIDR: isIdr, ptsMs: ptsMs, wire: videoFormat, hdr: hdrActive)
    }

    public func onAudioSetup(sampleRate: Int32, channels: Int32, samplesPerFrame: Int32, opusHead19: Data) {
        streamAudio.configure(sampleRate: sampleRate, channels: channels,
                              samplesPerFrame: samplesPerFrame, opusHead: opusHead19)
    }

    public func onAudioPacket(opusPayload: Data) {
        streamAudio.submit(opusPayload)
    }

    public func onStageStatus(stage: Int32, errorCode: Int32, stageName: String) {
        if errorCode != 0 { AuroraMobileLog.shared.streamStageFailure(stage, code: errorCode) }
    }

    public func onRumble(controllerNumber: UInt16, lowFreq: UInt16, highFreq: UInt16) {
        guard !watchOnly else { return }
        #if canImport(CoreHaptics)
        let intensity = Float(max(lowFreq, highFreq)) / 65535.0
        guard intensity > 0.02, let engine = hapticEngine else { return }
        let sharpness = Float(highFreq) / 65535.0
        let event = CHHapticEvent(
            eventType: .hapticTransient,
            parameters: [
                CHHapticEventParameter(parameterID: .hapticIntensity, value: intensity),
                CHHapticEventParameter(parameterID: .hapticSharpness, value: sharpness),
            ],
            relativeTime: 0
        )
        if let pattern = try? CHHapticPattern(events: [event], parameters: []),
           let player = try? engine.makePlayer(with: pattern) {
            try? player.start(atTime: 0)
        }
        #endif
    }

    public func onHdrMode(enabled: Bool) {
        if video.setHDR(enabled) { aurora_ml_request_idr() }
    }

    public func onMotionState(controllerNumber: UInt16, motionType: UInt8, rateHz: UInt16) {
        updateMotionUpdates(shouldRun: rateHz > 0 || gyroEnabled)
    }

    // MARK: - Tear-Free Display Switch Barrier & Input Dispatch

    public func confirmCadence(_ fps: Int32) { video.confirmCadence(fps) }

    public func prepareResize(width: Int32, height: Int32, fps: Int32) -> Bool {
        prepareResize(width: width, height: height, fps: fps, chroma: nil)
    }

    @MainActor var presentedHDR: Bool { video.presentedHDR }
    @MainActor var presentedFormat: UInt32? { video.presentedFormat }
    var liveCodec: VideoCodecOption? { video.liveCodec }
    var confirmedChromaFrame: Bool { video.confirmedChromaFrame }

    func prepareResize(width: Int32, height: Int32, fps: Int32, chroma: VideoChroma?, format: UInt32 = 0) -> Bool {
        connectionLock.withLock {
            guard connectedStream != nil,
                  video.prepareResize(width: width, height: height, fps: fps, chroma: chroma, format: format) else { return false }
            if format != 0 && aurora_ml_prepare_video_format(format) != 0 {
                _ = video.finishResize(applied: false)
                return false
            }
            return true
        }
    }

    @discardableResult
    public func armResize(generation: UInt32, firstFrame: UInt32, width: Int32, height: Int32, fps: Int32) -> Bool {
        connectionLock.withLock {
            guard connectedStream != nil,
                  video.armResize(generation: generation, firstFrame: firstFrame,
                                  width: width, height: height, fps: fps,
                                  commit: { aurora_ml_commit_video_format($0, firstFrame) == 0 }) else { return false }
            // The first IDR may have beaten the control reply on a static desktop.
            aurora_ml_request_idr()
            return true
        }
    }

    public func finishResize(applied: Bool) {
        connectionLock.withLock {
            let explicit = video.preparedFormat != 0
            let needsIDR = video.finishResize(applied: applied)
            if connectedStream != nil {
                if explicit && !applied { _ = aurora_ml_prepare_video_format(0) }
                if needsIDR { aurora_ml_request_idr() }
            }
        }
    }

    public func armDisplayBarrier(generation: UInt32, firstFrame: UInt32) {
        video.arm(generation: generation, firstFrame: firstFrame)
    }

    public func sendRelativeMouse(dx: Int16, dy: Int16) {
        guard !watchOnly, dx != 0 || dy != 0 else { return }
        _ = AuroraNativeBridge.shared.sendMouseMove(dx: dx, dy: dy)
    }

    func sendAbsoluteMouse(x: Float, y: Float) {
        guard !watchOnly else { return }
        func coordinate(_ value: Float) -> Int16 {
            Int16((min(1, max(0, value)) * 32766).rounded())
        }
        _ = aurora_ml_send_mouse_position(coordinate(x), coordinate(y), 32767, 32767)
    }

    public func sendMouseButton(button: UInt8, pressed: Bool) {
        guard !watchOnly else { return }
        _ = AuroraNativeBridge.shared.sendMouseButton(pressed: pressed, button: button)
    }

    public func sendMouseClick(rightButton: Bool = false) {
        guard !watchOnly else { return }
        let btn: UInt8 = rightButton ? 3 : 1
        _ = AuroraNativeBridge.shared.sendMouseButton(pressed: true, button: btn)
        _ = AuroraNativeBridge.shared.sendMouseButton(pressed: false, button: btn)
    }

    public func sendHighResScroll(units: Int16) {
        guard !watchOnly, units != 0 else { return }
        _ = AuroraNativeBridge.shared.sendHighResScroll(verticalUnits: units)
    }

    public func sendNativeTouch(eventType: UInt8, pointerId: UInt32, normX: Float, normY: Float, pressure: Float = 1.0) {
        guard !watchOnly else { return }
        _ = AuroraNativeBridge.shared.sendTouch(eventType: eventType, pointerId: pointerId, normX: normX, normY: normY, pressure: pressure)
    }

    public func sendApplePencil(
        eventType: UInt8,
        normX: Float,
        normY: Float,
        pressure: Float,
        altitudeRadians: Float
    ) {
        guard !watchOnly else { return }
        let tiltDeg = UInt8(max(0, min(90, Int((Float.pi / 2 - altitudeRadians) * 57.29578))))
        _ = AuroraNativeBridge.shared.sendStylusPen(
            eventType: eventType,
            toolType: 1,
            penButtons: 0,
            normX: normX,
            normY: normY,
            pressure: pressure,
            tiltDeg: tiltDeg
        )
    }

    // Keep each sequence on one verified playback, even if transport loss
    // arrives during the tap. A zero return only means the event was queued.
    @MainActor func enqueueDesktopKeys(_ state: inout aurora_ios_keys_t, operation: Int32,
                                       vk: Int32, mods: Int32, epoch: UUID, chord: [UInt8] = []) -> aurora_ios_key_result_t? {
        connectionLock.withLock {
            guard connectedStream == epoch, !watchOnly else { return nil }
            if operation == Int32(AIK_CHORD) {
                return chord.withUnsafeBufferPointer { keys in
                    aurora_ios_chord(&state, keys.baseAddress, Int32(keys.count), mods, aurora_ml_send_key)
                }
            }
            return aurora_ios_keyboard(&state, operation, vk, mods, aurora_ml_send_key)
        }
    }

    @MainActor func enqueueDesktopText(_ text: String, epoch: UUID) -> Int32? {
        connectionLock.withLock {
            guard connectedStream == epoch, !watchOnly else { return nil }
            return text.withCString { aurora_ml_send_utf8($0, text.utf8.count) }
        }
    }

    public func sendVirtualKey(vkCode: Int16, pressed: Bool, modifiers: Int8 = 0) {
        guard !watchOnly else { return }
        _ = AuroraNativeBridge.shared.sendKey(vkCode: vkCode, pressed: pressed, modifiers: modifiers)
    }

    public func sendUtf8Text(_ text: String) {
        guard !watchOnly, !text.isEmpty else { return }
        _ = AuroraNativeBridge.shared.sendUtf8(text)
    }

    // Unlock commands are bound to the verified playback epoch. Match the
    // desktop player's LiSendKeyboardEvent encoding and report enqueue failures.
    static func unlockKeyCode(_ vk: Int32) -> Int16 {
        Int16(bitPattern: 0x8000 | UInt16(vk))
    }

    @MainActor func sendKey(_ vk: Int32, down: Bool, epoch: UUID) -> Bool {
        connectionLock.withLock {
            guard connectedStream == epoch, !watchOnly else { return false }
            return AuroraNativeBridge.shared.sendKey(vkCode: Self.unlockKeyCode(vk), pressed: down, modifiers: 0)
        }
    }

    @MainActor func sendUtf8Text(_ text: String, epoch: UUID) -> Bool {
        connectionLock.withLock {
            guard connectedStream == epoch, !watchOnly, validUnlockPassword(text) else { return false }
            return AuroraNativeBridge.shared.sendUtf8(text)
        }
    }

    #if os(iOS)
    @MainActor private var controller: StreamController?
    @MainActor private weak var padWindow: StreamClipboardFocusView?
    @MainActor private var focusedEpoch: UUID?
    @MainActor private var padEpoch: UUID?
    @MainActor private var hardware = StreamPad()
    @MainActor private var touch = StreamPad()
    @MainActor private var sent = StreamPad()

    @MainActor func focusGamepad(_ view: StreamClipboardFocusView, epoch: UUID?) {
        guard epoch != nil || padWindow === view else { return }
        if padWindow !== view { releaseGamepad() }
        padWindow = epoch == nil ? nil : view
        focusedEpoch = epoch
        refreshGamepad()
    }

    @MainActor private func refreshGamepad() {
        guard let epoch = focusedEpoch, !watchOnly, connected(to: epoch),
              padWindow?.hasStreamFocus == true else { releaseGamepad(); return }
        guard epoch != padEpoch else { return }
        releaseGamepad()
        padEpoch = epoch
        controller = StreamController { [weak self] state in
            guard let self, self.padEpoch == epoch else { return }
            guard self.padWindow?.hasStreamFocus == true else { self.releaseGamepad(); return }
            self.hardware = state
            self.flushGamepad()
        }
    }

    @MainActor private func releaseGamepad() {
        controller?.stop()
        controller = nil
        hardware = StreamPad()
        touch = StreamPad()
        flushGamepad()
        sent = StreamPad()
        padEpoch = nil
    }

    @MainActor private func flushGamepad() {
        let state = hardware.combined(with: touch)
        guard let epoch = padEpoch, state != sent, !watchOnly, connected(to: epoch) else { return }
        if AuroraNativeBridge.shared.sendGamepad(buttonFlags: state.flags, leftTrigger: state.lt,
            rightTrigger: state.rt, lx: state.lx, ly: state.ly, rx: state.rx, ry: state.ry) {
            sent = state
        }
    }
    #endif

    @MainActor public func sendGamepadState(
        buttonFlags: Int32,
        leftTrigger: UInt8,
        rightTrigger: UInt8,
        lx: Int16,
        ly: Int16,
        rx: Int16,
        ry: Int16,
        epoch: UUID? = nil
    ) {
        guard !watchOnly else { return }
        #if os(iOS)
        guard let current = padEpoch, epoch == nil || current == epoch, padWindow?.hasStreamFocus == true else { return }
        touch = StreamPad(flags: buttonFlags, lt: leftTrigger, rt: rightTrigger, lx: lx, ly: ly, rx: rx, ry: ry)
        flushGamepad()
        #else
        _ = AuroraNativeBridge.shared.sendGamepad(
            buttonFlags: buttonFlags,
            leftTrigger: leftTrigger,
            rightTrigger: rightTrigger,
            lx: lx,
            ly: ly,
            rx: rx,
            ry: ry
        )
        #endif
    }

    @MainActor public func stopSession() {
        touchSurface?.cancelContacts()
        #if os(iOS)
        releaseGamepad()
        #endif
        // Revoke callbacks before touching the media pipelines. Never take the
        // lifecycle lock while holding connectionLock (callbacks take both).
        if let playbackCookie { AuroraNativeBridge.shared.playback.stop(playbackCookie) }
        playbackCookie = nil
        onStreamTerminated()
        streamAudio.stop()
        updateMotionUpdates(shouldRun: false)
        video.av1Failure = nil
        video.onFirstPresentation = nil
        video.stop()
    }

    /// Optional fence before sending a new /resume or releasing a relay.
    /// Native starts are serialized even when callers omit this await.
    public func waitForSessionStop() async {
        await AuroraNativeBridge.shared.playback.drain()
    }
}

/// A pinned control session, scoped to one request or one stream startup.
public final class AuroraProtocolService: NSObject, URLSessionTaskDelegate, @unchecked Sendable {

    public struct StreamLaunchSnapshot: Sendable {
        public let sessionUrl0: String
        public let riKey16: Data
        public let riIv16: Data
        // Sent on this authenticated launch, not evidence of host support. Probe status separately.
        public let safetySessionID: String?
        public let resolvedAppID: Int
    }

    private let pin: AuroraHostPin
    private let identity: SecIdentity
    private let endpoint: AuroraTLSRoute
    private let lock = NSLock()
    private var rejected = false
    private var verified = false
    private var presented = false

    init(pin: AuroraHostPin, identity: SecIdentity, endpoint: AuroraTLSRoute) {
        self.pin = pin
        self.identity = identity
        self.endpoint = endpoint
    }

    var trustRejected: Bool {
        lock.lock()
        defer { lock.unlock() }
        return rejected
    }

    var authenticated: Bool {
        lock.lock()
        defer { lock.unlock() }
        return !rejected && verified && presented
    }

    public func urlSession(
        _ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
        newRequest request: URLRequest, completionHandler: @escaping (URLRequest?) -> Void
    ) {
        completionHandler(nil)
    }

    public func urlSession(
        _ session: URLSession,
        didReceive challenge: URLAuthenticationChallenge,
        completionHandler: @escaping (URLSession.AuthChallengeDisposition, URLCredential?) -> Void
    ) {
        let space = challenge.protectionSpace
        guard challenge.previousFailureCount == 0,
              !space.isProxy(), space.port == Int(endpoint.port),
              AuroraTLSRoute.literal(space.host) == endpoint.host else {
            lock.lock()
            rejected = true
            lock.unlock()
            completionHandler(.cancelAuthenticationChallenge, nil)
            return
        }
        switch space.authenticationMethod {
        case NSURLAuthenticationMethodServerTrust:
            guard let trust = space.serverTrust, pin.verify(trust) else {
                lock.lock()
                rejected = true
                lock.unlock()
                completionHandler(.cancelAuthenticationChallenge, nil)
                return
            }
            lock.lock()
            verified = true
            lock.unlock()
            completionHandler(.useCredential, URLCredential(trust: trust))
        case NSURLAuthenticationMethodClientCertificate:
            lock.lock()
            presented = true
            lock.unlock()
            completionHandler(.useCredential, URLCredential(identity: identity, certificates: nil, persistence: .forSession))
        default:
            completionHandler(.cancelAuthenticationChallenge, nil)
        }
    }

    /// Never shared across hosts or playback epochs. URLSession may reuse the
    /// authenticated socket when the host supports keep-alive.
    public final class StartupConnection: Sendable {
        let host: String
        let port: UInt16
        let client: AuroraClientIdentity
        let delegate: AuroraProtocolService
        let session: URLSession

        init?(host: String, port: UInt16 = 48984, pin: AuroraHostPin,
              client: AuroraClientIdentity) {
            guard let endpoint = AuroraTLSRoute.open(host: host, port: port) else { return nil }
            self.host = host
            self.port = port
            self.client = client
            let service = AuroraProtocolService(pin: pin, identity: client.identity, endpoint: endpoint)
            delegate = service
            session = URLSession(configuration: AuroraProtocolService.pinnedConfiguration(30),
                                 delegate: service, delegateQueue: nil)
        }

        deinit {
            session.invalidateAndCancel()
            delegate.endpoint.close()
        }
    }

    enum StreamAction {
        case launch, resume, busy

        // Only the paired server's current game determines the wire operation.
        static func resolve(currentGame: Int, appID: Int) -> Self {
            if currentGame == 0 { return .launch }
            return currentGame == appID ? .resume : .busy
        }
    }

    public struct ServerInfo: Sendable {
        public let currentGame: Int
        public let uniqueId: String
        public let hostname: String
        public let rttMs: Int
        public let appVersion: String
        public let codecSupport: Int32
        public let privacy: Bool
        public let privacyDisplayOff: Bool
        public let mac: String?
        public let desktopAppID: Int
        public let rtspBatch: Bool

        func launchAppID(requested: Int?, continuing: Int?) -> Int {
            if let continuing { return continuing }
            if let requested { return requested }
            return desktopAppID > 0 ? desktopAppID : AuroraDevice.desktopAppID
        }
    }

    public static func probeServerInfo(host: String, port: Int = 48984, certSha256Hex: String,
                                       expectedUUID: String? = nil) async -> ServerInfo? {
        let start = DispatchTime.now().uptimeNanoseconds
        guard let data = await sendPinnedControl(host: host, httpsPort: port, certSha256Hex: certSha256Hex,
            path: "serverinfo", query: "", method: "GET", timeoutSeconds: 4, includeUniqueId: true) else { return nil }
        let rtt = max(1, Int((DispatchTime.now().uptimeNanoseconds - start) / 1_000_000))
        return parsePairedServerInfo(data, host: host, expectedUUID: expectedUUID, rtt: rtt)
    }

    static func verifyGrant(host: String, pin: String, uuid: String?,
                            client: AuroraClientIdentity, startup: StartupConnection? = nil) async throws -> ServerInfo {
        let start = MobileMediaRoute.uptimeMs
        guard let response = await pinnedHTTP(host: host, httpsPort: 48984, certSha256Hex: pin,
            path: "serverinfo", query: "", method: "GET", body: nil, contentType: nil, timeoutSeconds: 4,
            includeUniqueId: true, responseLimit: Int(AURORA_SERVERINFO_MAX_BYTES), client: client, startup: startup)
        else { throw AuroraTailnetGrant.Failure.unavailable }
        if response.status == 408 || response.status == 429 || response.status >= 500 {
            throw AuroraTailnetGrant.Failure.unavailable
        }
        guard response.status == 200, let info = parsePairedServerInfo(response.data, host: host,
            expectedUUID: nil, rtt: max(1, Int(MobileMediaRoute.uptimeMs - start)))
        else { throw AuroraTailnetGrant.Failure.notPaired }
        if let uuid, info.uniqueId != uuid.lowercased() { throw AuroraTailnetGrant.Failure.trustMismatch }
        return info
    }

    static func parsePairedServerInfo(_ data: Data, host: String, expectedUUID: String?, rtt: Int) -> ServerInfo? {
        guard case let .paired(info) = classifyServerInfo(data, expectedUUID: expectedUUID, rtt: rtt)
        else { return nil }
        return info
    }

    enum StartupProbe: Sendable {
        case paired(ServerInfo), unauthorized, mismatch, unavailable
    }

    typealias StartupResult = (probe: StartupProbe, connection: StartupConnection?)

    // Only race read-only probes. Grant and launch are dispatched once, after
    // cancellation has drained any in-flight certificate challenges.
    static func selectStartup(_ candidates: [String], stagger: Duration = .milliseconds(200),
                              probe: @escaping @Sendable (String, TimeInterval) async -> StartupResult) async -> StartupResult {
        guard let first = candidates.first, !Task.isCancelled else { return (.unavailable, nil) }
        guard candidates.count > 1 else { return await probe(first, 4) }
        let fallback = candidates[1]
        return await withTaskGroup(of: StartupResult?.self) { group in
            group.addTask { await probe(first, Double(AURORA_ROUTE_PROBE_MS) / 1000) }
            group.addTask {
                try? await Task.sleep(for: stagger)
                return nil
            }
            var completed = 0
            var startedFallback = false
            var winner: StartupResult?
            while let event = await group.next() {
                if Task.isCancelled { group.cancelAll(); return (.unavailable, nil) }
                if let event {
                    completed += 1
                    switch event.probe {
                    case .mismatch:
                        group.cancelAll()
                        return (.mismatch, nil)
                    case .paired, .unauthorized:
                        if winner == nil { winner = event }
                        group.cancelAll()
                    case .unavailable: break
                    }
                }
                if completed == 2 { group.cancelAll(); break }
                if winner == nil && !startedFallback {
                    startedFallback = true
                    group.addTask { await probe(fallback, 4) }
                }
            }
            return winner ?? (.unavailable, nil)
        }
    }

    static func startupConnection(host: String, pin: AuroraHostPin, client: AuroraClientIdentity) async -> StartupConnection? {
        // Opening a tsnet forward is synchronous. Keep it off the UI actor.
        guard !Task.isCancelled else { return nil }
        return StartupConnection(host: host, pin: pin, client: client)
    }

    static func startupProbe(_ connection: StartupConnection, uuid: String, timeout: TimeInterval) async -> StartupProbe {
        let start = MobileMediaRoute.uptimeMs
        let reply = await pinnedHTTP(host: connection.host, httpsPort: Int(connection.port),
            certSha256Hex: connection.delegate.pin.hex, path: "serverinfo", query: "", method: "GET",
            body: nil, contentType: nil, timeoutSeconds: timeout, includeUniqueId: true,
            responseLimit: Int(AURORA_SERVERINFO_MAX_BYTES), startup: connection)
        if connection.delegate.trustRejected { return .mismatch }
        guard let reply else { return .unavailable }
        if reply.status == 401 || reply.status == 403 { return .unauthorized }
        guard reply.status == 200 else { return .unavailable }
        return classifyServerInfo(reply.data, expectedUUID: uuid, rtt: max(1, Int(MobileMediaRoute.uptimeMs - start)))
    }

    static func classifyServerInfo(_ data: Data, expectedUUID: String?, rtt: Int) -> StartupProbe {
        guard data.count <= Int(AURORA_SERVERINFO_MAX_BYTES), let xml = String(data: data, encoding: .utf8),
              !xml.contains("<!DOCTYPE"), !xml.utf8.contains(0) else { return .unavailable }
        let parser = XMLParser(data: data)
        let response = PairedServerResponse()
        parser.shouldProcessNamespaces = true
        parser.shouldResolveExternalEntities = false
        parser.delegate = response
        guard parser.parse(), parser.parserError == nil, response.valid else { return .unavailable }
        if let expectedUUID, let claimed = response.fields["uniqueid"],
           claimed.trimmingCharacters(in: .whitespacesAndNewlines).lowercased() != expectedUUID.lowercased() {
            return .mismatch
        }
        if response.status == "401" || response.status == "403" { return .unauthorized }
        guard response.status == "200" else { return .unavailable }

        let values: [UnsafeMutablePointer<CChar>?] = response.names.map { name in
            response.fields[name].flatMap { strdup($0) }
        }
        defer { for value in values { free(value) } }
        var info = aurora_serverinfo()
        guard aurora_serverinfo_normalize(values, values.count, 0, 0, &info) else { return .unavailable }
        let uid = String(cString: info.id)
        guard UUID(uuidString: uid) != nil else { return .mismatch }
        if !info.paired {
            return response.fields["PairStatus"]?.trimmingCharacters(in: .whitespacesAndNewlines) == "0"
                ? .unauthorized : .unavailable
        }
        return .paired(ServerInfo(currentGame: Int(info.current_game),
                          uniqueId: uid.lowercased(), hostname: String(cString: info.hostname),
                          rttMs: rtt, appVersion: String(cString: info.app_version),
                          codecSupport: info.codecs, privacy: info.privacy, privacyDisplayOff: info.display_off,
                          mac: info.mac.map { String(cString: $0) },
                          desktopAppID: Int(info.desktop_app_id), rtspBatch: info.rtsp_batch))
    }

    // Only accept a single, direct child for each identity field. In particular a comment,
    // nested tag or duplicate PairStatus cannot establish a paired connection.
    private final class PairedServerResponse: NSObject, XMLParserDelegate {
        var fields = [String: String]()
        var valid = true
        var status: String?
        private var depth = 0
        private var text = ""
        let names = (0..<aurora_serverinfo_count()).map { String(cString: aurora_serverinfo_name($0)) }
        private var reading: String?

        func parser(_ parser: XMLParser, didStartElement elementName: String, namespaceURI: String?,
                    qualifiedName: String?, attributes attributeDict: [String: String]) {
            depth += 1
            if depth == 1 {
                valid = (namespaceURI ?? "").isEmpty && elementName == "root"
                status = attributeDict["status_code"]
            } else if depth == 2 && (namespaceURI ?? "").isEmpty && names.contains(elementName) {
                if fields[elementName] != nil { valid = false }
                reading = elementName
                text = ""
            } else if reading != nil {
                valid = false
            }
        }

        func parser(_ parser: XMLParser, foundCharacters string: String) {
            if reading != nil { text += string }
        }

        func parser(_ parser: XMLParser, foundCDATA data: Data) {
            if reading != nil { text += String(decoding: data, as: UTF8.self) }
        }

        func parser(_ parser: XMLParser, didEndElement elementName: String, namespaceURI: String?,
                    qualifiedName: String?) {
            if depth == 2 && reading == elementName {
                fields[elementName] = text
                reading = nil
            }
            depth -= 1
        }
    }

    // Reserve controller zero for hot-plug in every touch mode, including resume.
    static func launchFields(width: Int, height: Int, fps: Int, hdrEnabled: Bool,
                             yuv444Enabled: Bool, muteHostSpeakers: Bool, surround51: Bool) -> String? {
        let capacity = Int(AURORA_LAUNCH_FIELDS_SIZE)
        var fields = [CChar](repeating: 0, count: capacity)
        guard aurora_mobile_launch_fields(&fields, capacity, Int32(clamping: width), Int32(clamping: height),
                                         Int32(clamping: fps), hdrEnabled, yuv444Enabled, muteHostSpeakers,
                                         surround51, 1) else { return nil }
        return String(cString: fields)
    }

    // Preserve the core's legacy offer. A hint can fill a missing request
    // parameter, never change a returned RTSP endpoint.
    static func launchExtensions(core: String, advertised: Bool) -> String {
        guard advertised, !core.split(separator: "&").contains(where: {
            $0.prefix(while: { $0 != "=" }) == "auroraBatch"
        }) else { return core }
        return core + "&auroraBatch=1"
    }

    public static func launchOrResumeApp(
        host: String,
        httpsPort: Int = 48984,
        certSha256Hex: String,
        appId: Int = 0,
        width: Int,
        height: Int,
        fps: Int,
        hdrEnabled: Bool = false,
        yuv444Enabled: Bool = false,
        surround51: Bool = false,
        muteHostSpeakers: Bool = true,
        resume: Bool = false,
        safetySessionID: String? = nil,
        timeoutSeconds: TimeInterval = 30,
        rtspBatchAdvertised: Bool = false,
        startup: StartupConnection? = nil
    ) async -> StreamLaunchSnapshot? {
        if let safetySessionID, !SessionSafetyBinding.validID(safetySessionID) { return nil }
        let safetyQuery = safetySessionID.map { "&auroraSafetySession=\($0)" } ?? ""
        let resolvedAppId = appId > 0 ? appId : AuroraDevice.desktopAppID
        var riKey = Data(count: 16)
        _ = riKey.withUnsafeMutableBytes { SecRandomCopyBytes(kSecRandomDefault, 16, $0.baseAddress!) }
        let riKeyHex = riKey.map { String(format: "%02x", $0) }.joined()
        let riKeyId = Int32.random(in: 1...Int32.max)
        var riIv = Data(count: 16)
        var idBe = riKeyId.bigEndian
        withUnsafeBytes(of: &idBe) { riIv.replaceSubrange(0..<4, with: $0) }

        guard let fields = launchFields(width: width, height: height, fps: fps, hdrEnabled: hdrEnabled,
                                        yuv444Enabled: yuv444Enabled, muteHostSpeakers: muteHostSpeakers,
                                        surround51: surround51) else { return nil }
        let query = "appid=\(resolvedAppId)\(fields)" +
            "&rikey=\(riKeyHex)&rikeyid=\(riKeyId)" +
            safetyQuery + launchExtensions(core: AuroraNativeBridge.shared.launchQueryParameters(),
                                           advertised: rtspBatchAdvertised)

        guard let respData = await sendPinnedControl(
            host: host,
            httpsPort: httpsPort,
            certSha256Hex: certSha256Hex,
            path: resume ? "resume" : "launch",
            query: query,
            method: "GET",
            timeoutSeconds: timeoutSeconds,
            includeUniqueId: true, startup: startup
        ), let xml = String(data: respData, encoding: .utf8) else {
            return nil
        }
        final class LaunchXML: NSObject, XMLParserDelegate {
            var reply = aurora_launch_reply_t()
            var status = ""
            var depth = 0
            var text = ""

            func parser(_ parser: XMLParser, didStartElement name: String, namespaceURI: String?,
                        qualifiedName: String?, attributes: [String: String]) {
                depth += 1
                guard depth <= 2, (namespaceURI ?? "").isEmpty,
                      depth != 1 || name == "root" else { parser.abortParsing(); return }
                if depth == 1 { status = attributes["status_code"] ?? "" }
                text = ""
            }

            func parser(_ parser: XMLParser, foundCharacters string: String) {
                if depth == 2 { text += string }
            }

            func parser(_ parser: XMLParser, foundCDATA data: Data) {
                if depth == 2 { text += String(decoding: data, as: UTF8.self) }
            }

            func parser(_ parser: XMLParser, didEndElement name: String, namespaceURI: String?,
                        qualifiedName: String?) {
                if depth == 2 { aurora_launch_child(&reply, name, text) }
                depth -= 1
            }
        }
        guard !xml.contains("<!DOCTYPE") else { return nil }
        let parser = XMLParser(data: respData)
        let response = LaunchXML()
        parser.shouldProcessNamespaces = true
        parser.delegate = response
        guard parser.parse(), parser.parserError == nil, response.depth == 0,
              let url0 = withUnsafePointer(to: &response.reply, { reply in
                  aurora_launch_url(reply, response.status, resume).map { String(cString: $0) }
              }) else {
            if let code = Int32(response.status), code != 200 {
                AuroraMobileLog.shared.record("stream.launch", .failed("host_status"),
                                              .init("stage", resume ? "resume" : "launch"), .init("code", code))
            }
            return nil
        }
        return StreamLaunchSnapshot(sessionUrl0: url0, riKey16: riKey, riIv16: riIv,
                                    safetySessionID: safetySessionID, resolvedAppID: resolvedAppId)
    }

    static func sendDisplayQuery(host: String, certificate: String,
                                 command: DisplayInventory.Command) async -> DisplayInventory? {
        await displayExchange(command) { endpoint, parameters in
            await pinnedResponse(host: host, httpsPort: 48984, certSha256Hex: certificate,
                path: endpoint, query: parameters, method: "POST", body: nil, contentType: nil,
                timeoutSeconds: 6, includeUniqueId: false, responseLimit: displaySnapshotLimit)
        }
    }

    private static let displaySnapshotLimit = 32 * 1024

    static func displayExchange(
        _ command: DisplayInventory.Command,
        pinnedPost: (String, String) async -> (status: Int, data: Data)?
    ) async -> DisplayInventory? {
        // Only the shared builder can supply the legacy create query.
        guard !Task.isCancelled, let request = command.requestFields(),
              var reply = await pinnedPost(request.path, request.query) else { return nil }
        defer {
            if !Task.isCancelled, !(200...299).contains(reply.status) {
                AuroraMobileLog.shared.record("display.http", .failed("http_status"),
                                              .display(command), .init("code", reply.status))
            }
        }
        if case .configure(let plan) = command, plan.chroma != nil, [400, 404].contains(reply.status) {
            // Explicit protocol rejection is terminal. Never retry without chroma.
            guard !Task.isCancelled, reply.data.count <= displaySnapshotLimit,
                  let result = DisplayInventory.parse(reply.data), result.rejected else { return nil }
            return result
        }
        if reply.status == 404 {
            guard !Task.isCancelled, !request.legacy.isEmpty,
                  let legacy = DisplayInventory.Command.list.requestFields(),
                  let fallback = await pinnedPost(legacy.path, request.legacy) else { return nil }
            reply = fallback
        }
        guard !Task.isCancelled, [200, 202, 409, 503].contains(reply.status),
              !reply.data.isEmpty, reply.data.count <= displaySnapshotLimit,
              !reply.data.contains(0) else { return nil }
        return DisplayInventory.parse(reply.data)
    }

    public static func sendPinnedControl(
        host: String,
        httpsPort: Int = 48984,
        certSha256Hex: String,
        path: String,
        query: String,
        method: String = "POST",
        body: Data? = nil,
        contentType: String? = nil,
        timeoutSeconds: TimeInterval = 6.0,
        includeUniqueId: Bool = false, startup: StartupConnection? = nil
    ) async -> Data? {
        guard let (code, data, _) = await pinnedHTTP(host: host, httpsPort: httpsPort,
            certSha256Hex: certSha256Hex, path: path, query: query, method: method, body: body,
            contentType: contentType, timeoutSeconds: timeoutSeconds, includeUniqueId: includeUniqueId, startup: startup) else { return nil }
        guard (200...299).contains(code) else {
            AuroraMobileLog.shared.controlFailure(endpoint: path, httpStatus: code)
            return nil
        }
        if path == "aurora-privacy-appearance", method == "POST",
           aurora_privacy_save_result(Int32(code), nil, data.count) != Int32(AURORA_PRIVACY_SAVED) {
            return nil
        }
        return data
    }

    static func privacyRequest(host: String, certificate: String, action: Int32) async -> Int32 {
        guard let wire = aurora_privacy_action(action) else { return Int32(AURORA_PRIVACY_INVALID) }
        let reply = await pinnedHTTP(host: host, httpsPort: 48984, certSha256Hex: certificate,
            path: "aurora-session-privacy", query: "action=\(String(cString: wire))",
            method: "POST", body: nil, contentType: nil,
            timeoutSeconds: 6, includeUniqueId: false, responseLimit: 32)
        return privacyReply(action: action, status: reply?.status ?? -1, data: reply?.data ?? Data(),
                            apply: reply?.apply)
    }

    static func privacyReply(action: Int32, status: Int, data: Data, apply: String?) -> Int32 {
        if action == Int32(AURORA_PRIVACY_WRITE_IMAGE) {
            return (apply ?? "").utf8CString.withUnsafeBufferPointer {
                aurora_privacy_http_save(Int32(status), data.count, $0.baseAddress, $0.count - 1)
            }
        }
        return data.withUnsafeBytes { (bytes: UnsafeRawBufferPointer) in
            aurora_privacy_http_mode(Int32(status), bytes.bindMemory(to: CChar.self).baseAddress,
                                     bytes.count, action == Int32(AURORA_PRIVACY_STATUS))
        }
    }

    private static func pinnedResponse(
        host: String, httpsPort: Int, certSha256Hex: String, path: String, query: String,
        method: String, body: Data?, contentType: String?, timeoutSeconds: TimeInterval,
        includeUniqueId: Bool, responseLimit: Int? = nil
    ) async -> (status: Int, data: Data)? {
        guard let result = await pinnedHTTP(host: host, httpsPort: httpsPort, certSha256Hex: certSha256Hex,
            path: path, query: query, method: method, body: body, contentType: contentType,
            timeoutSeconds: timeoutSeconds, includeUniqueId: includeUniqueId, responseLimit: responseLimit)
        else { return nil }
        return (result.status, result.data)
    }

    static func wallpaper(host: String, binding: CompanionBinding, query: String) async -> (status: Int, data: Data)? {
        guard !Task.isCancelled, let identity = try? AuroraClientIdentity.existing() else { return nil }
        let timeout = Double(AURORA_WALLPAPER_TIMEOUT_MS) / 1000
        let start = ProcessInfo.processInfo.systemUptime
        guard let info = await pinnedHTTP(host: host, httpsPort: 48984, certSha256Hex: binding.pin,
            path: "serverinfo", query: "", method: "GET", body: nil, contentType: nil,
            timeoutSeconds: timeout, includeUniqueId: true, responseLimit: Int(AURORA_SERVERINFO_MAX_BYTES),
            client: identity) else { return nil }
        guard info.status == 200 else {
            // A server error is not evidence that the client needs another grant.
            return (info.status == 204 ? 502 : info.status, Data())
        }
        guard parsePairedServerInfo(info.data, host: host, expectedUUID: binding.hostUUID, rtt: 0) != nil
        else { return nil }
        let remaining = timeout - (ProcessInfo.processInfo.systemUptime - start)
        // Pairing was verified. A transfer timeout does not require another grant.
        guard remaining > 0, let reply = await pinnedHTTP(host: host, httpsPort: 48984, certSha256Hex: binding.pin,
            path: "aurora-wallpaper", query: query, method: "GET", body: nil, contentType: nil,
            timeoutSeconds: remaining, includeUniqueId: false, responseLimit: Int(AURORA_WALLPAPER_MAX_BYTES),
            client: identity) else { return (408, Data()) }
        return (reply.status, reply.data)
    }

    static func pinnedConfiguration(_ timeoutSeconds: TimeInterval) -> URLSessionConfiguration {
        let configuration = URLSessionConfiguration.ephemeral
        configuration.timeoutIntervalForResource = timeoutSeconds
        configuration.tlsMinimumSupportedProtocolVersion = .TLSv12
        configuration.urlCredentialStorage = nil
        configuration.urlCache = nil
        configuration.httpCookieStorage = nil
        configuration.connectionProxyDictionary = [:]
        return configuration
    }

    static func postWindowsSecurity(_ request: WindowsSecurityRequest) async -> WindowsSecurityRequest.Reply {
        guard !Task.isCancelled, await request.current(),
              let client = try? AuroraClientIdentity.existing() else { return .unconfirmed }
        let binding = request.binding
        guard let response = await pinnedHTTP(host: binding.host, httpsPort: binding.port,
            certSha256Hex: binding.scope.fingerprint, path: request.path, query: request.query,
            method: request.method, body: request.body, contentType: nil, timeoutSeconds: 4,
            includeUniqueId: false, responseLimit: 64, client: client, manualRequest: request)
        else { return .unconfirmed }
        return .parse(status: response.status, body: response.data)
    }

    static func postAppearance(host: String, certificate: String, request: AppearanceRequest) async -> AppearanceReply? {
        await pinnedHTTP(host: host, httpsPort: 48984, certSha256Hex: certificate,
            path: "aurora-privacy-appearance", query: request.query, method: "POST",
            body: request.png, contentType: request.png == nil ? nil : "image/png",
            timeoutSeconds: 10, includeUniqueId: false, responseLimit: 32, privacyDigest: request.digest)
    }

    private static func pinnedHTTP(
        host: String, httpsPort: Int, certSha256Hex: String, path: String, query: String,
        method: String, body: Data?, contentType: String?, timeoutSeconds: TimeInterval,
        includeUniqueId: Bool, responseLimit: Int? = nil, client: AuroraClientIdentity? = nil,
        startup: StartupConnection? = nil, manualRequest: WindowsSecurityRequest? = nil,
        privacyDigest: String? = nil
    ) async -> (status: Int, data: Data, apply: String?)? {
        guard !Task.isCancelled, let pin = AuroraHostPin(certSha256Hex),
              let port = UInt16(exactly: httpsPort), port > 0 else { return nil }
        let delegate: AuroraProtocolService
        let session: URLSession
        if let startup {
            guard startup.host == host, startup.port == port, startup.delegate.pin == pin,
                  !startup.delegate.trustRejected,
                  client == nil || client?.certificateDER == startup.client.certificateDER else { return nil }
            delegate = startup.delegate
            session = startup.session
        } else {
            guard let identity = try? (client ?? AuroraClientIdentity.loadOrCreate()).identity,
                  let route = AuroraTLSRoute.open(host: host, port: port) else { return nil }
            delegate = AuroraProtocolService(pin: pin, identity: identity, endpoint: route)
            session = URLSession(configuration: pinnedConfiguration(timeoutSeconds), delegate: delegate, delegateQueue: nil)
        }
        let route = delegate.endpoint
        defer {
            if startup == nil {
                session.invalidateAndCancel()
                route.close()
            }
        }
        // A shared session has the longer launch resource budget. Bound the
        // entire probe even when response bytes keep resetting the idle timer.
        let deadline: Task<Void, Never>? = startup != nil && path == "serverinfo" ? Task {
            do { try await Task.sleep(for: .seconds(timeoutSeconds)) } catch { return }
            if !Task.isCancelled { session.invalidateAndCancel() }
        } : nil
        defer { deadline?.cancel() }
        let formatted = route.host.contains(":") ? "[\(route.host)]" : route.host
        let uid = UserDefaults.standard.string(forKey: "aurora.client.uniqueid") ?? {
            let fresh = (0..<8).map { _ in String(format: "%02X", UInt8.random(in: 0...255)) }.joined()
            UserDefaults.standard.set(fresh, forKey: "aurora.client.uniqueid")
            return fresh
        }()
        let fullQuery: String
        if !includeUniqueId {
            fullQuery = query
        } else if query.isEmpty {
            fullQuery = "uniqueid=\(uid)&uuid=\(UUID().uuidString)"
        } else {
            fullQuery = "\(query)&uniqueid=\(uid)&uuid=\(UUID().uuidString)"
        }
        let base = "https://\(formatted):\(route.port)/\(path)"
        guard let url = URL(string: fullQuery.isEmpty ? base : "\(base)?\(fullQuery)") else { return nil }
        var req = URLRequest(url: url)
        req.httpMethod = method
        req.timeoutInterval = timeoutSeconds
        req.httpBody = body
        if let privacyDigest {
            req.setValue(privacyDigest, forHTTPHeaderField: "X-Aurora-Privacy-Sha256")
        }
        if let contentType {
            req.setValue(contentType, forHTTPHeaderField: "Content-Type")
        }
        // Route creation and identity lookup may have outlived the original gesture.
        if let manualRequest {
            guard await manualRequest.current() else { return nil }
        }
        guard !Task.isCancelled else { return nil }
        do {
            if let responseLimit {
                let (bytes, response) = try await session.bytes(for: req)
                guard delegate.authenticated, response.url == url,
                      let http = response as? HTTPURLResponse else { return nil }
                let code = http.statusCode
                if manualRequest != nil {
                    guard code == 200, WindowsSecurityRequest.acceptsContentType(
                        http.value(forHTTPHeaderField: "Content-Type")) else { return (code, Data(), nil) }
                }
                if path == "aurora-session-privacy" || path == "aurora-privacy-appearance" {
                    // A pinned missing endpoint needs no body. Never accept a nonempty 204.
                    if code == 404 { return (code, Data(), nil) }
                    if code == 409 && path == "aurora-privacy-appearance" { return (code, Data(), nil) }
                    if code == 204, let length = http.value(forHTTPHeaderField: "Content-Length"),
                       Int(length) != 0 { return nil }
                }
                guard response.expectedContentLength <= Int64(responseLimit) else { return nil }
                var data = Data()
                for try await byte in bytes {
                    guard data.count < responseLimit, !Task.isCancelled else { return nil }
                    data.append(byte)
                }
                return (code, data, http.value(forHTTPHeaderField: "X-Aurora-Privacy-Apply"))
            }
            let (data, response) = try await session.data(for: req)
            guard delegate.authenticated, response.url == url,
                  let code = (response as? HTTPURLResponse)?.statusCode else { return nil }
            return (code, data, nil)
        } catch {
            if !Task.isCancelled, let failure = error as? URLError {
                AuroraMobileLog.shared.controlFailure(endpoint: path, error: failure)
            }
            return nil
        }
    }

    public static func extractTag(xml: String, tag: String) -> String? {
        guard let openRange = xml.range(of: "<\(tag)>"),
              let closeRange = xml.range(of: "</\(tag)>", range: openRange.upperBound..<xml.endIndex) else {
            return nil
        }
        return String(xml[openRange.upperBound..<closeRange.lowerBound]).trimmingCharacters(in: .whitespacesAndNewlines)
    }
}
