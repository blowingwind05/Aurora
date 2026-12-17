// SPDX-License-Identifier: GPL-3.0-only
import AVFoundation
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
        (false, VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC))
    }

    private func prepareHaptics() {
        #if canImport(CoreHaptics)
        guard CHHapticEngine.capabilitiesForHardware().supportsHaptics else { return }
        hapticEngine = try? CHHapticEngine()
        try? hapticEngine?.start()
        #endif
    }

    public func startMoonlightStream(
        address: String,
        rtspUrl: String,
        appVersion: String = "7.1.431.-1",
        serverCodecSupport: Int32 = 0x30301,
        relayBasePort: UInt16 = 0,
        width: Int32,
        height: Int32,
        fps: Int32,
        bitrateKbps: Int32,
        codecPref: UInt8 = 0,
        hdrEnabled: Bool = false,
        yuv444Enabled: Bool = false,
        surround51: Bool = false,
        watchOnly: Bool = false,
        riAesKey16: Data,
        riAesIv16: Data
    ) {
        self.watchOnly = watchOnly
        streamAudio.beginSession(watchOnly: watchOnly)
        video.begin()
        let mask = AuroraVideoCodec.mask(preference: codecPref, hdr: hdrEnabled,
                                         hevc: Self.detectHardwareCodecs().hevc)

        DispatchQueue.global(qos: .userInteractive).async { [weak self] in
            guard let self else { return }
            _ = AuroraNativeBridge.shared.startMoonlightSession(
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
                hdrEnabled: mask & 0x0200 != 0,
                yuv444Enabled: false,
                surround51: surround51,
                remoteStream: relayBasePort > 0,
                riAesKey16: riAesKey16,
                riAesIv16: riAesIv16,
                delegate: self
            )
        }
    }

    public func setAudioMuted(_ muted: Bool) {
        streamAudio.setMuted(muted)
    }

    public func setStreamVolume(_ percent: Int) {
        streamAudio.setVolume(percent)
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
        video.setup(format: videoFormat, fps: fps)
    }

    public func onVideoFrame(
        annexB: Data,
        frameNumber: Int32,
        isIdr: Bool,
        ptsMs: UInt64,
        hostLatencyTenthMs: UInt16,
        hdrActive: Bool
    ) -> Int32 {
        video.submit(annexB, number: frameNumber, isIDR: isIdr, ptsMs: ptsMs)
    }

    public func onAudioSetup(sampleRate: Int32, channels: Int32, samplesPerFrame: Int32, opusHead19: Data) {
        streamAudio.configure(sampleRate: sampleRate, channels: channels,
                              samplesPerFrame: samplesPerFrame, opusHead: opusHead19)
    }

    public func onAudioPacket(opusPayload: Data) {
        streamAudio.submit(opusPayload)
    }

    public func onStageStatus(stage: Int32, errorCode: Int32, stageName: String) {}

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

    public func onHdrMode(enabled: Bool) {}

    public func onMotionState(controllerNumber: UInt16, motionType: UInt8, rateHz: UInt16) {
        updateMotionUpdates(shouldRun: rateHz > 0 || gyroEnabled)
    }

    // MARK: - Tear-Free Display Switch Barrier & Input Dispatch

    public func armDisplayBarrier(generation: UInt32, firstFrame: UInt32) {
        video.arm(generation: generation, firstFrame: firstFrame)
    }

    public func sendRelativeMouse(dx: Int16, dy: Int16) {
        guard !watchOnly, dx != 0 || dy != 0 else { return }
        _ = AuroraNativeBridge.shared.sendMouseMove(dx: dx, dy: dy)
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

    public func sendVirtualKey(vkCode: Int16, pressed: Bool, modifiers: Int8 = 0) {
        guard !watchOnly else { return }
        _ = AuroraNativeBridge.shared.sendKey(vkCode: vkCode, pressed: pressed, modifiers: modifiers)
    }

    public func sendUtf8Text(_ text: String) {
        guard !watchOnly, !text.isEmpty else { return }
        _ = AuroraNativeBridge.shared.sendUtf8(text)
    }

    public func sendGamepadState(
        buttonFlags: Int32,
        leftTrigger: UInt8,
        rightTrigger: UInt8,
        lx: Int16,
        ly: Int16,
        rx: Int16,
        ry: Int16
    ) {
        guard !watchOnly else { return }
        _ = AuroraNativeBridge.shared.sendGamepad(
            buttonFlags: buttonFlags,
            leftTrigger: leftTrigger,
            rightTrigger: rightTrigger,
            lx: lx,
            ly: ly,
            rx: rx,
            ry: ry
        )
    }

    public func stopSession() {
        streamAudio.stop()
        updateMotionUpdates(shouldRun: false)
        video.stop()
        AuroraNativeBridge.shared.stopMoonlightSession()
    }
}

