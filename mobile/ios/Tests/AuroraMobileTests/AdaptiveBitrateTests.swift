// SPDX-License-Identifier: GPL-3.0-only
import XCTest
@testable import AuroraMobileKit

final class AdaptiveBitrateTests: XCTestCase {
    private let token = "abcdef0123456789abcdef0123456789"

    func testReadHoldAndConsumeRevisionOnSuccessOrFailure() async {
        let raw = Data("status \(token) 20000 16000 25000 4\n".utf8)
        var queries: [String] = []
        var response = raw
        func request(_ query: String) async -> Data? {
            queries.append(query)
            return response
        }
        var cached = await AuroraProtocolService.adaptiveTick(status: nil, target: -1, request: request)
        XCTAssertEqual(cached, raw)
        cached = await AuroraProtocolService.adaptiveTick(status: cached, target: 0, request: request)
        XCTAssertEqual(cached, raw)
        XCTAssertEqual(queries, ["action=status"])

        for reply in ["applied \(token) 15000 14800 25000 5", "rejected"] {
            response = Data(reply.utf8)
            queries.removeAll()
            let after = await AuroraProtocolService.adaptiveTick(status: cached, target: 15000, request: request)
            XCTAssertNil(after)
            XCTAssertEqual(queries, ["action=set&session=\(token)&revision=4&kbps=15000"])
        }
    }

    func testMissingOrInvalidStatusCannotWrite() async {
        for status in [nil, Data("invalid".utf8)] {
            let after = await AuroraProtocolService.adaptiveTick(status: status, target: 15000) { _ in
                XCTFail("Unexpected request")
                return nil
            }
            XCTAssertNil(after)
        }
    }

    func testRestoringManualCeilingRequiresExactConfirmation() async {
        let status = Data("status \(token) 12000 11800 25000 4".utf8)
        for (reply, success) in [("applied \(token) 20000 19800 25000 5", true),
                                 ("applied \(token) 20000 19800 25000 4", false),
                                 ("applied \(token) 15000 14800 25000 5", false),
                                 ("stale", false), ("rejected", false)] {
            var requests: [String] = []
            let restored = await AuroraProtocolService.restoreCeiling(20000) { query in
                requests.append(query)
                return requests.count == 1 ? status : Data(reply.utf8)
            }
            XCTAssertEqual(restored, success)
            XCTAssertEqual(requests, ["action=status", "action=set&session=\(token)&revision=4&kbps=20000"])
        }
        let clamped = await AuroraProtocolService.restoreCeiling(30000) { query in
            XCTAssertEqual(query, "action=status")
            return status
        }
        XCTAssertFalse(clamped)
    }

    func testLateStatusCannotRestoreAfterCancellation() async {
        let raw = Data("status \(token) 12000 11800 25000 4".utf8)
        let task = Task {
            await AuroraProtocolService.restoreCeiling(20000) { query in
                XCTAssertEqual(query, "action=status")
                withUnsafeCurrentTask { $0?.cancel() }
                return raw
            }
        }
        let restored = await task.value
        XCTAssertFalse(restored)
    }

    func testPendingRestoreRequiresNewRevisionBeforeSuccess() async {
        var queries: [String] = []
        let restored = await AuroraProtocolService.restoreCeiling(20000) { query in
            queries.append(query)
            switch queries.count {
            case 1: return Data("status \(self.token) 12000 11800 25000 4".utf8)
            case 2: return Data("pending".utf8)
            default: return Data("status \(self.token) 20000 19800 25000 5".utf8)
            }
        }
        XCTAssertTrue(restored)
        XCTAssertEqual(queries, ["action=status", "action=set&session=\(token)&revision=4&kbps=20000", "action=status"])
    }

    func testSwitchCancelsWaitingWriteBeforeReconciliation() async {
        let raw = Data("status \(token) 20000 16000 25000 4".utf8)
        let task = Task {
            var count = 0
            _ = await AuroraProtocolService.adaptiveTick(status: raw, target: 15000) { _ in
                count += 1
                withUnsafeCurrentTask { $0?.cancel() }
                return Data("pending".utf8)
            }
            return count
        }
        let requests = await task.value
        XCTAssertEqual(requests, 1)
    }

    func testAdaptiveSuspendsDuringChromaAndCeilingRestore() {
        var session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "PC", online: true))
        session.displayEpoch = UUID()
        XCTAssertFalse(session.canRunAdaptiveBitrate)
        session.playbackActive = true
        XCTAssertTrue(session.canRunAdaptiveBitrate)
        for target in VideoChroma.allCases {
            session.pendingChroma = target
            XCTAssertFalse(session.canRunAdaptiveBitrate)
            session.pendingChroma = nil
            XCTAssertTrue(session.canRunAdaptiveBitrate)
        }
        session.restoringBitrate = true
        XCTAssertFalse(session.canRunAdaptiveBitrate)
        XCTAssertFalse(session.canAdjustBitrate)
        session.restoringBitrate = false
        session.pendingBitrateKbps = 15000
        XCTAssertFalse(session.canRunAdaptiveBitrate)
        session.pendingBitrateKbps = nil
        XCTAssertTrue(session.canRunAdaptiveBitrate)
    }

    func testCancellationDiscardsLateStatus() async {
        let task = Task {
            await AuroraProtocolService.adaptiveTick(status: nil, target: -1) { _ in
                withUnsafeCurrentTask { $0?.cancel() }
                return Data("late".utf8)
            }
        }
        let after = await task.value
        XCTAssertNil(after)
    }
}
