// SPDX-License-Identifier: GPL-3.0-only
import CoreVideo
import XCTest
@testable import AuroraMobileKit

final class AuroraStreamResizeTests: XCTestCase {
    // Same 128x96 AVC sequence as AuroraStreamVideoTests.
    private static let key = "AAAAAWdCwAraCDaEAAADAAQAAAMA8jxImoAAAAABaM4PyAAAAAFliIQ6JigACF7JycnJycnJ11111111111111111111111111111111111111114A=="
    private static let delta = "AAAAAUGaIC6BjA=="

    @MainActor func testAppliedKeepsNewDecoderAndFrameFloor() async throws {
        let video = AuroraStreamVideo()
        let key = try XCTUnwrap(Data(base64Encoded: Self.key))
        let delta = try XCTUnwrap(Data(base64Encoded: Self.delta))
        video.begin()
        video.setup(format: 1, fps: 30, width: 256, height: 192)
        XCTAssertTrue(video.prepareResize(width: 128, height: 96, fps: 60))
        XCTAssertTrue(video.armResize(generation: 3, firstFrame: 100, width: 128, height: 96, fps: 60))
        XCTAssertNotEqual(video.submit(delta, number: 100, isIDR: false, ptsMs: 0), 0)
        XCTAssertEqual(video.submit(key, number: 102, isIDR: true, ptsMs: 33), 0)
        XCTAssertFalse(video.finishResize(applied: true))
        XCTAssertEqual(video.submit(Data(), number: 101, isIDR: false, ptsMs: 16), 0)
        XCTAssertEqual(video.submit(delta, number: 103, isIDR: false, ptsMs: 50), 0)
        video.stop()
        XCTAssertFalse(video.finishResize(applied: false))
    }

    func testPresentationBelongsToNewDecoderAndMaySkipFirstFrame() {
        let old = NSObject(), current = NSObject()
        var barrier = AuroraDisplayBarrier()
        XCTAssertTrue(barrier.arm(generation: .max, first: .max, source: ObjectIdentifier(current)))
        barrier.displayed(2, source: ObjectIdentifier(old)) { _, _ in XCTFail("Late callback"); return true }
        barrier.displayed(.max - 1, source: ObjectIdentifier(current)) { _, _ in XCTFail("Too early"); return true }
        XCTAssertTrue(barrier.pending)
        barrier.displayed(3, source: ObjectIdentifier(current)) { _, _ in false }
        XCTAssertTrue(barrier.pending)
        barrier.displayed(4, source: ObjectIdentifier(current)) { generation, number in
            XCTAssertEqual(generation, .max)
            XCTAssertEqual(number, 4)
            return true
        }
        XCTAssertFalse(barrier.pending)
        XCTAssertTrue(barrier.arm(generation: 1, first: 5))
        XCTAssertFalse(barrier.arm(generation: .max, first: 1))
        barrier.cancel()
        XCTAssertFalse(barrier.arm(generation: 1, first: 5))
        barrier.displayed(6) { _, _ in XCTFail("Cancelled"); return true }
    }

    @MainActor func testSameSizeChromaRollbackNeverConfirmsFromDimensions() async throws {
        let video = AuroraStreamVideo()
        video.begin()
        defer { video.stop() }
        video.setup(format: 1, fps: 60, width: 128, height: 96)
        XCTAssertTrue(video.prepareResize(width: 128, height: 96, fps: 60, chroma: .c444))
        XCTAssertTrue(video.armResize(generation: 3, firstFrame: 10, width: 128, height: 96, fps: 60))
        XCTAssertFalse(video.confirmedChromaFrame)
        XCTAssertTrue(video.finishResize(applied: false))
        XCTAssertTrue(video.prepareResize(width: 128, height: 96, fps: 60, chroma: .c444))
        XCTAssertFalse(video.confirmedChromaFrame)
        var image: CVPixelBuffer?
        XCTAssertEqual(CVPixelBufferCreate(nil, 128, 96, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                                           nil, &image), kCVReturnSuccess)
        XCTAssertEqual(VideoChroma.output(try XCTUnwrap(image)), .c420)
    }

