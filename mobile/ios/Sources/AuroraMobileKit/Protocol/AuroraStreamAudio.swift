// SPDX-License-Identifier: GPL-3.0-only
import AVFoundation
import Copus
import Foundation

/// Moonlight submits directly from its receive thread. Only the audio queue owns
/// the converter, playback graph, and preferences. Never wait for a free slot.
final class AuroraStreamAudio: @unchecked Sendable {
    private let queue = DispatchQueue(label: "Aurora.stream.audio", qos: .userInteractive)
    private let inputSlots = DispatchSemaphore(value: 4)
    private let output: AuroraStreamAudioOutput
    private var decoder: AuroraOpusDecoder?
    private var acceptsAudio = false
    private var muted = false
    private var gain: Float = 0.8
    private var scheduled = 0
    private var generation: UInt64 = 0
    private var retryAfter = DispatchTime.now()

    init(output: AuroraStreamAudioOutput = AuroraPlayerOutput()) {
        self.output = output
    }

    func beginSession(watchOnly: Bool) {
        queue.async {
            self.resetPlayback()
            self.decoder = nil
            self.acceptsAudio = !watchOnly
        }
    }

    func configure(sampleRate: Int32, channels: Int32, samplesPerFrame: Int32, opusHead: Data) {
        queue.async {
            guard self.acceptsAudio else { return }
            self.resetPlayback()
            self.decoder = AuroraOpusDecoder(sampleRate: sampleRate, channels: channels,
                                            samplesPerFrame: samplesPerFrame, opusHead: opusHead)
            // Wait for media before activating the device. Session setup can
            // still fail after Moonlight has announced the audio format.
        }
    }

    func setMuted(_ muted: Bool) {
        queue.async {
            self.muted = muted
            self.updateOutput()
        }
    }

    func setVolume(_ percent: Int) {
        queue.async {
            self.gain = Float(min(100, max(0, percent))) / 100
            self.updateOutput()
        }
    }

    func submit(_ payload: Data) {
        guard (1...AuroraOpusDecoder.maxPacketBytes).contains(payload.count),
              inputSlots.wait(timeout: .now()) == .success else { return }
        queue.async {
            defer { self.inputSlots.signal() }
            guard let decoder = self.decoder, !self.muted, self.gain > 0 else { return }
            if !self.output.isRunning { self.startOutputIfNeeded(decoder) }
            guard self.output.isRunning, self.scheduled < decoder.bufferLimit,
                  let pcm = decoder.decode(payload) else { return }

            self.scheduled += 1
            let generation = self.generation
            let queue = self.queue
            self.output.schedule(pcm) { [weak self] in
                queue.async { [weak self] in
                    // stop() also completes old buffers, sometimes after a new setup.
                    guard let self, self.generation == generation else { return }
                    self.scheduled -= 1
                }
            }
        }
    }

    func stop() {
        queue.sync {
            acceptsAudio = false
            resetPlayback()
            decoder = nil
        }
    }

    private func updateOutput() {
        guard decoder != nil else { return }
        guard !muted, gain > 0 else {
            resetPlayback()
            return
        }
        if output.isRunning {
            output.volume = gain
        }
    }

    private func startOutputIfNeeded(_ decoder: AuroraOpusDecoder) {
        guard DispatchTime.now() >= retryAfter else { return }
        // A route change or interruption can stop the graph mid-stream.
        resetPlayback()
        if !output.start(format: decoder.pcmFormat, volume: gain) {
            retryAfter = .now() + .seconds(1)
        }
    }

    private func resetPlayback() {
        generation &+= 1
        scheduled = 0
        retryAfter = .now()
        output.stop()
        decoder?.reset()
    }
}

private final class AuroraOpusDecoder {
    static let maxPacketBytes = 1400 // moonlight-common-c AudioStream.c
    let pcmFormat: AVAudioFormat
    let bufferLimit: Int
    private let decoder: OpaquePointer
    private var samples: [Float]
    private let frameCount: AVAudioFrameCount

    init?(sampleRate: Int32, channels: Int32, samplesPerFrame: Int32, opusHead: Data) {
        // The bridge supplies a 19-byte family-0 header, not an Apple codec
        // cookie. Multistream layouts need a channel map that isn't supplied.
        guard sampleRate == 48_000, (1...2).contains(channels),
              [120, 240, 480, 960, 1920, 2880].contains(samplesPerFrame),
              opusHead.count == 19, opusHead.starts(with: "OpusHead".utf8),
              opusHead[opusHead.startIndex + 8] == 1,
              opusHead[opusHead.startIndex + 9] == UInt8(channels), opusHead.last == 0 else { return nil }

        var error: Int32 = 0
        guard let pcm = AVAudioFormat(standardFormatWithSampleRate: Double(sampleRate),
                                      channels: AVAudioChannelCount(channels)),
              let decoder = opus_decoder_create(sampleRate, channels, &error) else { return nil }
        self.decoder = decoder
        pcmFormat = pcm
        frameCount = AVAudioFrameCount(samplesPerFrame)
        samples = [Float](repeating: 0, count: Int(samplesPerFrame * channels))
        bufferLimit = max(1, Int(sampleRate / 25 / samplesPerFrame))
    }

    deinit { opus_decoder_destroy(decoder) }

    func reset() {
        opus_decoder_init(decoder, Int32(pcmFormat.sampleRate), Int32(pcmFormat.channelCount))
    }

    func decode(_ payload: Data) -> AVAudioPCMBuffer? {
        let count = payload.withUnsafeBytes { bytes in
            opus_decode_float(decoder, bytes.bindMemory(to: UInt8.self).baseAddress, Int32(payload.count),
                              &samples, Int32(frameCount), 0)
        }
        guard count == Int32(frameCount),
              let pcm = AVAudioPCMBuffer(pcmFormat: pcmFormat, frameCapacity: frameCount),
              let output = pcm.floatChannelData else { return nil }
        pcm.frameLength = frameCount
        let channels = Int(pcmFormat.channelCount)
        for channel in 0..<channels {
            for frame in 0..<Int(frameCount) {
                output[channel][frame] = samples[frame * channels + channel]
            }
        }
        return pcm
    }
}

protocol AuroraStreamAudioOutput: AnyObject {
    var isRunning: Bool { get }
    var volume: Float { get set }
    func start(format: AVAudioFormat, volume: Float) -> Bool
    func schedule(_ pcm: AVAudioPCMBuffer, rendered: @escaping @Sendable () -> Void)
    func stop()
}

private final class AuroraPlayerOutput: AuroraStreamAudioOutput {
    private let engine = AVAudioEngine()
    private let player = AVAudioPlayerNode()
    private var connectedFormat: AVAudioFormat?

    init() {
        engine.attach(player)
    }

    var isRunning: Bool { engine.isRunning && player.isPlaying }
    var volume: Float {
        get { player.volume }
        set { player.volume = newValue }
    }

    func start(format: AVAudioFormat, volume: Float) -> Bool {
        if connectedFormat != format {
            engine.connect(player, to: engine.mainMixerNode, format: format)
            connectedFormat = format
        }
        player.volume = volume
        do {
            try engine.start()
            player.play()
            return true
        } catch {
            engine.stop()
            return false
        }
    }

    func schedule(_ pcm: AVAudioPCMBuffer, rendered: @escaping @Sendable () -> Void) {
        player.scheduleBuffer(pcm, completionCallbackType: .dataRendered) { _ in rendered() }
    }

    func stop() {
        guard connectedFormat != nil else { return }
        player.stop()
        engine.stop()
    }
}
