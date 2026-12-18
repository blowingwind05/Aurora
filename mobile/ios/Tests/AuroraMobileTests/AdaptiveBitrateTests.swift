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
