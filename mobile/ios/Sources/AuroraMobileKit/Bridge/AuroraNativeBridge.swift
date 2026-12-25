// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import Darwin
import Foundation
import CoreGraphics

public struct DecodedPresencePacket: Equatable, Sendable {
    public let uuid: String
    public let platform: String
    public let hosting: Bool
    public let name: String
    public internal(set) var wallpaperRevision = ""

    var withoutWallpaper: Self {
        var value = self
        value.wallpaperRevision = ""
        return value
    }
}

public protocol AuroraMoonlightSessionDelegate: AnyObject {
    func onVideoSetup(videoFormat: Int32, width: Int32, height: Int32, fps: Int32)
    func onVideoFrame(annexB: Data, frameNumber: Int32, isIdr: Bool, ptsMs: UInt64, hostLatencyTenthMs: UInt16, hdrActive: Bool, videoFormat: UInt32) -> Int32
    func onAudioSetup(sampleRate: Int32, channels: Int32, samplesPerFrame: Int32, opusHead19: Data)
    func onAudioPacket(opusPayload: Data)
    func onStageStatus(stage: Int32, errorCode: Int32, stageName: String)
    func onStreamTerminated()
    func onStreamTerminated(error: Int32)
    func onRumble(controllerNumber: UInt16, lowFreq: UInt16, highFreq: UInt16)
    func onHdrMode(enabled: Bool)
    func onMotionState(controllerNumber: UInt16, motionType: UInt8, rateHz: UInt16)
}

public extension AuroraMoonlightSessionDelegate {
    func onStreamTerminated() {}
    func onStreamTerminated(error: Int32) { onStreamTerminated() }
}

// Moonlight owns process-wide state. Only interrupt may run concurrently
// with start. Never wait for teardown on the main or callback thread.
final class MoonlightLifecycle: @unchecked Sendable {
    private let queue = DispatchQueue(label: "Aurora.moonlight.lifecycle", qos: .userInitiated)
    private let lock = NSLock()
    private let interrupt: @Sendable () -> Void
    private let teardown: @Sendable () -> Void
    private var serial: UInt = 0
    private var wanted: UInt?
    private var starting: UInt?
    private var running = false // serial queue only

    init(interrupt: @escaping @Sendable () -> Void, teardown: @escaping @Sendable () -> Void) {
        self.interrupt = interrupt
        self.teardown = teardown
    }

    // Make validation and callback delivery atomic with respect to stop.
    func withCurrent<T>(_ cookie: UInt, _ body: () -> T?) -> T? {
        lock.withLock { wanted == cookie ? body() : nil }
    }

    private func cancelLocked() {
        guard let old = wanted else { return }
        wanted = nil
        if starting == old { interruptLocked(old) }
    }

    private func interruptLocked(_ cookie: UInt) {
        interrupt()
        // LiStartConnection resets the interruption flag during initialization.
        DispatchQueue.global(qos: .userInitiated).asyncAfter(deadline: .now() + .milliseconds(50)) { [weak self] in
            guard let self else { return }
            self.lock.withLock {
                if self.starting == cookie { self.interruptLocked(cookie) }
            }
        }
    }

    private func cleanUp() {
        if running {
            teardown()
            running = false
        }
    }

    @discardableResult
    func start(_ operation: @escaping @Sendable (UInt) -> Int32,
               completion: @escaping @Sendable (Int32) -> Void) -> UInt {
        lock.withLock {
            cancelLocked()
            serial += 1
            let cookie = serial
            wanted = cookie
            queue.async {
                self.cleanUp()
                guard self.withCurrent(cookie, { self.starting = cookie; return true }) == true else { return }
                let result = operation(cookie)
                // LiStartConnection unwinds a failed start itself.
                self.running = result == 0
                self.lock.withLock {
                    self.starting = nil
                    guard self.wanted == cookie else { return }
                    if result != 0 { self.wanted = nil }
                    completion(result)
                }
            }
            return cookie
        }
    }

    func stop(_ cookie: UInt) {
        lock.withLock {
            guard wanted == cookie else { return }
            cancelLocked()
            queue.async { self.cleanUp() }
        }
    }

    func drain() async {
        await withCheckedContinuation { continuation in
            queue.async { continuation.resume() }
        }
    }
}

