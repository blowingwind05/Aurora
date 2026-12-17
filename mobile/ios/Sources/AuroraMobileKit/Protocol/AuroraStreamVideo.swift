// SPDX-License-Identifier: GPL-3.0-only
import AVFoundation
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
    private var sent: (generation: UInt32, first: UInt32)?
    private var deadline: DispatchTime = .now()

    var pending: Bool { target != nil && DispatchTime.now() < deadline }

    func accepts(_ frame: UInt32) -> Bool {
        guard pending, let target else { return false }
        return Int32(bitPattern: frame &- target.first) >= 0
    }

    mutating func arm(generation: UInt32, first: UInt32) {
        guard generation != 0 else { target = nil; return }
        if let sent, sent.generation == generation && sent.first == first { return }
        target = (generation, first)
        // The host expires the pending switch after 15 seconds. Do not poll forever
        // if the app is backgrounded or Core Animation cannot expose its surface.
        deadline = .now() + .seconds(15)
    }

    mutating func displayed(_ frame: UInt32, send: (UInt32, UInt32) -> Bool) {
        guard let target, accepts(frame), send(target.generation, frame) else { return }
        sent = target
        self.target = nil
    }
}

/// The receive thread never waits on VT or the UI. Each setup owns a new decoder;
/// identity checks fence queued work from a previous setup or a stopped session.
final class AuroraStreamVideo: @unchecked Sendable {
    private final class Stream: @unchecked Sendable {
        let decoder: AuroraVideoDecoder
        let duration: CMTime
        var needsIDR = true

        init(codec: AuroraVideoCodec, fps: Int32) {
            decoder = AuroraVideoDecoder(codec: codec)
            duration = CMTime(value: 1, timescale: max(1, fps))
        }
    }

    private struct Frame {
        let stream: Stream
        let number: UInt32
        let image: CVPixelBuffer
        let timing: CMSampleTimingInfo
    }

    private let queue = DispatchQueue(label: "Aurora.stream.video", qos: .userInteractive)
    private let lock = NSLock()
    private var active = false
    private var stream: Stream?
    private var queued = 0
    private var latest: Frame?
    private var barrier = AuroraDisplayBarrier()

