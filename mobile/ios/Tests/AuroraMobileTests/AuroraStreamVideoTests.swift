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
        XCTAssertEqual(AuroraAppleStreamEngine.detectHardwareCodecs().av1, AuroraVideoCodec.hardwareAV1)
        let hdr = VideoIntent(hdr: true, chroma: .c420, hdrLast: true)
        let cases: [(UInt32, Int32)] = [(1, 1), (0x301, 0x200), (0x3301, 0x2000)]
        for (local, expected) in cases {
            let plan = AuroraVideoCodec.automatic(server: 0x7F0301, local: local, intent: hdr)
            XCTAssertEqual(plan.formats, expected)
            XCTAssertEqual(plan.hdr, expected != 1)
        }
        let fallback = AuroraVideoCodec.automatic(server: 0x101, local: 0x3301, intent: hdr)
        XCTAssertEqual(fallback.formats, 0x100)
        XCTAssertFalse(fallback.hdr)
        XCTAssertFalse(fallback.yuv444)
        XCTAssertEqual(HostResolutionMode.p1080.resolveDimensions(hostWidth: 3440, hostHeight: 1440).width, 2580)
        XCTAssertEqual(AuroraVideoCodec(format: 0x1000), .av1)
        XCTAssertEqual(AuroraVideoCodec(format: 0x8000), .av1)
        XCTAssertEqual(AuroraVideoCodec(format: 0x0004), .h264)
        XCTAssertEqual(AuroraVideoCodec(format: 0x0800), .hevc)
        XCTAssertNil(AuroraVideoCodec(format: 0x0300))
        XCTAssertEqual(AuroraVideoCodec(format: 0x0200), .hevc)
    }

    func testAutomaticLaunchUsesBaseVFAndSeparateChroma() {
        let intent = VideoIntent(hdr: true, chroma: .c444, hdrLast: false)
        let capabilities = ChromaSupport(h264: true, hevc: true, hevc10: true)
        let full = AuroraVideoCodec.automatic(server: 0x7F0301, local: capabilities.formats(hardwareHEVC: true),
                                               intent: intent)
        XCTAssertEqual(full.formats, 0x200)
        XCTAssertTrue(full.hdr && full.yuv444)
        let limited = AuroraVideoCodec.automatic(server: 0x7F0301, local: capabilities.formats(hardwareHEVC: false),
                                                  intent: intent)
        XCTAssertEqual(limited.formats, 1)
        XCTAssertTrue(limited.yuv444)
        XCTAssertFalse(limited.hdr)
        XCTAssertEqual(capabilities.formats(hardwareHEVC: true) & 0xF000, 0)
        XCTAssertEqual(AuroraVideoCodec.automatic(server: 0x10000, local: 1, intent: intent).formats, 0)
        XCTAssertEqual(AuroraVideoCodec.automatic(server: 0, local: 1, intent: intent).formats, 1)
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

    func testAV1ConfigurationAndSamplesMatchMuxedOBUs() throws {
        let flags: [UInt8] = [0x0c, 0x4c, 0, 0x40]
        for (index, probe) in ChromaSupport.av1Probes.enumerated() {
            let key = try XCTUnwrap(Data(base64Encoded: probe.1))
            let unit = try XCTUnwrap(AuroraVideoAccessUnit(Data([0x12, 0]) + key, codec: .av1))
            let sequenceSize = Int(key[1]) + 2
            var config = Data([0x81, index < 2 ? 0 : 0x20, flags[index], 0])
            config.append(contentsOf: key.prefix(sequenceSize))
            XCTAssertEqual(unit.parameters, [config])
            XCTAssertTrue(unit.randomAccess)
            XCTAssertEqual(unit.picture, key)
            for length in 0..<key.count {
                XCTAssertNil(AuroraVideoAccessUnit(Data(key.prefix(length)), codec: .av1))
            }
            if #available(iOS 17, macOS 14, *) {
                let description = try XCTUnwrap(unit.description(for: .av1))
                XCTAssertEqual(CMFormatDescriptionGetMediaSubType(description), kCMVideoCodecType_AV1)
                let dims = CMVideoFormatDescriptionGetDimensions(description)
                XCTAssertEqual(dims.width, 256)
                XCTAssertEqual(dims.height, 144)
                let timing = CMSampleTimingInfo(duration: CMTime(value: 1, timescale: 60),
                                                presentationTimeStamp: .zero, decodeTimeStamp: .invalid)
                let sample = try XCTUnwrap(unit.sample(format: description, timing: timing))
                XCTAssertEqual(CMSampleBufferGetTotalSampleSize(sample), key.count)
            }
        }
        let malformed: [[UInt8]] = [[0x32, 0xff], [0x32, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80],
                              [0x32, 1, 16, 0x32, 1, 16], [0x1a, 1, 16], [0x0a, 1, 0], [0xb2, 1, 16]]
        for bad in malformed {
            XCTAssertNil(AuroraVideoAccessUnit(Data(bad), codec: .av1))
        }
    }

    func testAV1HardwareDecodeKeyAndDelta() throws {
        try XCTSkipUnless(AuroraVideoCodec.hardwareAV1, "Requires an AV1 hardware decoder")
        let supported = ChromaSupport.probe().av1Formats
        XCTAssertNotEqual(supported & 0x1000, 0)
        for (vf, fixture) in ChromaSupport.av1Probes where supported & vf != 0 {
            let decoder = AuroraVideoDecoder(codec: .av1)
            let key = try XCTUnwrap(Data(base64Encoded: fixture))
            let ten = vf & 0xA000 != 0
            let delta = try XCTUnwrap(Data(base64Encoded: ten ? "MhkwA4CA/fgGkAAkkkkKBBCAAJeCMDsiVnwg" :
                                                               "MhkwA4CA/fgGkAAWWWWKBBCAAJeCMDsiVnwg"))
            var timing = CMSampleTimingInfo(duration: CMTime(value: 1, timescale: 60),
                                            presentationTimeStamp: .zero, decodeTimeStamp: .invalid)
            XCTAssertNil(decoder.decode(delta, isIDR: false, timing: timing))
            let image = try XCTUnwrap(decoder.decode(key, isIDR: true, timing: timing))
            XCTAssertEqual(CVPixelBufferGetWidth(image), 256)
            XCTAssertEqual(CVPixelBufferGetHeight(image), 144)
            XCTAssertEqual(VideoChroma.tenBit(image), ten)
            XCTAssertEqual(VideoChroma.output(image), vf & 0xc000 == 0 ? .c420 : .c444)
            timing.presentationTimeStamp = timing.duration
            XCTAssertNotNil(decoder.decode(delta, isIDR: false, timing: timing))
        }
    }

    func testAV1LaunchRequiresMatchingProfileProof() {
        let intent = VideoIntent(hdr: false, chroma: .c444, hdrLast: false)
        let local = ChromaSupport(av1Formats: 0x5000).formats(hardwareHEVC: true)
        let wide = AuroraVideoCodec.automatic(server: 0x210101, local: local, intent: intent)
        XCTAssertEqual(wide.formats, 0x1000)
        XCTAssertTrue(wide.yuv444)
        let unknownHost = AuroraVideoCodec.automatic(server: 0x10101, local: local, intent: intent)
        XCTAssertFalse(unknownHost.yuv444)
        let unknownLocal = AuroraVideoCodec.automatic(server: 0x210101, local: 0x1101, intent: intent)
        XCTAssertFalse(unknownLocal.yuv444)
        let fallback = AuroraVideoCodec.automatic(server: 0x210101, local: 0x101, intent: intent)
        XCTAssertEqual(fallback.formats, 0x100)
        XCTAssertFalse(fallback.yuv444)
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

    @MainActor func testStaticDesktopRetriesFailedKeyOnceWithoutWaitingForDelta() async {
        for format: Int32 in [1, 0x100] {
            let video = AuroraStreamVideo()
            let retry = expectation(description: "Request a replacement key frame")
            let duplicate = expectation(description: "No repeated request after a second failure")
            duplicate.isInverted = true
            video.requestIDR = { retry.fulfill() }
            video.av1Failure = { _ in XCTFail("Only AV1 can initiate fallback") }
            video.begin()
            video.setup(format: format, fps: 60)
            // Nonempty input passes submit but has no Annex B start code.
            let invalid = Data([0xff])
            XCTAssertEqual(video.submit(invalid, number: 1, isIDR: true, ptsMs: 0), 0)
            await fulfillment(of: [retry], timeout: 2)
            video.requestIDR = { duplicate.fulfill() }
            XCTAssertEqual(video.submit(invalid, number: 2, isIDR: true, ptsMs: 16), 0)
            await fulfillment(of: [duplicate], timeout: 0.2)
            video.stop()
        }
    }

    @MainActor func testStreamRejectsDeltasUntilConfiguredAndStopsAcceptingFrames() async throws {
        let video = AuroraStreamVideo()
        let key = try XCTUnwrap(Data(base64Encoded: Self.avc))
        let delta = try XCTUnwrap(Data(base64Encoded: Self.avcDelta))
        video.begin()
        video.setup(format: 0x3000, fps: 60)
        XCTAssertNotEqual(video.submit(key, number: 300, isIDR: true, ptsMs: 0), 0)
        video.setup(format: 1, fps: 60)
        XCTAssertNotEqual(video.submit(delta, number: 301, isIDR: false, ptsMs: 5), 0)
        XCTAssertEqual(video.submit(key, number: 303, isIDR: true, ptsMs: 20), 0)
        video.stop()
        XCTAssertNotEqual(video.submit(key, number: 304, isIDR: true, ptsMs: 40), 0)
    }
}
