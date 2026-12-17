// SPDX-License-Identifier: GPL-3.0-only
import AVFoundation
import XCTest
@testable import AuroraMobileKit

final class AuroraStreamAudioTests: XCTestCase {
    // One raw stereo Opus packet each, encoded from a 600 Hz tone at 48 kHz.
    private let fiveMS = Data(base64Encoded:
        "7Hz6vVK5kklkf/pQf4eWApXMRywFJkt469K0GfqpIsSrC8mBKkYYovMtxmnaQwtGyoAdK388hGeuocsaTwYiHPpBmZ2Jv7L1SJSZkV3jlIMX2Hjziu1Xqf67dvB5pwFkbX6+gP8P+vA=")!
    private let tenMS = Data(base64Encoded:
        "9LUIkfkzGHIjGuWLISVHZc2y2q0eAE8pIz84q77W4SoJevpXCQUsbS1rIb1iyJvg78P5YvjUyHkCI9ei/igfftb2mZJh62yqHAv6IyUVdn44LxHprPVs0IKcpAOMSQ58AOmfCEaTwYuocsuocsTgpftathBmZ2iHPoiHPo4QV96pEuBrWt2MBmptjOdgTji9ug50F8pbUGQGgRWu1eQFx9HS1jGkYNmvFV6QmxPabfhLU0gzYYdsm+BuoloE2pbEktgbV9BrQB6rEA==")!

    // Only replace the hardware sink. The actual system Opus converter runs.
    private final class Sink: AuroraStreamAudioOutput {
        var isRunning = false
        var volume: Float = 0
        var gains: [Float] = []
        var buffers: [AVAudioPCMBuffer] = []
        var completions: [@Sendable () -> Void] = []
        let scheduled = DispatchSemaphore(value: 0)

        func start(format: AVAudioFormat, volume: Float) -> Bool {
            self.volume = volume
            isRunning = true
            return true
        }

        func schedule(_ pcm: AVAudioPCMBuffer, rendered: @escaping @Sendable () -> Void) {
            gains.append(volume)
            buffers.append(pcm)
            completions.append(rendered)
            scheduled.signal()
        }

        func stop() { isRunning = false }
    }

    private func configure(_ audio: AuroraStreamAudio, frames: Int32 = 480, channels: Int32 = 2) {
        let head = AuroraNativeBridge.shared.buildOpusHead(sampleRate: 48_000, channelCount: channels)
        audio.configure(sampleRate: 48_000, channels: channels, samplesPerFrame: frames, opusHead: head)
    }

    func testDecodeAndReconfigure() throws {
        let sink = Sink()
        let audio = AuroraStreamAudio(output: sink)
        audio.beginSession(watchOnly: false)
        configure(audio, frames: 240)
        audio.submit(fiveMS)
        configure(audio)
        audio.submit(tenMS)
        audio.stop()

        XCTAssertEqual(sink.buffers.map(\.frameLength), [240, 480])
        let pcm = try XCTUnwrap(sink.buffers.last)
        XCTAssertEqual(pcm.format.sampleRate, 48_000)
        XCTAssertEqual(pcm.format.channelCount, 2)
        let samples = try XCTUnwrap(pcm.floatChannelData)
        XCTAssertTrue((0..<Int(pcm.frameLength)).contains { abs(samples[0][$0]) > 0.01 })
    }

    func testGainAndMuteRestoreWithoutAnotherSetup() {
        let sink = Sink()
        let audio = AuroraStreamAudio(output: sink)
        audio.beginSession(watchOnly: false)
        configure(audio)
        audio.submit(tenMS)
        audio.setVolume(150)
        audio.submit(tenMS)
        audio.setVolume(37)
        audio.setMuted(true)
        audio.submit(tenMS)
        audio.setMuted(false)
        audio.submit(tenMS)
        audio.stop()
        XCTAssertEqual(sink.gains, [0.8, 1, 0.37])
        XCTAssertFalse(sink.isRunning)

        audio.beginSession(watchOnly: false)
        audio.setMuted(true)
        configure(audio)
        audio.setVolume(61)
        audio.submit(tenMS)
        audio.setMuted(false)
        audio.submit(tenMS)
        audio.setVolume(-1)
        audio.submit(tenMS)
        audio.stop()
        XCTAssertEqual(sink.gains, [0.8, 1, 0.37, 0.61])
    }

    func testBoundedBuffersAndLateCompletionFromPreviousSession() throws {
        let sink = Sink()
        let audio = AuroraStreamAudio(output: sink)
        audio.beginSession(watchOnly: false)
        configure(audio)
        audio.submit(tenMS)
        audio.stop()
        let oldCompletion = try XCTUnwrap(sink.completions.first)
        XCTAssertEqual(sink.scheduled.wait(timeout: .now()), .success)

        audio.beginSession(watchOnly: false)
        configure(audio)
        for _ in 0..<4 {
            audio.submit(tenMS)
            XCTAssertEqual(sink.scheduled.wait(timeout: .now() + 2), .success)
        }
        let currentCompletion = try XCTUnwrap(sink.completions.dropFirst().first)
        oldCompletion()
        audio.submit(tenMS) // still full
        currentCompletion()
        audio.submit(tenMS) // one current buffer finished
        audio.stop()
        XCTAssertEqual(sink.buffers.count, 1 + 4 + 1)
    }

    func testIgnoreInvalidSetupWatchOnlyAndLatePackets() {
        let sink = Sink()
        let audio = AuroraStreamAudio(output: sink)
        audio.beginSession(watchOnly: true)
        configure(audio)
        audio.submit(tenMS)
        audio.beginSession(watchOnly: false)
        configure(audio, frames: -1)
        audio.submit(tenMS)
        configure(audio, channels: 6)
        audio.submit(tenMS)
        audio.stop()
        configure(audio)
        audio.submit(tenMS)
        audio.stop()
        XCTAssertTrue(sink.buffers.isEmpty)
    }

    func testBadPacketsDoNotBlockNextFrame() {
        let sink = Sink()
        let audio = AuroraStreamAudio(output: sink)
        audio.beginSession(watchOnly: false)
        configure(audio)
        audio.submit(Data())
        audio.submit(Data(repeating: 0, count: 1401))
        audio.submit(tenMS)
        audio.stop()
        XCTAssertEqual(sink.buffers.map(\.frameLength), [480])
    }
}
