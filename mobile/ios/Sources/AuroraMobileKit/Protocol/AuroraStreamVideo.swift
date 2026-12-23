// SPDX-License-Identifier: GPL-3.0-only
import AVFoundation
import AuroraCoreC
import CoreVideo
import Foundation
import IOSurface
import QuartzCore
#if os(macOS)
import AppKit
#endif

/// The host checks membership in the target's sent-frame set. Numbers wrap at 32 bits.
struct AuroraDisplayBarrier {
    private var target: (generation: UInt32, first: UInt32)?
    private var lastGeneration: UInt32?
    private var source: ObjectIdentifier?
    private var deadline: DispatchTime = .now()

    var pending: Bool { target != nil && DispatchTime.now() < deadline }

    func accepts(_ frame: UInt32) -> Bool {
        guard pending, let target else { return false }
        return Int32(bitPattern: frame &- target.first) >= 0
    }

    mutating func cancel() { target = nil }

    @discardableResult
    mutating func arm(generation: UInt32, first: UInt32, source: ObjectIdentifier? = nil) -> Bool {
        guard generation != 0 else { cancel(); return false }
        if let lastGeneration, Int32(bitPattern: generation &- lastGeneration) <= 0 { return false }
        lastGeneration = generation
        self.source = source
        target = (generation, first)
        // The host expires the pending switch after 15 seconds. Do not poll forever
        // if the app is backgrounded or Core Animation cannot expose its surface.
        deadline = .now() + .seconds(15)
        return true
    }

    mutating func displayed(_ frame: UInt32, source: ObjectIdentifier? = nil,
                            send: (UInt32, UInt32) -> Bool) {
        guard let target, self.source == source, accepts(frame), send(target.generation, frame) else { return }
        self.target = nil
    }
}

// Before iOS 17.4 the renderer exposes no displayed image. Require an
// uninterrupted refresh interval while the isolated sample is rendering.
struct AuroraRefreshConfirmation {
    private var next: CFTimeInterval?

    mutating func tick(timestamp: CFTimeInterval, target: CFTimeInterval, rendering: Bool) -> Bool {
        guard rendering else { next = nil; return false }
        if let next { return timestamp >= next }
        next = target
        return false
    }
}

struct AuroraResizeFormat: Equatable {
    let width: Int32
    let height: Int32
    let fps: Int32
    var chroma: VideoChroma? = nil
    var wire: UInt32 = 0
    var explicit = false

    var valid: Bool {
        (1...7680).contains(width) && width.isMultiple(of: 2) &&
        (1...4320).contains(height) && height.isMultiple(of: 2) && (30...240).contains(fps)
    }

    func matches(_ image: CVPixelBuffer) -> Bool {
        CVPixelBufferGetWidth(image) == Int(width) && CVPixelBufferGetHeight(image) == Int(height)
    }
}

/// The receive thread never waits on VT or the UI. Each setup owns a new decoder;
/// identity checks fence queued work from a previous setup or a stopped session.
final class AuroraStreamVideo: @unchecked Sendable {
    private final class Stream: @unchecked Sendable {
        let decoder: AuroraVideoDecoder
        let duration: CMTime
        let format: AuroraResizeFormat
        var failedKeys = 0
        var minimumFrame: UInt32?
        var needsIDR = true

        init(codec: AuroraVideoCodec, format: AuroraResizeFormat, first: UInt32? = nil,
             reusing previous: AuroraVideoDecoder? = nil) {
            self.format = format
            minimumFrame = first
            if let previous, previous.codec == codec { decoder = previous }
            else { decoder = AuroraVideoDecoder(codec: codec) }
            duration = CMTime(value: 1, timescale: max(1, format.fps))
        }
    }

    private struct Frame {
        let stream: Stream
        let number: UInt32
        let image: CVPixelBuffer
        let actualFormat: UInt32
        let hdr: Bool
        let timing: CMSampleTimingInfo
    }

