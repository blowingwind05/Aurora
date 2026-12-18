// SPDX-License-Identifier: GPL-3.0-only
import XCTest
import AuroraCoreC
@testable import AuroraMobileKit

final class PrivacySessionTests: XCTestCase {
    func testHostCanExcludeDisplayOff() throws {
        let id = UUID().uuidString
        let xml = """
        <root status_code="200"><uniqueid>\(id)</uniqueid><PairStatus>1</PairStatus>
        <hostname>Studio</hostname><appversion>7</appversion>
        <AuroraSessionPrivacy>1</AuroraSessionPrivacy>
        <AuroraSessionPrivacyDisplayOff>0</AuroraSessionPrivacyDisplayOff></root>
        """
        let info = try XCTUnwrap(AuroraProtocolService.parsePairedServerInfo(
            Data(xml.utf8), host: "127.0.0.1", expectedUUID: id, rtt: 1))
        XCTAssertTrue(info.privacy)
        XCTAssertFalse(info.privacyDisplayOff)
        var session = aurora_privacy_initial()
        XCTAssertEqual(aurora_privacy_begin(&session, Int32(AURORA_PRIVACY_DISPLAY_OFF),
                                            info.privacy, info.privacyDisplayOff), 0)
    }

    func testPinnedRepliesAndRevoke() {
        let status = Int32(AURORA_PRIVACY_STATUS)
        let save = Int32(AURORA_PRIVACY_WRITE_IMAGE)
        var session = aurora_privacy_initial()
        let first = aurora_privacy_begin(&session, status, true, true)
        let mode = AuroraProtocolService.privacyReply(action: status, status: 200, data: Data("off".utf8), apply: nil)
        XCTAssertTrue(aurora_privacy_finish(&session, first, mode, 10).accepted)
        let receipt = AuroraProtocolService.privacyReply(action: save, status: 204, data: Data(), apply: "live-update")
        XCTAssertEqual(receipt, Int32(AURORA_PRIVACY_SAVED_LIVE))
        let old = aurora_privacy_begin(&session, save, true, true)
        XCTAssertNotEqual(old, 0)
        aurora_privacy_revoke(&session)
        let next = aurora_privacy_begin(&session, status, true, true)
        XCTAssertFalse(aurora_privacy_finish(&session, old, receipt, 20).accepted)
        let missing = AuroraProtocolService.privacyReply(action: status, status: 404, data: Data(), apply: nil)
        XCTAssertTrue(aurora_privacy_finish(&session, next, missing, 30).accepted)
        XCTAssertEqual(aurora_privacy_next_read(&session, 30), 350)
        XCTAssertEqual(AuroraProtocolService.privacyReply(action: save, status: 200, data: Data(), apply: nil),
                       Int32(AURORA_PRIVACY_IMAGE_FAILED))
    }
}