/// Swift wrapper around shared C17 `AuroraCoreC` (`mobile/core` + `moonlight-common-c` + `enet`)
/// and dynamic bridge to embedded userspace Go `AuroraTailnet`.
public final class AuroraNativeBridge: @unchecked Sendable {

    public static let shared = AuroraNativeBridge()

    private let lock = NSLock()
    private var touchpadState = aurora_touchpad_state_t()
    private var tailnetInitialized = false
    let playback = MoonlightLifecycle(interrupt: { aurora_ml_interrupt_session() },
                                      teardown: { aurora_ml_stop_session() })
    fileprivate weak var sessionDelegate: AuroraMoonlightSessionDelegate?

    private typealias FnInit = @convention(c) (UnsafePointer<CChar>?, UnsafePointer<CChar>?) -> UnsafeMutablePointer<CChar>?
    private typealias FnCall = @convention(c) (UnsafePointer<CChar>?) -> UnsafeMutablePointer<CChar>?
    private typealias FnShutdown = @convention(c) () -> Void
    private typealias FnFree = @convention(c) (UnsafeMutablePointer<CChar>?) -> Void

    private var fnInit: FnInit?
    private var fnCall: FnCall?
    private var fnShutdown: FnShutdown?
    private var fnFree: FnFree?

    public init() {
        aurora_touchpad_init(&touchpadState, 1.35)
        bindEmbeddedTailnetSymbols()
    }

    private func bindEmbeddedTailnetSymbols() {
        let rtldDefault = UnsafeMutableRawPointer(bitPattern: -2)
        guard let pInit = dlsym(rtldDefault, "AuroraTailnetInit"),
              let pCall = dlsym(rtldDefault, "AuroraTailnetCall"),
              let pShutdown = dlsym(rtldDefault, "AuroraTailnetShutdown"),
              let pFree = dlsym(rtldDefault, "AuroraTailnetFreeString") else {
            return
        }
        fnInit = unsafeBitCast(pInit, to: FnInit.self)
        fnCall = unsafeBitCast(pCall, to: FnCall.self)
        fnShutdown = unsafeBitCast(pShutdown, to: FnShutdown.self)
        fnFree = unsafeBitCast(pFree, to: FnFree.self)
    }

    public var isEmbeddedTailnetLinked: Bool {
        fnInit != nil && fnCall != nil
    }

    public func tailnetInit(rootDir: String, deviceModel: String) -> Bool {
        lock.lock()
        defer { lock.unlock() }
        if tailnetInitialized { return true }
        guard let initFn = fnInit, let freeFn = fnFree else { return false }
        let resPtr = rootDir.withCString { rPtr in
            deviceModel.withCString { mPtr in
                initFn(rPtr, mPtr)
            }
        }
        guard let resPtr else { return false }
        let json = String(cString: resPtr)
        freeFn(resPtr)
        tailnetInitialized = json.contains("\"ok\":true")
        return tailnetInitialized
    }

    public func tailnetCall(requestJSON: String) -> String? {
        guard let callFn = fnCall, let freeFn = fnFree else { return nil }
        let ptr = requestJSON.withCString { callFn($0) }
        guard let ptr else { return nil }
        let out = String(cString: ptr)
        freeFn(ptr)
        return out
    }

    private struct Reply<Result: Decodable>: Decodable {
        let id: Int?
        let ok: Bool
        let result: Result?
    }

    func tailnetResult<Result: Decodable>(_ method: String, id: Int, params: [String: Any] = [:],
                                         as type: Result.Type) -> Result? {
        let request: [String: Any] = ["id": id, "method": method, "params": params]
        guard let data = try? JSONSerialization.data(withJSONObject: request),
              let raw = tailnetCall(requestJSON: String(decoding: data, as: UTF8.self)) else { return nil }
        return Self.decodeTailnetReply(raw, id: id, as: type)
    }

    static func decodeTailnetReply<Result: Decodable>(_ raw: String, id: Int, as type: Result.Type) -> Result? {
        guard let reply = try? JSONDecoder().decode(Reply<Result>.self, from: Data(raw.utf8)),
              reply.id == id, reply.ok else { return nil }
        return reply.result
    }

