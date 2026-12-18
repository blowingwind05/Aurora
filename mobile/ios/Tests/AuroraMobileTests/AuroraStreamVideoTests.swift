// SPDX-License-Identifier: GPL-3.0-only
import AVFoundation
import VideoToolbox
import XCTest
@testable import AuroraMobileKit

final class AuroraStreamVideoTests: XCTestCase {
    // Locally encoded solid 128x96 YUV420, IDR and P, no files or network required.
    private static let avc = "AAAAAWdCwAraCDaEAAADAAQAAAMA8jxImoAAAAABaM4PyAAAAAFliIQ6JigACF7JycnJycnJ11111111111111111111111111111111111111114A=="
    private static let avcDelta = "AAAAAUGaIC6BjA=="
    private static let hevc = "AAAAAUABDAH//wFgAAADAJAAAAMAAAMAHroCQAAAAAFCAQEBYAAAAwCQAAADAAADAB6gECBhZbpKTC5oCAAAAwAIAAADAPBAAAAAAUQBwHGBEgAAAAEoAa3g0Rf/lDcyLuuu2nGf8A=="
    private static let hevcDelta = "AAAAAQIB0Al4gRyVgCeg"

    func testCodecNegotiationAndUnsupportedSetup() {
        XCTAssertFalse(AuroraAppleStreamEngine.detectHardwareCodecs().av1)
        for preference in UInt8(0)...3 {
            for hardware in [false, true] {
                let mask = AuroraVideoCodec.plan(preference: preference, server: 0x7F0301, hdr: true, hevc: hardware).formats
                XCTAssertNotEqual(mask, 0)
                XCTAssertEqual(mask & ~0x0301, 0)
                if !hardware || preference == 1 { XCTAssertEqual(mask, 1) }
            }
        }
        let fallback = AuroraVideoCodec.plan(preference: 3, server: 0x70101, hdr: true, hevc: true)
        XCTAssertEqual(fallback.formats, 0x0101)
        XCTAssertFalse(fallback.hdr)
        XCTAssertFalse(fallback.yuv444)
        XCTAssertEqual(AuroraVideoCodec.plan(preference: 0, server: 1, hdr: true, hevc: true).formats, 1)
        XCTAssertEqual(HostResolutionMode.p1080.resolveDimensions(hostWidth: 3440, hostHeight: 1440).width, 2580)
        XCTAssertNil(AuroraVideoCodec(format: 0x1000))
        XCTAssertNil(AuroraVideoCodec(format: 0x0004))
        XCTAssertEqual(AuroraVideoCodec(format: 0x0200), .hevc)
    }

    func testAnnexBConvertsMultipleSlicesAndPreservesEscapes() throws {
        let data = Data([0,0,0,1, 0x67,1, 0,0,1, 0x68,2, 0,0,0,1, 6,0,0,3,1,
                         0,0,1, 0x65,4, 0,0,1, 0x65,5, 0,0])
        let unit = try XCTUnwrap(AuroraVideoAccessUnit(data, codec: .h264))
        XCTAssertTrue(unit.randomAccess)
        XCTAssertEqual(unit.parameters, [Data([0x67,1]), Data([0x68,2])])
        XCTAssertEqual(unit.picture, Data([0,0,0,5, 6,0,0,3,1, 0,0,0,2, 0x65,4, 0,0,0,2, 0x65,5]))
        let hevc = try XCTUnwrap(AuroraVideoAccessUnit(Data([0,0,1, 0x02,1,42]), codec: .hevc))
        XCTAssertFalse(hevc.randomAccess)
        XCTAssertEqual(hevc.picture, Data([0,0,0,3, 0x02,1,42]))
    }

    func testRejectsMissingOrCorruptPicture() {
        let invalid: [[UInt8]] = [
            [], [1,0x65,2], [0,0,1], [0,0,1,0x65], [0,0,1,0xe5,5],
            [0,0,1,0x67,1,0,0,1,0x65,1], [0,0,1,0x67,1,0,0,1,0x68,1],
            [0,0,1,0x65,1,0,0,1,0x41,2], [0,0,1,0x65,1,0,0,1]
        ]
        for bytes in invalid {
            XCTAssertNil(AuroraVideoAccessUnit(Data(bytes), codec: .h264), "\(bytes)")
        }
        XCTAssertNil(AuroraVideoAccessUnit(Data([0,0,1,2,0,1]), codec: .hevc))
    }

    func testH264VideoToolboxOutput() throws {
        try decode(.h264, Self.avc, Self.avcDelta)
    }