    private let queue = DispatchQueue(label: "Aurora.stream.video", qos: .userInteractive)
    private let lock = NSLock()
    private var active = false
    private var controlHDR: Bool?
    private var confirmedDuration: CMTime?
    private var stream: Stream?
    private var prepared: AuroraResizeFormat?
    private var rollback: AuroraResizeFormat?
    private var queued = 0
    private var latest: Frame?
    private var barrier = AuroraDisplayBarrier()

    @MainActor let layer = AVSampleBufferDisplayLayer()
    @MainActor private var recent: [Frame] = []
    @MainActor private(set) var presentedHDR = false
    @MainActor private(set) var presentedFormat: UInt32?
    @MainActor private weak var presented: Stream?
    @MainActor var requestIDR: @MainActor @Sendable () -> Void = { aurora_ml_request_idr() }
    @MainActor var av1Failure: (@MainActor @Sendable (UInt32) -> Void)?
    @MainActor var onFirstPresentation: (@MainActor @Sendable () -> Void)?
    @MainActor var hasVideo: Bool {
        guard let presented else { return false }
        return lock.withLock { active && stream === presented }
    }
    @MainActor private var inspection: DispatchWorkItem?
    @MainActor private var legacyCandidate: Frame?
    @MainActor private var refreshLink: CADisplayLink?
    @MainActor private var refresh = AuroraRefreshConfirmation()

