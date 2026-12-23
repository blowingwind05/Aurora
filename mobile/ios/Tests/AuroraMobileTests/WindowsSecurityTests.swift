// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import XCTest
@testable import AuroraMobileKit

final class WindowsSecurityTests: XCTestCase {
    func testSecurityIsADedicatedWindowsAction() {
        XCTAssertEqual(StreamPCLayout.shortcut(["Ctrl", "Alt", "Del"], mac: false), .security)
        XCTAssertNil(StreamPCLayout.shortcut(["Ctrl", "Alt", "Del"], mac: true))
        XCTAssertNil(StreamPCLayout.shortcut(["Ctrl", "Alt", "Del", "S"], mac: false))
        XCTAssertEqual(StreamPCLayout.shortcut(["Win", "L"], mac: false), .lock)
        XCTAssertEqual(StreamPCLayout.shortcut(["Ctrl", "Cmd", "Q"], mac: true), .lock)
    }

    func testSessionAndFocusEligibility() {
        var session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "PC", platform: "Windows", online: true))
        let epoch = UUID()
        session.displayEpoch = epoch
        session.playbackActive = true
        XCTAssertFalse(WindowsSecurityRequest.eligible(session, epoch: epoch, hardware: false))
        XCTAssertTrue(WindowsSecurityRequest.eligible(session, epoch: epoch, hardware: true))
        session.extendedKeyboardVisible = true
        XCTAssertTrue(WindowsSecurityRequest.eligible(session, epoch: epoch, hardware: false))
        XCTAssertFalse(WindowsSecurityRequest.eligible(session, epoch: UUID(), hardware: true))
        session.watchOnly = true
        XCTAssertFalse(WindowsSecurityRequest.eligible(session, epoch: epoch, hardware: true))
        session.watchOnly = false
        session.switchingDisplay = true
        XCTAssertFalse(WindowsSecurityRequest.eligible(session, epoch: epoch, hardware: false))
        session.switchingDisplay = false
        session.device.platform = "macOS"
        XCTAssertFalse(WindowsSecurityRequest.eligible(session, epoch: epoch, hardware: true))
    }

    func testExactChordOnly() {
        for mods in 0...15 {
            for sticky in 0...15 {
                XCTAssertEqual(WindowsSecurityRequest.matches(vk: 46, modifiers: mods, sticky: sticky),
                               (mods | sticky) == 6)
            }
        }
        for vk in [8, 44, 45, 47, 0x802e] {
            XCTAssertFalse(WindowsSecurityRequest.matches(vk: vk, modifiers: 6, sticky: 0))
        }
    }

    func testPolicyDisabledIsExactAndExclusiveToSuccessfulSASResponse() {
        typealias Reply = WindowsSecurityRequest.Reply
        let policy = Data("policy-disabled".utf8)
        XCTAssertTrue(WindowsSecurityRequest.acceptsContentType("text/plain; charset=utf-8"))
        XCTAssertFalse(WindowsSecurityRequest.acceptsContentType(nil))
        XCTAssertFalse(WindowsSecurityRequest.acceptsContentType("text/html"))
        XCTAssertFalse(WindowsSecurityRequest.acceptsContentType("text/plain-extra"))
        XCTAssertEqual(Reply.parse(status: 200, body: policy), .policyDisabled)
        XCTAssertEqual(Reply.policyDisabled.message, "被控电脑的系统策略未允许发送 Ctrl+Alt+Del。")
        XCTAssertEqual(SessionSafetyReply.parse(policy), .invalid)
        for status in [201, 204, 400, 403, 404, 500] {
            XCTAssertNotEqual(Reply.parse(status: status, body: policy), .policyDisabled)
        }
        for text in ["policy-disabled\n", " policy-disabled", "Policy-disabled", "policy-disabled\0"] {
            XCTAssertEqual(Reply.parse(status: 200, body: Data(text.utf8)), .unconfirmed)
        }
    }

    func testStrictAcknowledgment() {
        typealias Reply = WindowsSecurityRequest.Reply
        let ok = Data("requested".utf8)
        XCTAssertNil(Reply.parse(status: 200, body: ok).message)
        for status in [201, 204, 301, 400, 401, 403, 404, 409, 429, 500, 503] {
            XCTAssertNotNil(Reply.parse(status: status, body: ok).message)
        }
        for text in ["", "Requested", "requested\n", "requested\0", "pending", "ok", "failed", "unsupported"] {
            XCTAssertNotNil(Reply.parse(status: 200, body: Data(text.utf8)).message)
        }
    }

    // No URLSession, real endpoint or OS input. The injected closure is the
    // only transport this controller can use in these tests.
    @MainActor private final class Mock {
        var valid = true
        var focused = true
        var reports: [String] = []
        var calls = 0
        lazy var controller = SessionSafetyController(
            binding: SessionSafetyBinding(account: "test", device: "pc", app: 1, host: "192.0.2.1",
                                           fingerprint: String(repeating: "ab", count: 32))!,
            preferences: .init(), current: { [weak self] in self?.valid == true },
            publish: { _ in XCTFail("Unexpected settings mutation") },
            persist: { _ in XCTFail("Unexpected preference update") },
            report: { [weak self] text in self?.reports.append(text) },
            send: { _ in XCTFail("Unexpected settings transport"); return .invalid },
            delay: { _ in XCTFail("Unexpected retry") })

        func submit(_ reply: WindowsSecurityRequest.Reply) -> Task<Void, Never>? {
            controller.requestWindowsSecurity(focused: { [weak self] in self?.focused == true }) { request in
                self.calls += 1
                XCTAssertTrue(request.current())
                XCTAssertEqual(request.method, "POST")
                XCTAssertNil(request.body)
                XCTAssertEqual(request.path, "aurora-session-safety")
                XCTAssertEqual(request.binding, self.controller.binding)
                XCTAssertEqual(request.query, "session=\(self.controller.binding.id)&action=sas")
                var parsed = aurora_safety_request_t()
                XCTAssertTrue(request.query.withCString { aurora_safety_request($0, request.query.utf8.count, &parsed) })
                XCTAssertEqual(parsed.option, Int32(AURORA_SAFETY_SAS))
                return reply
            }
        }
    }

    @MainActor func testNoSuccessToastRetryOrQueuedRepeat() async throws {
        let mock = Mock()
        let first = try XCTUnwrap(mock.submit(.requested))
        await first.value
        XCTAssertEqual(mock.calls, 1)
        XCTAssertTrue(mock.reports.isEmpty)
        let second = try XCTUnwrap(mock.submit(.unconfirmed))
        XCTAssertNil(mock.submit(.requested))
        await second.value
        XCTAssertEqual(mock.calls, 2)
        XCTAssertEqual(mock.reports.count, 2)
        XCTAssertEqual(mock.reports.last, WindowsSecurityRequest.Reply.unconfirmed.message)
    }

    @MainActor func testPolicyNoticeIsShownOnceWithoutRetry() async throws {
        let mock = Mock()
        let task = try XCTUnwrap(mock.submit(.policyDisabled))
        await task.value
        XCTAssertEqual(mock.calls, 1)
        XCTAssertEqual(mock.reports, ["被控电脑的系统策略未允许发送 Ctrl+Alt+Del。"])
    }

    @MainActor func testLosingFocusDuringPostSuppressesStaleReport() async throws {
        let mock = Mock()
        let task = try XCTUnwrap(mock.controller.requestWindowsSecurity(focused: { mock.focused }) { request in
            mock.calls += 1
            mock.focused = false
            XCTAssertFalse(request.current())
            return .policyDisabled
        })
        await task.value
        XCTAssertEqual(mock.calls, 1)
        XCTAssertTrue(mock.reports.isEmpty)
    }

    @MainActor func testNoSendAfterRevocationOrFocusLoss() async throws {
        let mock = Mock()
        mock.focused = false
        XCTAssertNil(mock.submit(.requested))
        mock.focused = true
        let stale = try XCTUnwrap(mock.submit(.requested))
        mock.valid = false
        await stale.value
        mock.valid = true
        let cancelled = try XCTUnwrap(mock.submit(.requested))
        mock.controller.revoke()
        await cancelled.value
        XCTAssertEqual(mock.calls, 0)
    }
}