    @MainActor func testExplicitFormatCommitGatesDecoderAndRollback() async throws {
        let video = AuroraStreamVideo()
        let avc = try XCTUnwrap(Data(base64Encoded: Self.key))
        let delta = try XCTUnwrap(Data(base64Encoded: Self.delta))
        video.begin()
        defer { video.stop() }
        video.setup(format: 1, fps: 60, width: 128, height: 96)
        XCTAssertFalse(video.prepareResize(width: 128, height: 96, fps: 60, chroma: .c444, format: 512))
        XCTAssertTrue(video.prepareResize(width: 128, height: 96, fps: 60, chroma: .c420, format: 512))
        XCTAssertNotEqual(video.submit(avc, number: 5, isIDR: true, ptsMs: 0, wire: 512), 0)
        XCTAssertFalse(video.armResize(generation: 8, firstFrame: 6, width: 128, height: 96, fps: 60,
                                       commit: { _ in false }))
        XCTAssertEqual(video.liveCodec, .h264)
        XCTAssertTrue(video.armResize(generation: 8, firstFrame: 6, width: 128, height: 96, fps: 60,
                                      commit: { $0 == 512 }))
        XCTAssertEqual(video.liveCodec, .hevc)
        XCTAssertEqual(video.submit(avc, number: 5, isIDR: true, ptsMs: 0, wire: 1), 0)
        XCTAssertNotEqual(video.submit(avc, number: 6, isIDR: true, ptsMs: 1, wire: 1), 0)
        XCTAssertNotEqual(video.submit(delta, number: 7, isIDR: false, ptsMs: 2, wire: 512), 0)
        XCTAssertFalse(video.confirmedChromaFrame)
        XCTAssertTrue(video.finishResize(applied: false))
        XCTAssertEqual(video.liveCodec, .h264)
        XCTAssertTrue(video.prepareResize(width: 128, height: 96, fps: 60, chroma: .c420, format: 1))
        XCTAssertTrue(video.armResize(generation: 9, firstFrame: 10, width: 128, height: 96, fps: 60,
                                      commit: { $0 == 1 }))
        XCTAssertNotEqual(video.submit(avc, number: 10, isIDR: true, ptsMs: 3, wire: 512), 0)
        XCTAssertEqual(video.submit(avc, number: 11, isIDR: true, ptsMs: 4, wire: 1), 0)
    }

    @MainActor func testFullSetupAcceptsOnlyNegotiatedFullSampling() async throws {
        let video = AuroraStreamVideo()
        let key = try XCTUnwrap(Data(base64Encoded: ChromaSupport.av1Probes[2].1))
        video.begin()
        defer { video.stop() }
        video.setup(format: 0x4000, fps: 60, width: 256, height: 144)
        XCTAssertEqual(video.liveCodec, .av1)
        XCTAssertNotEqual(video.submit(key, number: 1, isIDR: true, ptsMs: 0, wire: 0x8000), 0)
        XCTAssertEqual(video.submit(key, number: 2, isIDR: true, ptsMs: 1, wire: 0x4000), 0)
        XCTAssertNotEqual(video.submit(key, number: 3, isIDR: true, ptsMs: 2, wire: 0x1000), 0)
        video.stop()
        video.begin()
        video.setup(format: 0x1000, fps: 60, width: 256, height: 144)
        XCTAssertNotEqual(video.submit(key, number: 4, isIDR: true, ptsMs: 3, wire: 0x4000), 0)
    }

    func testBothDecodedDimensionsMustMatch() throws {
        let format = AuroraResizeFormat(width: 128, height: 96, fps: 60)
        for (width, height) in [(128, 96), (128, 98), (130, 96)] {
            var image: CVPixelBuffer?
            XCTAssertEqual(CVPixelBufferCreate(nil, width, height, kCVPixelFormatType_32BGRA,
                                               nil, &image), kCVReturnSuccess)
            XCTAssertEqual(format.matches(try XCTUnwrap(image)), width == 128 && height == 96)
        }
    }

    @MainActor func testPrepareArmTimeoutAndRearmOnSameConnection() async throws {
        let video = AuroraStreamVideo()
        let key = try XCTUnwrap(Data(base64Encoded: Self.key))
        let delta = try XCTUnwrap(Data(base64Encoded: Self.delta))
        video.begin()
        XCTAssertFalse(video.prepareResize(width: 128, height: 96, fps: 60))
        video.setup(format: 1, fps: 30, width: 128, height: 96)
        XCTAssertFalse(video.prepareResize(width: 129, height: 96, fps: 60))
        XCTAssertFalse(video.prepareResize(width: 128, height: 96, fps: 241))
        XCTAssertEqual(video.submit(key, number: -4, isIDR: true, ptsMs: 0), 0)
        XCTAssertTrue(video.prepareResize(width: 256, height: 192, fps: 60))
        XCTAssertFalse(video.prepareResize(width: 256, height: 192, fps: 60))
        XCTAssertEqual(video.submit(delta, number: -3, isIDR: false, ptsMs: 33), 0)
        XCTAssertFalse(video.armResize(generation: 7, firstFrame: .max, width: 128, height: 96, fps: 60))
        XCTAssertTrue(video.armResize(generation: 7, firstFrame: .max, width: 256, height: 192, fps: 60))
        XCTAssertFalse(video.armResize(generation: 7, firstFrame: .max, width: 256, height: 192, fps: 60))
        XCTAssertEqual(video.submit(key, number: -2, isIDR: true, ptsMs: 66), 0)
        XCTAssertNotEqual(video.submit(delta, number: 0, isIDR: false, ptsMs: 99), 0)
        XCTAssertTrue(video.finishResize(applied: false))
        XCTAssertNotEqual(video.submit(delta, number: 1, isIDR: false, ptsMs: 132), 0)
        XCTAssertEqual(video.submit(key, number: 2, isIDR: true, ptsMs: 165), 0)
        XCTAssertTrue(video.prepareResize(width: 256, height: 192, fps: 60))
        XCTAssertFalse(video.armResize(generation: 7, firstFrame: 3, width: 256, height: 192, fps: 60))
        XCTAssertFalse(video.finishResize(applied: false))
        XCTAssertEqual(video.submit(delta, number: 3, isIDR: false, ptsMs: 198), 0)
        video.stop()
        XCTAssertFalse(video.prepareResize(width: 256, height: 192, fps: 60))
    }
}