    @MainActor init() {
        layer.videoGravity = .resizeAspect
        if #available(iOS 17.4, macOS 14.4, *) {
            // displayedPixelBuffer requires a paused timebase. Every image is marked
            // DisplayImmediately, so no stream timestamps are scheduled on this clock.
            var clock: CMTimebase?
            if CMTimebaseCreateWithSourceClock(allocator: nil, sourceClock: CMClockGetHostTimeClock(),
                                               timebaseOut: &clock) == noErr, let clock {
                CMTimebaseSetRate(clock, rate: 0)
                layer.controlTimebase = clock
            }
        }
    }

    func begin() { reset(active: true) }
    func stop() { reset(active: false) }

    private func reset(active: Bool) {
        lock.withLock {
            self.active = active
            controlHDR = nil
            chromaPresented = false
            prepared = nil
            rollback = nil
            confirmedDuration = nil
            stream = nil
            latest = nil
            barrier = AuroraDisplayBarrier()
            DispatchQueue.main.async { [weak self] in self?.clearLayer() }
        }
    }

    func confirmCadence(_ fps: Int32) {
        lock.withLock {
            guard active, fps > 0 else { return }
            // A decoder setup may arrive after confirmation or repeat within this session.
            confirmedDuration = CMTime(value: 1, timescale: fps)
        }
    }

    func setup(format: Int32, fps: Int32, width: Int32 = 0, height: Int32 = 0) {
        lock.withLock {
            guard active else { return }
            latest = nil
            prepared = nil
            rollback = nil
            barrier.cancel()
            chromaPresented = false
            // Setup and decode units carry the full VF. Normalize only to
            // choose a decoder, retaining sampling and depth for verification.
            let wire = UInt32(bitPattern: format)
            let initial = AuroraResizeFormat(width: width, height: height, fps: fps,
                chroma: aurora_video_format_chroma(wire) == 444 ? .c444 : nil, wire: wire)
            stream = AuroraVideoCodec(format: format).map { Stream(codec: $0, format: initial) }
            DispatchQueue.main.async { [weak self] in self?.clearLayer() }
        }
    }

    var liveCodec: VideoCodecOption? {
        lock.withLock {
            guard let stream else { return nil }
            return stream.decoder.codec.option
        }
    }

    private var chromaPresented = false
    var confirmedChromaFrame: Bool { lock.withLock { chromaPresented } }

    var preparedFormat: UInt32 { lock.withLock { prepared?.wire ?? 0 } }

    func setHDR(_ enabled: Bool) -> Bool {
        lock.withLock {
            guard active, controlHDR != enabled else { return false }
            controlHDR = enabled
            // The first target IDR can precede its control-channel change.
            return prepared?.explicit == true && rollback != nil
        }
    }

    func prepareResize(width: Int32, height: Int32, fps: Int32, chroma: VideoChroma? = nil,
                       format: UInt32 = 0) -> Bool {
        guard format == 0 || (AuroraVideoCodec(format: Int32(bitPattern: format)) != nil &&
              chroma?.rawValue == UInt32(aurora_video_format_chroma(format))) else { return false }
        let target = AuroraResizeFormat(width: width, height: height, fps: fps, chroma: chroma,
                                        wire: format, explicit: format != 0)
        return lock.withLock {
            guard active, let stream, stream.format.width > 0, stream.format.height > 0,
                  target.valid, prepared == nil, !barrier.pending else { return false }
            chromaPresented = false
            prepared = target
            return true
        }
    }

    // Every generation gets a new presentation identity. The serial decode
    // queue can reuse VT for compatible parameter sets within a codec.
    func armResize(generation: UInt32, firstFrame: UInt32, width: Int32, height: Int32, fps: Int32,
                   commit: (UInt32) -> Bool = { _ in false }) -> Bool {
        lock.withLock {
            guard let stream, let prepared, rollback == nil,
                  prepared.width == width, prepared.height == height, prepared.fps == fps else { return false }
            var format = prepared
            if format.chroma == nil { format.chroma = stream.format.chroma }
            if format.wire == 0 {
                format.wire = stream.format.wire
                format.explicit = stream.format.explicit
            }
            guard let codec = AuroraVideoCodec(format: Int32(bitPattern: format.wire)) else { return false }
            let next = Stream(codec: codec, format: format, first: firstFrame, reusing: stream.decoder)
            var fence = barrier
            guard fence.arm(generation: generation, first: firstFrame, source: ObjectIdentifier(next)),
                  prepared.wire == 0 || commit(prepared.wire) else { return false }
            barrier = fence
            rollback = AuroraResizeFormat(width: stream.format.width, height: stream.format.height,
                                          fps: (confirmedDuration ?? stream.duration).timescale, chroma: stream.format.chroma,
                                          wire: stream.format.wire, explicit: stream.format.explicit)
            replace(with: next)
            return true
        }
    }

    func finishResize(applied: Bool) -> Bool {
        lock.withLock {
            guard prepared != nil else { return false }
            defer { prepared = nil; rollback = nil }
            guard let rollback, let stream else {
                // An early IDR may already have invalidated the original decoder.
                return !applied && prepared?.chroma != nil
            }
            barrier.cancel()
            guard !applied else { return false }
            guard let codec = AuroraVideoCodec(format: Int32(bitPattern: rollback.wire)) else { return false }
            replace(with: Stream(codec: codec, format: rollback, first: stream.minimumFrame))
            return true
        }
    }

    private func replace(with next: Stream) {
        stream = next
        confirmedDuration = nil
        latest = nil
        DispatchQueue.main.async { [weak self] in self?.clearPresentation() }
    }

    func submit(_ data: Data, number: Int32, isIDR: Bool, ptsMs: UInt64,
                wire: UInt32? = nil, hdr: Bool? = nil) -> Int32 {
        lock.withLock {
            guard let stream else { return -1 }
            let frame = UInt32(bitPattern: number)
            if let minimum = stream.minimumFrame, Int32(bitPattern: frame &- minimum) < 0 { return 0 }
            // Never feed an early marked IDR or a late delta to a different decoder.
            if let wire {
                guard wire == stream.format.wire,
                      AuroraVideoCodec(format: Int32(bitPattern: wire)) == stream.decoder.codec else {
                    stream.needsIDR = true
                    return -1
                }
            }
            let hostHDR = controlHDR ?? hdr
            guard !data.isEmpty, data.count <= 32 * 1024 * 1024, queued < 4,
                  let pts = Int64(exactly: ptsMs), isIDR || !stream.needsIDR else {
                stream.needsIDR = true
                return -1 // DR_NEED_IDR
            }
            if stream.minimumFrame != nil { stream.minimumFrame = frame &+ 1 }
            stream.needsIDR = false
            queued += 1
            queue.async { [weak self] in
                guard let self else { return }
                defer { self.lock.withLock { self.queued -= 1 } }
                guard let duration = self.lock.withLock({
                    self.stream === stream ? (self.confirmedDuration ?? stream.duration) : nil
                }) else { return }
                let timing = CMSampleTimingInfo(duration: duration,
                    presentationTimeStamp: CMTime(value: pts, timescale: 1000), decodeTimeStamp: .invalid)
                let start = DispatchTime.now().uptimeNanoseconds
                guard let image = stream.decoder.decode(data, isIDR: isIDR, timing: timing),
                      let actual = self.acceptsDecoded(image, from: stream, hdr: hostHDR) else {
                    // A retired generation must not reset a decoder lent to its successor.
                    let recover = self.lock.withLock {
                        guard self.stream === stream else { return false }
                        stream.needsIDR = true
                        return true
                    }
                    if recover {
                        stream.decoder.reset()
                        if isIDR { self.failedKey(stream) }
                    }
                    return
                }
                let decodeUs = (DispatchTime.now().uptimeNanoseconds - start) / 1_000
                self.publish(Frame(stream: stream, number: UInt32(bitPattern: number), image: image,
                                   actualFormat: actual, hdr: hostHDR == true && aurora_video_format_hdr(actual), timing: timing),
                             decodeUs: UInt32(clamping: decodeUs))
            }
            return 0
        }
    }

    // submit already returned success. A static desktop may send no further
    // frames, so request one fresh IDR per failure streak. Only AV1 can fall back.
    private func failedKey(_ source: Stream) {
        let attempt = lock.withLock { () -> Int in
            let limit = source.decoder.codec == .av1 ? 2 : 1
            guard stream === source, source.failedKeys < limit else { return 0 }
            source.failedKeys += 1
            return source.failedKeys
        }
        guard attempt == 1 || attempt == 2 else { return }
        DispatchQueue.main.async { [weak self] in
            guard let self, let wire = self.lock.withLock({ () -> UInt32? in
                self.active && self.stream === source && source.failedKeys == attempt ? source.format.wire : nil
            }) else { return }
            if attempt == 1 { self.requestIDR() }
            else { self.av1Failure?(wire) }
        }
    }

    private func acceptsDecoded(_ image: CVPixelBuffer, from source: Stream, hdr: Bool?) -> UInt32? {
        lock.withLock {
            guard stream === source else { return nil }
            if prepared != nil || source.minimumFrame != nil {
                guard source.format.matches(image) else { return nil }
            }
            let sampling = VideoChroma.output(image)
            if let expected = source.format.chroma, sampling != expected { return nil }
            if rollback == nil, prepared?.wire == 0, let target = prepared?.chroma, sampling == target { return nil }
            let wide = sampling == .c444
            if source.decoder.codec == .av1 && sampling == nil { return nil }
            let ten = VideoChroma.tenBit(image)
            let actual: UInt32
            switch source.decoder.codec {
            case .h264: actual = UInt32(wide ? AURORA_VF_H264_HIGH8_444 : AURORA_VF_H264_MAIN)
            case .av1:
                actual = ten ? UInt32(wide ? AURORA_VF_AV1_HIGH10_444 : AURORA_VF_AV1_MAIN10)
                             : UInt32(wide ? AURORA_VF_AV1_HIGH8_444 : AURORA_VF_AV1_MAIN8)
            case .hevc:
                actual = ten ? UInt32(wide ? AURORA_VF_H265_REXT10_444 : AURORA_VF_H265_MAIN10)
                             : UInt32(wide ? AURORA_VF_H265_REXT8_444 : AURORA_VF_H265_MAIN)
            }
            let exact = source.format.explicit || source.decoder.codec == .av1 ||
                aurora_video_format_chroma(source.format.wire) == 444
            if exact && actual != source.format.wire { return nil }
            // VT normally propagates the bitstream attachments. Supply PQ only
            // for an HDR control indication, never merely because a VF is 10 bit.
            if ten && hdr == true {
                CVBufferSetAttachment(image, kCVImageBufferColorPrimariesKey,
                                      kCVImageBufferColorPrimaries_ITU_R_2020, .shouldPropagate)
                CVBufferSetAttachment(image, kCVImageBufferTransferFunctionKey,
                                      kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ, .shouldPropagate)
                CVBufferSetAttachment(image, kCVImageBufferYCbCrMatrixKey,
                                      kCVImageBufferYCbCrMatrix_ITU_R_2020, .shouldPropagate)
            }
            return actual
        }
    }

    private func publish(_ frame: Frame, decodeUs: UInt32) {
        lock.withLock {
            guard stream === frame.stream else { return }
            frame.stream.failedKeys = 0
            aurora_ml_video_decoded(decodeUs)
            // Coalesce decoded images only. Dropping compressed deltas would break references.
            let schedule = latest == nil
            latest = frame
            if schedule {
                let source = frame.stream
                DispatchQueue.main.async { [weak self] in self?.drain(source) }
            }
        }
    }

    func arm(generation: UInt32, firstFrame: UInt32) {
        lock.withLock {
            guard active, prepared == nil, let stream else { return }
            barrier.arm(generation: generation, first: firstFrame, source: ObjectIdentifier(stream))
            DispatchQueue.main.async { [weak self] in self?.inspect() }
        }
    }

    @MainActor private func clearPresentation() {
        presented = nil
        presentedFormat = nil
        presentedHDR = false
        inspection?.cancel()
        inspection = nil
        recent.removeAll()
        refreshLink?.invalidate()
        refreshLink = nil
        legacyCandidate = nil
    }

    @MainActor private func clearLayer() {
        clearPresentation()
        layer.flushAndRemoveImage()
    }

    @MainActor private func drain(_ source: Stream, retries: Int = 8) {
        guard legacyCandidate == nil, lock.withLock({ stream === source && latest != nil }) else { return }
        if layer.status == .failed || layer.requiresFlushToResumeDecoding { clearLayer() }
        // Keep the latest decoded image while the renderer is full. The target may
        // send only one IDR followed by a static desktop.
        if !layer.isReadyForMoreMediaData {
            // Keep the sole static frame. Back off until readiness or stream replacement.
            DispatchQueue.main.asyncAfter(deadline: .now() + .milliseconds(retries > 0 ? 8 : 100)) { [weak self] in
                self?.drain(source, retries: max(0, retries - 1))
            }
            return
        }
        let frame = lock.withLock { () -> Frame? in
            guard stream === source else { return nil }
            defer { latest = nil }
            return latest
        }
        guard let frame, let sample = Self.displaySample(frame.image, timing: frame.timing) else { return }
        layer.enqueue(sample)
        recent.append(frame)
        if recent.count > 4 { recent.removeFirst() }
        inspect()
    }

    static func displaySample(_ image: CVPixelBuffer, timing: CMSampleTimingInfo) -> CMSampleBuffer? {
        var format: CMVideoFormatDescription?
        var sample: CMSampleBuffer?
        var time = timing
        guard CMVideoFormatDescriptionCreateForImageBuffer(allocator: nil, imageBuffer: image,
            formatDescriptionOut: &format) == noErr, let format,
            CMSampleBufferCreateReadyWithImageBuffer(allocator: nil, imageBuffer: image,
                formatDescription: format, sampleTiming: &time, sampleBufferOut: &sample) == noErr,
            let sample, sample.setVideoFlag(kCMSampleAttachmentKey_DisplayImmediately) else { return nil }
        return sample
    }

    @MainActor private var attached: Bool {
        layer.superlayer != nil && !layer.bounds.isEmpty && !layer.isHidden && layer.opacity > 0
    }

    @MainActor private func needsInspection(_ frame: Frame) -> Bool {
        lock.withLock {
            active && stream === frame.stream &&
                (presented !== frame.stream || presentedHDR != frame.hdr || barrier.accepts(frame.number))
        }
    }

    // Attachment, renderer readiness and display-link ticks can all arrive
    // after the last decoded frame. Never depend on a second frame to retry.
    @MainActor private func retryInspection(after milliseconds: Int) {
        guard inspection == nil, let last = recent.last, needsInspection(last) else { return }
        let work = DispatchWorkItem { [weak self] in
            self?.inspection = nil
            self?.inspect()
        }
        inspection = work
        DispatchQueue.main.asyncAfter(deadline: .now() + .milliseconds(milliseconds), execute: work)
    }

    @MainActor private func inspect() {
        guard inspection == nil, legacyCandidate == nil, let last = recent.last,
              needsInspection(last) else { return }
        guard attached else { retryInspection(after: 100); return }
        if layer.status == .failed || layer.requiresFlushToResumeDecoding {
            // Re-submit the last decoded image after renderer recovery. A
            // static host may send no more frames after foregrounding.
            layer.flushAndRemoveImage()
            if let sample = Self.displaySample(last.image, timing: last.timing) {
                layer.enqueue(sample)
            }
            retryInspection(after: 100)
            return
        }
        if #available(iOS 17.4, macOS 14.4, *) {
            if layer.status == .rendering, layer.isReadyForDisplay,
               let displayed = layer.sampleBufferRenderer.displayedPixelBuffer(),
               let match = recent.last(where: { Self.sameImage($0.image, displayed) }) {
                confirm(match)
            }
            retryInspection(after: 16)
        } else {
            // No displayedPixelBuffer on older systems. Isolate one image
            // and require readiness across a full display refresh interval.
            guard let sample = Self.displaySample(last.image, timing: last.timing) else { return }
            #if os(macOS)
            guard let link = NSScreen.main?.displayLink(target: self, selector: #selector(refreshed(_:))) else {
                retryInspection(after: 100)
                return
            }
            #else
            let link = CADisplayLink(target: self, selector: #selector(refreshed(_:)))
            #endif
            layer.flushAndRemoveImage()
            layer.enqueue(sample)
            legacyCandidate = last
            refresh = AuroraRefreshConfirmation()
            refreshLink = link
            link.add(to: .main, forMode: .common)
            DispatchQueue.main.asyncAfter(deadline: .now() + .milliseconds(500)) { [weak self, weak link] in
                guard let self, let link, self.refreshLink === link else { return }
                self.finishRefresh(rendered: false)
            }
        }
    }

    @MainActor @objc private func refreshed(_ link: CADisplayLink) {
        guard refreshLink === link else { return }
        if refresh.tick(timestamp: link.timestamp, target: link.targetTimestamp, rendering: rendering) {
            finishRefresh(rendered: true)
        }
    }

    @MainActor private func finishRefresh(rendered: Bool) {
        refreshLink?.invalidate()
        refreshLink = nil
        guard let candidate = legacyCandidate else { return }
        legacyCandidate = nil
        if rendered { confirm(candidate) }
        retryInspection(after: rendered ? 16 : 100)
        drain(candidate.stream)
    }

    private static func sameImage(_ lhs: CVPixelBuffer, _ rhs: CVPixelBuffer) -> Bool {
        if lhs === rhs { return true }
        guard let a = CVPixelBufferGetIOSurface(lhs)?.takeUnretainedValue(),
              let b = CVPixelBufferGetIOSurface(rhs)?.takeUnretainedValue() else { return false }
        return IOSurfaceGetID(a) == IOSurfaceGetID(b)
    }

    @MainActor private var rendering: Bool {
        guard attached, layer.status == .rendering, !layer.requiresFlushToResumeDecoding else { return false }
        if #available(iOS 17.4, macOS 14.4, *) { return layer.isReadyForDisplay }
        return true
    }

    @MainActor private func confirm(_ frame: Frame) {
        guard rendering else { return }
        lock.withLock {
            guard active, stream === frame.stream else { return }
            // Ten-bit output alone does not prove that HDR was enabled.
            if prepared?.explicit == true && rollback != nil &&
                frame.hdr != aurora_video_format_hdr(frame.actualFormat) { return }
            presented = frame.stream
            presentedFormat = frame.actualFormat
            presentedHDR = frame.hdr
            barrier.displayed(frame.number, source: ObjectIdentifier(frame.stream)) { generation, number in
                let sent = AuroraNativeBridge.shared.sendDisplayBarrier(generation: generation, firstFrameIndex: number)
                if sent && frame.stream.format.chroma != nil { self.chromaPresented = true }
                return sent
            }
        }
        // Notify outside the decoder lock, only for this live stream.
        if let callback = onFirstPresentation, hasVideo {
            onFirstPresentation = nil
            callback()
        }
    }
}