    // MARK: - Presence, Pairing Proof & WOL (`aurora_core`)

    public func encodePresenceRequest(nonce16: Data) -> Data? {
        guard nonce16.count == Int(AURORA_PRESENCE_NONCE_SIZE) else { return nil }
        var out = Data(count: Int(AURORA_PRESENCE_PACKET_SIZE))
        let ok = nonce16.withUnsafeBytes { nBuf in
            out.withUnsafeMutableBytes { oBuf in
                aurora_presence_encode_request(
                    nBuf.bindMemory(to: UInt8.self).baseAddress,
                    oBuf.bindMemory(to: UInt8.self).baseAddress
                )
            }
        }
        return ok ? out : nil
    }

    public func decodePresenceReply(
        replyPacket: Data,
        requestPacket: Data,
        localUuid: String,
        fallbackAddress: String
    ) -> DecodedPresencePacket? {
        guard replyPacket.count == Int(AURORA_PRESENCE_PACKET_SIZE),
              requestPacket.count == Int(AURORA_PRESENCE_PACKET_SIZE) else {
            return nil
        }
        var localBytes = [UInt8](repeating: 0, count: 16)
        _ = localUuid.withCString { aurora_uuid_parse($0, &localBytes) }

        var info = aurora_presence_info_t()
        let ok = replyPacket.withUnsafeBytes { rBuf in
            requestPacket.withUnsafeBytes { qBuf in
                fallbackAddress.withCString { fbPtr in
                    aurora_presence_decode_reply(
                        rBuf.bindMemory(to: UInt8.self).baseAddress,
                        replyPacket.count,
                        qBuf.bindMemory(to: UInt8.self).baseAddress,
                        &localBytes,
                        fbPtr,
                        &info
                    )
                }
            }
        }
        guard ok else { return nil }

        var uuidChars = [CChar](repeating: 0, count: 37)
        withUnsafeBytes(of: info.uuid_rfc4122) { raw in
            aurora_uuid_format(raw.bindMemory(to: UInt8.self).baseAddress, &uuidChars)
        }
        let uuidStr = String(cString: uuidChars)
        let platStr = String(cString: aurora_platform_name(info.platform))
        let nameStr = withUnsafePointer(to: &info.name) { ptr in
            ptr.withMemoryRebound(to: CChar.self, capacity: Int(AURORA_PRESENCE_NAME_MAX) + 1) {
                String(cString: $0)
            }
        }
        let revision = withUnsafeBytes(of: info.wallpaper_revision) { bytes -> String in
            let hex = bytes.prefix(16)
            guard bytes.count == 17, bytes.last == 0,
                  hex.allSatisfy({ (48...57).contains($0) || (97...102).contains($0) }) else { return "" }
            return String(decoding: hex, as: UTF8.self)
        }
        return DecodedPresencePacket(uuid: uuidStr, platform: platStr, hosting: info.hosting,
                                     name: nameStr, wallpaperRevision: revision)
    }

    public func buildClientProofTranscript(challenge96: Data, clientCertSha256: Data) -> Data? {
        guard challenge96.count == Int(AURORA_CHALLENGE_SIZE),
              clientCertSha256.count == Int(AURORA_SHA256_SIZE) else {
            return nil
        }
        var out = Data(count: Int(AURORA_TRANSCRIPT_SIZE))
        let ok = challenge96.withUnsafeBytes { cBuf in
            clientCertSha256.withUnsafeBytes { hBuf in
                out.withUnsafeMutableBytes { oBuf in
                    aurora_wire_client_proof(
                        cBuf.bindMemory(to: UInt8.self).baseAddress,
                        hBuf.bindMemory(to: UInt8.self).baseAddress,
                        oBuf.bindMemory(to: UInt8.self).baseAddress
                    )
                }
            }
        }
        return ok ? out : nil
    }

    public func buildWolMagicPacket(macString: String) -> Data? {
        var macBytes = [UInt8](repeating: 0, count: 6)
        let parsed = macString.withCString { aurora_wol_parse_mac($0, &macBytes) }
        guard parsed else { return nil }
        var pkt = Data(count: Int(AURORA_WOL_PACKET_SIZE))
        let built = pkt.withUnsafeMutableBytes { outBuf in
            aurora_wol_build_magic_packet(&macBytes, outBuf.bindMemory(to: UInt8.self).baseAddress)
        }
        return built ? pkt : nil
    }