    func testHEVCVideoToolboxOutput() throws {
        let fixture = try XCTUnwrap(Data(base64Encoded: Self.hevc))
        let unit = try XCTUnwrap(AuroraVideoAccessUnit(fixture, codec: .hevc))
        XCTAssertEqual(unit.parameters.count, 3)
        XCTAssertNotNil(unit.description(for: .hevc))
        try XCTSkipUnless(VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC), "HEVC not negotiated here")
        try decode(.hevc, Self.hevc, Self.hevcDelta)
    }

    private func decode(_ codec: AuroraVideoCodec, _ first: String, _ next: String) throws {
        let decoder = AuroraVideoDecoder(codec: codec)
        let key = try XCTUnwrap(Data(base64Encoded: first))
        let delta = try XCTUnwrap(Data(base64Encoded: next))
        var timing = CMSampleTimingInfo(duration: CMTime(value: 1, timescale: 30),
            presentationTimeStamp: CMTime(value: 321, timescale: 1000), decodeTimeStamp: .invalid)
        XCTAssertNil(decoder.decode(delta, isIDR: false, timing: timing))
        let image = try XCTUnwrap(decoder.decode(key, isIDR: true, timing: timing))
        XCTAssertEqual(CVPixelBufferGetWidth(image), 128)
        XCTAssertEqual(CVPixelBufferGetHeight(image), 96)
        let sample = try XCTUnwrap(AuroraStreamVideo.displaySample(image, timing: timing))
        XCTAssertTrue(CMSampleBufferGetImageBuffer(sample) === image)
        XCTAssertEqual(CMSampleBufferGetPresentationTimeStamp(sample), timing.presentationTimeStamp)
        let flags = CMSampleBufferGetSampleAttachmentsArray(sample, createIfNecessary: false) as? [[String: Any]]
        XCTAssertEqual(flags?.first?[kCMSampleAttachmentKey_DisplayImmediately as String] as? Bool, true)
        timing.presentationTimeStamp = CMTime(value: 354, timescale: 1000)
        XCTAssertNotNil(decoder.decode(delta, isIDR: false, timing: timing))
        decoder.reset()
        XCTAssertNil(decoder.decode(delta, isIDR: false, timing: timing))
    }

    func testBarrierUsesPresentedWireNumberAndRetriesFailedSend() {
        var barrier = AuroraDisplayBarrier()
        var sends: [UInt32] = []
        barrier.arm(generation: 12, first: 1_000_000)
        barrier.displayed(999_999) { _, _ in XCTFail("Old monitor"); return true }
        barrier.displayed(1_000_004) { generation, frame in
            XCTAssertEqual(generation, 12)
            sends.append(frame)
            return false
        }
        XCTAssertTrue(barrier.pending)
        barrier.displayed(1_000_006) { _, frame in sends.append(frame); return true }
        barrier.arm(generation: 12, first: 1_000_000)
        XCTAssertFalse(barrier.pending)
        XCTAssertEqual(sends, [1_000_004, 1_000_006])
    }

    func testBarrierWraparoundAndSupersession() {
        var barrier = AuroraDisplayBarrier()
        barrier.arm(generation: 1, first: UInt32.max - 1)
        XCTAssertTrue(barrier.accepts(0))
        barrier.arm(generation: 2, first: 0)
        XCTAssertFalse(barrier.accepts(UInt32.max))
        barrier.displayed(0) { generation, number in
            XCTAssertEqual(generation, 2)
            XCTAssertEqual(number, 0)
            return true
        }
        XCTAssertFalse(barrier.pending)
        barrier.arm(generation: 3, first: 0x80000000)
        XCTAssertTrue(barrier.accepts(UInt32(bitPattern: Int32.min)))
        barrier.arm(generation: 0, first: 0)
        XCTAssertFalse(barrier.pending)
    }

    @MainActor func testStreamRejectsDeltasUntilConfiguredAndStopsAcceptingFrames() async throws {
        let video = AuroraStreamVideo()
        let key = try XCTUnwrap(Data(base64Encoded: Self.avc))
        let delta = try XCTUnwrap(Data(base64Encoded: Self.avcDelta))
        video.begin()
        video.setup(format: 0x1000, fps: 60)
        XCTAssertNotEqual(video.submit(key, number: 300, isIDR: true, ptsMs: 0), 0)
        video.setup(format: 1, fps: 60)
        XCTAssertNotEqual(video.submit(delta, number: 301, isIDR: false, ptsMs: 5), 0)
        XCTAssertEqual(video.submit(key, number: 303, isIDR: true, ptsMs: 20), 0)
        video.stop()
        XCTAssertNotEqual(video.submit(key, number: 304, isIDR: true, ptsMs: 40), 0)
    }
}