/// One ephemeral control session per request, with a paired client and a pinned PC.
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
    private var verified = false
    private var presented = false

    private init(pin: AuroraHostPin, identity: SecIdentity, endpoint: AuroraTLSRoute) {
        self.pin = pin
        self.identity = identity
        self.endpoint = endpoint
    }

    private var authenticated: Bool {
        lock.lock()
        defer { lock.unlock() }
        return verified && presented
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
            completionHandler(.cancelAuthenticationChallenge, nil)
            return
        }
        switch space.authenticationMethod {
        case NSURLAuthenticationMethodServerTrust:
            guard let trust = space.serverTrust, pin.verify(trust) else {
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

    public struct ServerInfo: Sendable {
        public let uniqueId: String
        public let hostname: String
        public let rttMs: Int
        public let appVersion: String
        public let codecSupport: Int32
        public let mac: String?
    }

    public static func probeServerInfo(host: String, port: Int = 48984, certSha256Hex: String,
                                       expectedUUID: String? = nil) async -> ServerInfo? {
        let start = DispatchTime.now().uptimeNanoseconds
        guard let data = await sendPinnedControl(host: host, httpsPort: port, certSha256Hex: certSha256Hex,
            path: "serverinfo", query: "", method: "GET", timeoutSeconds: 4, includeUniqueId: true) else { return nil }
        let rtt = max(1, Int((DispatchTime.now().uptimeNanoseconds - start) / 1_000_000))
        return parsePairedServerInfo(data, host: host, expectedUUID: expectedUUID, rtt: rtt)
    }

    static func parsePairedServerInfo(_ data: Data, host: String, expectedUUID: String?, rtt: Int) -> ServerInfo? {
        guard data.count <= 1024 * 1024, let xml = String(data: data, encoding: .utf8),
              !xml.contains("<!DOCTYPE") else { return nil }
        let parser = XMLParser(data: data)
        let response = PairedServerResponse()
        parser.shouldResolveExternalEntities = false
        parser.delegate = response
        guard parser.parse(), response.valid, response.fields["PairStatus"] == "1",
              let uid = response.fields["uniqueid"], UUID(uuidString: uid) != nil,
              expectedUUID == nil || uid.lowercased() == expectedUUID?.lowercased() else { return nil }
        return ServerInfo(uniqueId: uid.lowercased(), hostname: response.fields["hostname"] ?? host,
                          rttMs: rtt, appVersion: response.fields["appversion"] ?? "7.1.431.-1",
                          codecSupport: Int32(response.fields["ServerCodecModeSupport"] ?? "") ?? 1,
                          mac: response.fields["mac"])
    }

    // Only accept a single, direct child for each identity field. In particular a comment,
    // nested tag or duplicate PairStatus cannot establish a paired connection.
    private final class PairedServerResponse: NSObject, XMLParserDelegate {
        var fields = [String: String]()
        var valid = true
        private var depth = 0
        private var text = ""
        private let names: Set<String> = ["PairStatus", "uniqueid", "hostname", "appversion",
                                          "ServerCodecModeSupport", "mac"]
        private var reading: String?

        func parser(_ parser: XMLParser, didStartElement elementName: String, namespaceURI: String?,
                    qualifiedName: String?, attributes attributeDict: [String: String]) {
            depth += 1
            if depth == 1 {
                valid = elementName == "root" && attributeDict["status_code"] == "200"
            } else if depth == 2 && names.contains(elementName) {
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

        func parser(_ parser: XMLParser, didEndElement elementName: String, namespaceURI: String?,
                    qualifiedName: String?) {
            if depth == 2 && reading == elementName {
                fields[elementName] = text.trimmingCharacters(in: .whitespacesAndNewlines)
                reading = nil
            }
            depth -= 1
        }
    }

    public static func queryAppList(
        host: String,
        httpsPort: Int = 48984,
        certSha256Hex: String
    ) async -> [(id: Int, title: String, isDesktop: Bool, hdrSupported: Bool)] {
        guard let data = await sendPinnedControl(
            host: host,
            httpsPort: httpsPort,
            certSha256Hex: certSha256Hex,
            path: "applist",
            query: "",
            method: "GET",
            includeUniqueId: true
        ), let xml = String(data: data, encoding: .utf8) else {
            return []
        }
        var results: [(Int, String, Bool, Bool)] = []
        var searchRange = xml.startIndex..<xml.endIndex
        while let appStart = xml.range(of: "<App>", range: searchRange),
              let appEnd = xml.range(of: "</App>", range: appStart.upperBound..<xml.endIndex) {
            let chunk = String(xml[appStart.upperBound..<appEnd.lowerBound])
            if let idStr = extractTag(xml: chunk, tag: "ID"),
               let idVal = Int(idStr),
               let title = extractTag(xml: chunk, tag: "AppTitle") {
                let hdr = extractTag(xml: chunk, tag: "IsHdrSupported") == "1"
                let isDesk = title.caseInsensitiveCompare("Desktop") == .orderedSame
                results.append((idVal, title, isDesk, hdr))
            }
            searchRange = appEnd.upperBound..<xml.endIndex
        }
        return results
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
        safetySessionID: String? = nil
    ) async -> StreamLaunchSnapshot? {
        if let safetySessionID, !SessionSafetyBinding.validID(safetySessionID) { return nil }
        let safetyQuery = safetySessionID.map { "&auroraSafetySession=\($0)" } ?? ""
        var resolvedAppId = appId
        if resolvedAppId <= 0 {
            let apps = await queryAppList(host: host, httpsPort: httpsPort, certSha256Hex: certSha256Hex)
            resolvedAppId = (apps.first(where: \.isDesktop) ?? apps.first)?.id ?? 1
        }

        var riKey = Data(count: 16)
        _ = riKey.withUnsafeMutableBytes { SecRandomCopyBytes(kSecRandomDefault, 16, $0.baseAddress!) }
        let riKeyHex = riKey.map { String(format: "%02x", $0) }.joined()
        let riKeyId = Int32.random(in: 1...Int32.max)
        var riIv = Data(count: 16)
        var idBe = riKeyId.bigEndian
        withUnsafeBytes(of: &idBe) { riIv.replaceSubrange(0..<4, with: $0) }

        let surroundInfo = surround51 ? 0x003F0006 : 0x00030002
        let hdrParams = hdrEnabled
            ? "&hdrMode=1&clientHdrCapVersion=0&clientHdrCapSupportedFlagsInUint32=0&clientHdrCapMetaDataId=NV_STATIC_METADATA_TYPE_1&clientHdrCapDisplayData=0x0x0x0x0x0x0x0x0x0x0"
            : "&hdrMode=0"
        let query = "appid=\(resolvedAppId)&mode=\(width)x\(height)x\(fps)&additionalStates=1&sops=0" +
            "&rikey=\(riKeyHex)&rikeyid=\(riKeyId)&localAudioPlayMode=\(muteHostSpeakers ? 0 : 1)&surroundAudioInfo=\(surroundInfo)" +
            hdrParams + "&chromaSamplingType=\(yuv444Enabled ? 1 : 0)&auroraClientCursor=1&auroraDisplaySwitch=1" +
            safetyQuery + AuroraNativeBridge.shared.launchQueryParameters()

        guard let respData = await sendPinnedControl(
            host: host,
            httpsPort: httpsPort,
            certSha256Hex: certSha256Hex,
            path: resume ? "resume" : "launch",
            query: query,
            method: "GET",
            timeoutSeconds: 30.0,
            includeUniqueId: true
        ), let xml = String(data: respData, encoding: .utf8) else {
            return nil
        }
        guard extractTag(xml: xml, tag: "gamesession") == "1" || extractTag(xml: xml, tag: "resume") == "1" else {
            return nil
        }
        guard let url0 = extractTag(xml: xml, tag: "sessionUrl0"), url0.hasPrefix("rtspenc://") else { return nil }
        return StreamLaunchSnapshot(sessionUrl0: url0, riKey16: riKey, riIv16: riIv,
                                    safetySessionID: safetySessionID, resolvedAppID: resolvedAppId)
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
        includeUniqueId: Bool = false
    ) async -> Data? {
        guard !Task.isCancelled, let pin = AuroraHostPin(certSha256Hex),
              let port = UInt16(exactly: httpsPort), port > 0,
              let identity = try? AuroraClientIdentity.loadOrCreate().identity,
              let route = AuroraTLSRoute.open(host: host, port: port) else { return nil }
        defer { route.close() }
        let delegate = AuroraProtocolService(pin: pin, identity: identity, endpoint: route)
        let configuration = URLSessionConfiguration.ephemeral
        configuration.tlsMinimumSupportedProtocolVersion = .TLSv12
        configuration.urlCredentialStorage = nil
        configuration.urlCache = nil
        configuration.httpCookieStorage = nil
        configuration.connectionProxyDictionary = [:]
        let session = URLSession(configuration: configuration, delegate: delegate, delegateQueue: nil)
        defer { session.invalidateAndCancel() }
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
        if let contentType {
            req.setValue(contentType, forHTTPHeaderField: "Content-Type")
        }
        guard !Task.isCancelled, let (data, resp) = try? await session.data(for: req),
              delegate.authenticated, resp.url == url,
              let code = (resp as? HTTPURLResponse)?.statusCode,
              (200...299).contains(code) else {
            return nil
        }
        return data
    }

    public static func extractTag(xml: String, tag: String) -> String? {
        guard let openRange = xml.range(of: "<\(tag)>"),
              let closeRange = xml.range(of: "</\(tag)>", range: openRange.upperBound..<xml.endIndex) else {
            return nil
        }
        return String(xml[openRange.upperBound..<closeRange.lowerBound]).trimmingCharacters(in: .whitespacesAndNewlines)
    }
}
