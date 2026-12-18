// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import XCTest
#if os(iOS)
import UIKit
import AVFoundation
#endif
@testable import AuroraMobileKit

final class AuroraPlaybackLifecycleTests: XCTestCase {
    private final class Events: @unchecked Sendable {
        private let lock = NSLock()
        private var entries = [String]()
        func add(_ value: String) { lock.withLock { entries.append(value) } }
        var all: [String] { lock.withLock { entries } }
    }

    func testInterruptedStartDrainsBeforeReplacementAndRejectsStaleCallbacks() async {
        let events = Events()
        let entered = DispatchSemaphore(value: 0)
        let interrupted = DispatchSemaphore(value: 0)
        let release = DispatchSemaphore(value: 0)
        let worker = MoonlightLifecycle(interrupt: { interrupted.signal() },
                                        teardown: { events.add("stop") })
        let first = worker.start({ _ in
            entered.signal()
            guard release.wait(timeout: .now() + 5) == .success else { return -1 }
            events.add("old returned")
            return 0 // cancellation raced a successful connection
        }, completion: { _ in events.add("stale completion") })
        XCTAssertEqual(entered.wait(timeout: .now() + 2), .success)
        worker.stop(first)
        XCTAssertEqual(interrupted.wait(timeout: .now() + 1), .success)
        // Simulate the native initialization resetting the first interrupt.
        XCTAssertEqual(interrupted.wait(timeout: .now() + 1), .success)
        let second = worker.start({ _ in events.add("new start"); return 0 },
                                  completion: { _ in events.add("connected") })
        XCTAssertTrue(events.all.isEmpty)
        release.signal()
        await worker.drain()
        worker.stop(first)
        XCTAssertNil(worker.withCurrent(first) { true })
        XCTAssertEqual(worker.withCurrent(second) { true }, true)
        XCTAssertEqual(events.all, ["old returned", "stop", "new start", "connected"])
        worker.stop(second)
        worker.stop(second)
        await worker.drain()
        XCTAssertEqual(events.all.last, "stop")
        XCTAssertEqual(events.all.count, 5)
    }

    func testQueuedStartCancelledAndFailedStartNeverStoppedTwice() async {
        let entered = DispatchSemaphore(value: 0)
        let release = DispatchSemaphore(value: 0)
        let events = Events()
        let worker = MoonlightLifecycle(interrupt: {}, teardown: { events.add("unexpected teardown") })
        worker.start({ _ in
            entered.signal()
            _ = release.wait(timeout: .now() + 5)
            return -1
        }, completion: { _ in events.add("stale") })
        XCTAssertEqual(entered.wait(timeout: .now() + 2), .success)
        let cancelled = worker.start({ _ in events.add("unexpected start"); return 0 },
                                     completion: { _ in events.add("unexpected completion") })
        worker.stop(cancelled)
        let failed = worker.start({ _ in -7 }, completion: { events.add(String($0)) })
        release.signal()
        await worker.drain()
        worker.stop(failed)
        await worker.drain()
        XCTAssertNil(worker.withCurrent(failed) { true })
        XCTAssertEqual(events.all, ["-7"])
    }

    func testLegacyConfirmationRequiresContinuousRendering() {
        var refresh = AuroraRefreshConfirmation()
        XCTAssertFalse(refresh.tick(timestamp: 1, target: 2, rendering: true))
        XCTAssertFalse(refresh.tick(timestamp: 2, target: 3, rendering: false))
        XCTAssertFalse(refresh.tick(timestamp: 5, target: 6, rendering: true))
        XCTAssertFalse(refresh.tick(timestamp: 5.5, target: 6.5, rendering: true))
        XCTAssertTrue(refresh.tick(timestamp: 6, target: 7, rendering: true))
    }

    #if os(iOS)
    @MainActor func testSingleFrameWaitsForLateAttachmentAndResetsOnStop() async throws {
        let scene = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }
            .first { $0.activationState == .foregroundActive }
        guard let scene else { throw XCTSkip("Requires a foreground iOS test host") }
        let window = UIWindow(windowScene: scene)
        let controller = UIViewController()
        window.rootViewController = controller
        window.isHidden = false
        let video = AuroraStreamVideo()
        defer {
            video.stop()
            video.layer.removeFromSuperlayer()
            window.isHidden = true
        }
        let idr = try XCTUnwrap(Data(base64Encoded:
            "AAAAAWdCwAraCDaEAAADAAQAAAMA8jxImoAAAAABaM4PyAAAAAFliIQ6JigACF7JycnJycnJ11111111111111111111111111111111111111114A=="))
        video.begin()
        video.setup(format: 1, fps: 30, width: 128, height: 96)
        XCTAssertEqual(video.submit(idr, number: 1, isIDR: true, ptsMs: 0), 0)
        try await Task.sleep(for: .milliseconds(300))
        XCTAssertFalse(video.hasVideo)
        video.layer.frame = CGRect(x: 0, y: 0, width: 128, height: 96)
        controller.view.layer.addSublayer(video.layer)
        let deadline = ContinuousClock.now + .seconds(4)
        while !video.hasVideo && ContinuousClock.now < deadline {
            try await Task.sleep(for: .milliseconds(20))
        }
        XCTAssertTrue(video.hasVideo)
        video.stop()
        XCTAssertFalse(video.hasVideo)
        video.begin()
        video.setup(format: 1, fps: 30, width: 128, height: 96)
        try await Task.sleep(for: .milliseconds(150))
        XCTAssertFalse(video.hasVideo)
    }
    #endif

    @MainActor func testDisconnectedEngineRejectsResize() {
        let engine = AuroraAppleStreamEngine()
        XCTAssertFalse(engine.armResize(generation: 1, firstFrame: 1, width: 128, height: 96, fps: 60))
        XCTAssertFalse(engine.hasVideo)
    }
}