    // MARK: - Viewport, Touchpad Physics & `vkplan` WASD Wheel

    public func computeViewport(
        stageSize: CGSize,
        remoteWidth: Int,
        remoteHeight: Int,
        zoomScale: CGFloat = 1.0,
        panOffset: CGSize = .zero
    ) -> CGRect {
        let vp = aurora_viewport_compute(
            Float(stageSize.width),
            Float(stageSize.height),
            Int32(remoteWidth),
            Int32(remoteHeight),
            Float(zoomScale),
            Float(panOffset.width),
            Float(panOffset.height)
        )
        return CGRect(x: CGFloat(vp.x), y: CGFloat(vp.y), width: CGFloat(vp.width), height: CGFloat(vp.height))
    }

    public func mapPointer(viewport: CGRect, point: CGPoint) -> (Float, Float) {
        let vp = aurora_viewport_t(x: Float(viewport.origin.x), y: Float(viewport.origin.y),
                                   width: Float(viewport.width), height: Float(viewport.height))
        let mapped = aurora_video_pointer_map(vp, Float(point.x), Float(point.y))
        return (mapped.u, mapped.v)
    }

    public func mapDirectTouch(viewport: CGRect, point: CGPoint) -> (inside: Bool, normX: UInt16, normY: UInt16) {
        var vp = aurora_viewport_t(
            x: Float(viewport.origin.x),
            y: Float(viewport.origin.y),
            width: Float(viewport.size.width),
            height: Float(viewport.size.height)
        )
        let res = aurora_touch_map_direct(&vp, Float(point.x), Float(point.y))
        return (res.inside_video, res.norm_x, res.norm_y)
    }

    public func resetTouchpad(sensitivity: Float = 1.35) {
        lock.lock()
        defer { lock.unlock() }
        aurora_touchpad_init(&touchpadState, sensitivity)
    }

    public func stepTouchpad(
        deltaPt: CGSize,
        dtMs: Float,
        remoteWidth: Int,
        stageWidthPt: CGFloat
    ) -> (dx: Int16, dy: Int16) {
        lock.lock()
        defer { lock.unlock() }
        let d = aurora_touchpad_step(
            &touchpadState,
            Float(deltaPt.width),
            Float(deltaPt.height),
            dtMs,
            Int32(remoteWidth),
            Float(stageWidthPt)
        )
        return (d.dx, d.dy)
    }

    public func scrollTouchpad(deltaPtY: CGFloat, naturalScroll: Bool = true) -> Int16 {
        lock.lock()
        defer { lock.unlock() }
        return aurora_touchpad_scroll(&touchpadState, Float(deltaPtY), naturalScroll)
    }

    public func resolveVkWheel(normDx: Float, normDy: Float, deadzone: Float = 0.18, sprintThreshold: Float = 1.15) -> UInt8 {
        UInt8(aurora_vk_wheel_resolve(normDx, normDy, deadzone, sprintThreshold) & 0xFF)
    }

    // MARK: - Moonlight Common-C Session & Input Bridge

    public func buildVideoFormatMask(
        codecPref: UInt8,
        hdr10: Bool,
        yuv444: Bool,
        hwAv1: Bool,
        hwHevc: Bool
    ) -> Int32 {
        aurora_ml_build_video_format_mask(aurora_codec_pref_t(rawValue: UInt32(codecPref)), hdr10, yuv444, hwAv1, hwHevc)
    }

    public func buildOpusHead(sampleRate: Int32, channelCount: Int32) -> Data {
        var head = Data(count: 19)
        _ = head.withUnsafeMutableBytes { buf in
            aurora_ml_build_opus_head(channelCount, sampleRate, buf.bindMemory(to: UInt8.self).baseAddress)
        }
        return head
    }

    public func launchQueryParameters() -> String {
        guard let core = aurora_ml_get_launch_query_params() else { return "" }
        return String(cString: core)
    }