    @MainActor let layer = AVSampleBufferDisplayLayer()
    @MainActor private var recent: [Frame] = []
    @MainActor private var polling = false
    @MainActor private var legacyCandidate: Frame?
    @MainActor private var refreshLink: CADisplayLink?
    @MainActor private var firstRefresh: CFTimeInterval?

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
            stream = nil
            latest = nil
            barrier = AuroraDisplayBarrier()
            DispatchQueue.main.async { [weak self] in self?.clearLayer() }
        }
    }

    func setup(format: Int32, fps: Int32) {
        lock.withLock {
            guard active else { return }
            latest = nil
            stream = AuroraVideoCodec(format: format).map { Stream(codec: $0, fps: fps) }
            DispatchQueue.main.async { [weak self] in self?.clearLayer() }
        }
    }

    func submit(_ data: Data, number: Int32, isIDR: Bool, ptsMs: UInt64) -> Int32 {
        lock.withLock {
            guard let stream else { return -1 }
            guard !data.isEmpty, data.count <= 32 * 1024 * 1024, queued < 4,
                  let pts = Int64(exactly: ptsMs), isIDR || !stream.needsIDR else {
                stream.needsIDR = true
                return -1 // DR_NEED_IDR
            }
            stream.needsIDR = false
            queued += 1
            queue.async { [weak self] in
                guard let self else { return }
                defer { self.lock.withLock { self.queued -= 1 } }
                guard self.lock.withLock({ self.stream === stream }) else { return }
                let timing = CMSampleTimingInfo(duration: stream.duration,
                    presentationTimeStamp: CMTime(value: pts, timescale: 1000), decodeTimeStamp: .invalid)
                guard let image = stream.decoder.decode(data, isIDR: isIDR, timing: timing) else {
                    stream.decoder.reset()
                    // The native callback has already returned. Request recovery on the next delta.
                    self.lock.withLock { stream.needsIDR = true }
                    return
                }
                self.publish(Frame(stream: stream, number: UInt32(bitPattern: number), image: image, timing: timing))
            }
            return 0
        }
    }

    private func publish(_ frame: Frame) {
        lock.withLock {
            guard stream === frame.stream else { return }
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
            guard active else { return }
            barrier.arm(generation: generation, first: firstFrame)
            DispatchQueue.main.async { [weak self] in self?.inspect() }
        }
    }

    @MainActor private func clearLayer() {
        recent.removeAll()
        refreshLink?.invalidate()
        refreshLink = nil
        legacyCandidate = nil
        layer.flushAndRemoveImage()
    }

    @MainActor private func drain(_ source: Stream, retries: Int = 8) {
        guard legacyCandidate == nil, lock.withLock({ stream === source && latest != nil }) else { return }
        if layer.status == .failed || layer.requiresFlushToResumeDecoding { clearLayer() }
        // Keep the latest decoded image while the renderer is full. The target may
        // send only one IDR followed by a static desktop.
        if !layer.isReadyForMoreMediaData && retries > 0 {
            DispatchQueue.main.asyncAfter(deadline: .now() + .milliseconds(8)) { [weak self] in
                self?.drain(source, retries: retries - 1)
            }
            return
        }
        let frame = lock.withLock { () -> Frame? in
            guard stream === source else { return nil }
            defer { latest = nil }
            return latest
        }
        guard let frame, layer.isReadyForMoreMediaData,
              let sample = Self.displaySample(frame.image, timing: frame.timing) else { return }
        layer.enqueue(sample)
        guard layer.status != .failed else { clearLayer(); return }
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

    @MainActor private func inspect() {
        guard !polling, legacyCandidate == nil, let last = recent.last,
              lock.withLock({ stream === last.stream && barrier.accepts(last.number) }) else { return }
        if #available(iOS 17.4, macOS 14.4, *) {
            if attached, layer.status == .rendering, layer.isReadyForDisplay,
               let displayed = layer.sampleBufferRenderer.displayedPixelBuffer(),
               let match = recent.last(where: { Self.sameImage($0.image, displayed) }) {
                confirm(match)
            }
            // A static desktop may never deliver another frame after the switch.
            if lock.withLock({ barrier.pending }) {
                polling = true
                DispatchQueue.main.asyncAfter(deadline: .now() + .milliseconds(16)) { [weak self] in
                    self?.polling = false
                    self?.inspect()
                }
            }
        } else {
            // Earlier systems cannot query the displayed surface. Isolate one decoded
            // image across a refresh interval and require a rendering, attached layer.
            guard attached, let sample = Self.displaySample(last.image, timing: last.timing) else { return }
            #if os(macOS)
            guard let link = NSScreen.main?.displayLink(target: self, selector: #selector(refreshed(_:))) else { return }
            #else
            let link = CADisplayLink(target: self, selector: #selector(refreshed(_:)))
            #endif
            layer.flushAndRemoveImage()
            layer.enqueue(sample)
            legacyCandidate = last
            firstRefresh = nil
            refreshLink = link
            link.add(to: .main, forMode: .common)
            // A suspended display can stop ticking. Release the image without acknowledging it.
            DispatchQueue.main.asyncAfter(deadline: .now() + .milliseconds(500)) { [weak self, weak link] in
                guard let self, let link, self.refreshLink === link else { return }
                self.finishRefresh(rendered: false)
            }
        }
    }

    @MainActor @objc private func refreshed(_ link: CADisplayLink) {
        guard refreshLink === link else { return }
        if let firstRefresh {
            if link.timestamp >= firstRefresh { finishRefresh(rendered: true) }
        } else {
            firstRefresh = link.targetTimestamp
        }
    }

    @MainActor private func finishRefresh(rendered: Bool) {
        refreshLink?.invalidate()
        refreshLink = nil
        guard let candidate = legacyCandidate else { return }
        legacyCandidate = nil
        if rendered { confirm(candidate) }
        drain(candidate.stream)
    }

    private static func sameImage(_ lhs: CVPixelBuffer, _ rhs: CVPixelBuffer) -> Bool {
        if lhs === rhs { return true }
        guard let a = CVPixelBufferGetIOSurface(lhs)?.takeUnretainedValue(),
              let b = CVPixelBufferGetIOSurface(rhs)?.takeUnretainedValue() else { return false }
        return IOSurfaceGetID(a) == IOSurfaceGetID(b)
    }

    @MainActor private func confirm(_ frame: Frame) {
        guard attached, layer.status == .rendering, !layer.requiresFlushToResumeDecoding else { return }
        lock.withLock {
            guard stream === frame.stream else { return }
            barrier.displayed(frame.number) { generation, number in
                AuroraNativeBridge.shared.sendDisplayBarrier(generation: generation, firstFrameIndex: number)
            }
        }
    }
}