    // Called exclusively from playback's serial worker.
    func startMoonlightSession(
        cookie: UInt,
        address: String,
        appVersion: String,
        rtspUrl: String,
        serverCodecSupport: Int32,
        relayBasePort: UInt16,
        width: Int32,
        height: Int32,
        fps: Int32,
        bitrateKbps: Int32,
        supportedFormats: Int32,
        hdrEnabled: Bool,
        yuv444Enabled: Bool,
        surround51: Bool,
        remoteStream: Bool,
        riAesKey16: Data,
        riAesIv16: Data,
        delegate: AuroraMoonlightSessionDelegate
    ) -> Int32 {
        guard riAesKey16.count == 16, riAesIv16.count == 16 else { return -1 }
        guard playback.withCurrent(cookie, { sessionDelegate = delegate; return true }) == true else { return -1 }

        var cfg = aurora_ml_session_config_t()
        cfg.server_codec_support = serverCodecSupport
        cfg.aurora_relay_base_port = relayBasePort
        cfg.width = width
        cfg.height = height
        cfg.fps = fps
        cfg.bitrate_kbps = bitrateKbps
        cfg.packet_size = remoteStream ? 1024 : 1392
        cfg.client_refresh_x100 = fps * 100
        cfg.supported_video_formats = supportedFormats
        cfg.hdr_enabled = hdrEnabled
        cfg.yuv444_enabled = yuv444Enabled
        cfg.full_color_range = true
        cfg.surround_51 = surround51
        cfg.remote_stream = remoteStream
        cfg.require_all_encryption = false

        _ = withUnsafeMutableBytes(of: &cfg.ri_aes_key) { riAesKey16.copyBytes(to: $0) }
        _ = withUnsafeMutableBytes(of: &cfg.ri_aes_iv) { riAesIv16.copyBytes(to: $0) }

        var cbs = aurora_ml_callbacks_t()
        cbs.on_video_setup = auroraIosVideoSetupCb
        cbs.on_video_frame = auroraIosVideoFrameCb
        cbs.on_audio_setup = auroraIosAudioSetupCb
        cbs.on_audio_opus = auroraIosAudioOpusCb
        cbs.on_stage = auroraIosStageCb
        cbs.on_terminated = { context, error in withSession(context) { $0.onStreamTerminated(error: error) } }
        cbs.on_conn_status = nil
        cbs.on_rumble = auroraIosRumbleCb
        cbs.on_hdr_mode = auroraIosHdrCb
        cbs.on_motion_state = auroraIosMotionCb

        let opaque = UnsafeMutableRawPointer(bitPattern: cookie)
        return address.withCString { addrPtr in
            appVersion.withCString { verPtr in
                rtspUrl.withCString { rtspPtr in
                    cfg.address = addrPtr
                    cfg.app_version = verPtr
                    cfg.gfe_version = nil
                    cfg.rtsp_session_url = rtspPtr
                    return aurora_ml_start_session(&cfg, &cbs, opaque)
                }
            }
        }
    }

    // The lifecycle owns the matching stop, including late successful starts.

    public func sendDisplayBarrier(generation: UInt32, firstFrameIndex: UInt32) -> Bool {
        aurora_ml_send_display_barrier(generation, firstFrameIndex) == 0
    }

    public func sendMouseMove(dx: Int16, dy: Int16) -> Bool {
        aurora_ml_send_mouse_move(dx, dy) == 0
    }

    public func sendMouseButton(pressed: Bool, button: UInt8) -> Bool {
        aurora_ml_send_mouse_button(pressed, Int32(button)) == 0
    }

    public func sendHighResScroll(verticalUnits: Int16, horizontalUnits: Int16 = 0) -> Bool {
        aurora_ml_send_scroll_highres(verticalUnits, horizontalUnits) == 0
    }

    public func sendTouch(eventType: UInt8, pointerId: UInt32, normX: Float, normY: Float, pressure: Float) -> Bool {
        aurora_ml_send_touch(eventType, pointerId, normX, normY, pressure, 0.015, 0.015, 0) == 0
    }

    public func sendStylusPen(
        eventType: UInt8,
        toolType: UInt8,
        penButtons: UInt8,
        normX: Float,
        normY: Float,
        pressure: Float,
        tiltDeg: UInt8
    ) -> Bool {
        aurora_ml_send_pen(eventType, toolType, penButtons, normX, normY, pressure, 0.005, 0.005, 0xFFFF, tiltDeg) == 0
    }

    public func sendKey(vkCode: Int16, pressed: Bool, modifiers: Int8) -> Bool {
        aurora_ml_send_key(vkCode, pressed, UInt8(bitPattern: modifiers), false) == 0
    }

    public func sendUtf8(_ text: String) -> Bool {
        let utf8 = Data(text.utf8)
        return text.withCString { aurora_ml_send_utf8($0, utf8.count) == 0 }
    }

    public func sendGamepad(
        buttonFlags: Int32,
        leftTrigger: UInt8,
        rightTrigger: UInt8,
        lx: Int16,
        ly: Int16,
        rx: Int16,
        ry: Int16
    ) -> Bool {
        aurora_ml_send_gamepad(0, 1, buttonFlags, leftTrigger, rightTrigger, lx, ly, rx, ry) == 0
    }

    public func sendGamepadMotion(motionType: UInt8, x: Float, y: Float, z: Float) -> Bool {
        aurora_ml_send_gamepad_motion(0, motionType, x, y, z) == 0
    }
}

// MARK: - `@convention(c)` Callbacks from `aurora_moonlight_bridge.c`

// The C context is a non-reused cookie, never a pointer to a released object.
@discardableResult
private func withSession<T>(_ data: UnsafeMutableRawPointer?,
                            _ body: (AuroraMoonlightSessionDelegate) -> T) -> T? {
    guard let data else { return nil }
    let bridge = AuroraNativeBridge.shared
    return bridge.playback.withCurrent(UInt(bitPattern: data)) {
        bridge.sessionDelegate.map(body)
    }
}

private let auroraIosVideoSetupCb: aurora_ml_video_setup_fn = { userData, fmt, w, h, fps in
    withSession(userData) { $0.onVideoSetup(videoFormat: fmt, width: w, height: h, fps: fps) }
}

private let auroraIosVideoFrameCb: aurora_ml_video_frame_fn = { userData, dataPtr, len, frameNum, isIdr, ptsMs, hostLat, hdrActive in
    guard let dataPtr, len > 0 else { return 0 }
    let copy = Data(bytes: dataPtr, count: Int(len))
    return withSession(userData) { $0.onVideoFrame(
        annexB: copy,
        frameNumber: frameNum,
        isIdr: isIdr,
        ptsMs: UInt64(ptsMs),
        hostLatencyTenthMs: hostLat,
        hdrActive: hdrActive,
        videoFormat: aurora_ml_current_video_format()
    ) } ?? 0
}

private let auroraIosAudioSetupCb: aurora_ml_audio_setup_fn = { userData, sampleRate, channels, spf, opusHeadPtr in
    guard let opusHeadPtr else { return }
    let head = Data(bytes: opusHeadPtr, count: 19)
    withSession(userData) { $0.onAudioSetup(sampleRate: sampleRate, channels: channels, samplesPerFrame: spf, opusHead19: head) }
}

private let auroraIosAudioOpusCb: aurora_ml_audio_opus_fn = { userData, payloadPtr, len in
    guard let payloadPtr, len > 0 else { return }
    withSession(userData) { $0.onAudioPacket(opusPayload: Data(bytes: payloadPtr, count: Int(len))) }
}

private let auroraIosStageCb: aurora_ml_stage_fn = { userData, stage, namePtr, errCode, _ in
    let name = namePtr.map { String(cString: $0) } ?? ""
    withSession(userData) { $0.onStageStatus(stage: stage, errorCode: errCode, stageName: name) }
}

private let auroraIosRumbleCb: aurora_ml_rumble_fn = { userData, ctrl, low, high in
    withSession(userData) { $0.onRumble(controllerNumber: ctrl, lowFreq: low, highFreq: high) }
}

private let auroraIosHdrCb: aurora_ml_hdr_mode_fn = { userData, enabled in
    withSession(userData) { $0.onHdrMode(enabled: enabled) }
}

private let auroraIosMotionCb: aurora_ml_motion_state_fn = { userData, ctrl, mType, hz in
    withSession(userData) { $0.onMotionState(controllerNumber: ctrl, motionType: mType, rateHz: hz) }
}
