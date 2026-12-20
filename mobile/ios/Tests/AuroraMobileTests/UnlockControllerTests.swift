// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import Foundation
import XCTest
@testable import AuroraMobileKit

@MainActor
final class InMemoryUnlockSecretStore: AuroraUnlockSecretStoring {
    private var passwords: [AuroraUnlockSecretKey: String] = [:]

    func hasPassword(for key: AuroraUnlockSecretKey) throws -> Bool { passwords[key] != nil }

    func savePassword(_ password: String, for key: AuroraUnlockSecretKey) throws {
        guard key.isValid else { throw AuroraUnlockSecretError.invalidKey }
        guard validUnlockPassword(password) else { throw AuroraUnlockSecretError.invalidPassword }
        passwords[key] = password
    }

    func loadPassword(for key: AuroraUnlockSecretKey) throws -> String? { passwords[key] }

    func clearPassword(for key: AuroraUnlockSecretKey) throws { passwords[key] = nil }
}

final class UnlockControllerTests: XCTestCase {
    private static let curtain = AuroraAgentLockState(rawLocked: true, sessionStateKnown: true)
    private static let unfocused = AuroraAgentLockState(rawLocked: true, supported: true,
        focusSupported: true, sessionStateKnown: true)
    private static let focused = AuroraAgentLockState(rawLocked: true, supported: true,
        focusSupported: true, passwordFocused: true, sessionStateKnown: true)
    private static let legacy = AuroraAgentLockState(rawLocked: true, supported: true)
    private static let open = AuroraAgentLockState(rawLocked: false, supported: true, sessionStateKnown: true)

    @MainActor
    func testCurtainWakeThenFocusThenDirectUnlock() async throws {
        let script = try Script([Self.curtain, Self.unfocused, Self.focused, Self.open])
        let controller = script.controller()
        controller.startAuto(script.target(windows: true))
        await wait { !controller.isBusy }
        XCTAssertEqual(script.events, [.query, .down(0x20), .up(0x20), .delay(10),
            .query, .delay(10), .query, .text, .delay(80), .down(0x0D), .up(0x0D), .delay(15), .query])
        XCTAssertEqual(controller.status, "远端桌面已解锁")
        XCTAssertEqual(script.lastLock, Self.open)
    }

    @MainActor
    func testCurtainTimeoutNeverSendsPassword() async throws {
        let script = try Script(Array(repeating: Self.curtain, count: 4))
        let controller = script.controller()
        controller.startAuto(script.target(windows: true))
        await wait { !controller.isBusy }
        XCTAssertEqual(script.events, [.query, .down(0x20), .up(0x20),
            .delay(10), .query, .delay(10), .query, .delay(10), .query])
        XCTAssertEqual(controller.status, "未检测到锁屏密码框聚焦，请手动解锁")
    }

    @MainActor
    func testWindowsFallbackSequenceAndManualAfterAuto() async throws {
        let script = try Script([Self.legacy, Self.open, Self.focused, Self.open])
        let controller = script.controller()
        let target = script.target(windows: true)
        controller.startAuto(target)
        await wait { !controller.isBusy }
        let first: [Script.Event] = [.query, .down(0x20), .up(0x20), .delay(480),
            .down(0xA2), .down(0x41), .up(0x41), .up(0xA2), .down(0x08), .up(0x08),
            .delay(60), .text, .delay(80), .down(0x0D), .up(0x0D), .delay(15), .query]
        XCTAssertEqual(script.events, first)
        controller.startAuto(target)
        XCTAssertFalse(controller.isBusy)
        XCTAssertEqual(script.events, first)
        controller.startManual(target)
        await wait { !controller.isBusy }
        XCTAssertEqual(script.events, first + [.query, .text, .delay(80), .down(0x0D), .up(0x0D), .delay(15), .query])
        XCTAssertEqual(controller.status, "远端桌面已解锁")
        controller.resetSession()
        script.replies = [Self.open]
        let beforeResetAttempt = script.events.count
        controller.startAuto(target)
        await wait { !controller.isBusy }
        XCTAssertEqual(script.events.count, beforeResetAttempt + 1)
        XCTAssertEqual(script.events.last, .query)
        XCTAssertNil(controller.status)
    }

    @MainActor
    func testMacGenericFallback() async throws {
        let script = try Script([Self.legacy, Self.open])
        let controller = script.controller()
        controller.startManual(script.target(windows: false))
        await wait { !controller.isBusy }
        XCTAssertEqual(script.events, [.query, .down(0x08), .up(0x08), .delay(450),
            .text, .delay(80), .down(0x0D), .up(0x0D), .delay(15), .query])
        XCTAssertEqual(controller.status, "远端桌面已解锁")
    }

    @MainActor
    func testPlaybackLossCancelsDelayedSecretAndDoesNotRetryAuto() async throws {
        let script = try Script([Self.legacy])
        script.blockDelay = 480
        let controller = script.controller()
        let target = script.target(windows: true)
        controller.startAuto(target)
        await wait { script.events.contains(.delay(480)) }
        controller.playbackLost()
        controller.startAuto(target)
        XCTAssertFalse(controller.isBusy)
        XCTAssertEqual(script.events, [.query, .down(0x20), .up(0x20), .delay(480)])
        // A fresh manual attempt remains possible on a replacement transport.
        script.replies = [Self.focused, Self.open]
        controller.startManual(target)
        await wait { !controller.isBusy }
        XCTAssertEqual(script.events.filter { $0 == .text }.count, 1)
        XCTAssertEqual(controller.status, "远端桌面已解锁")
    }

    @MainActor
    func testWakeRejectionAndUnknownLockState() async throws {
        let script = try Script([Self.curtain, AuroraAgentLockState(rawLocked: false)])
        script.rejectKey = true
        let controller = script.controller()
        let target = script.target(windows: true)
        controller.startManual(target)
        await wait { !controller.isBusy }
        XCTAssertEqual(controller.status, "播放进程拒绝了自动解锁请求，密码未发送")
        XCTAssertEqual(script.events, [.query, .down(0x20)])
        controller.startManual(target)
        await wait { !controller.isBusy }
        XCTAssertEqual(controller.status, "无法确认远端锁屏状态，请手动解锁")
        XCTAssertEqual(script.events.last, .query)
    }

    @MainActor
    func testVerificationFailureAfterThreeLockedReplies() async throws {
        let script = try Script([Self.focused, Self.focused, Self.focused, Self.focused])
        let controller = script.controller()
        controller.startManual(script.target(windows: true))
        await wait { !controller.isBusy }
        XCTAssertEqual(script.events, [.query, .text, .delay(80), .down(0x0D), .up(0x0D),
            .delay(15), .query, .delay(15), .query, .delay(15), .query])
        XCTAssertEqual(controller.status, "自动解锁未成功，请手动输入密码")
    }

    @MainActor
    func testFocusDeadlineCancelsOutstandingQuery() async throws {
        let script = try Script([Self.curtain])
        script.stallEmptyQuery = true
        let controller = script.controller()
        controller.startAuto(script.target(windows: true))
        await wait(timeout: .seconds(4)) { !controller.isBusy }
        XCTAssertEqual(controller.status, "无法确认远端锁屏状态，请手动解锁")
        XCTAssertEqual(script.events, [.query, .down(0x20), .up(0x20), .delay(10), .query])
    }

    @MainActor
    func testCredentialScopeAndValidation() throws {
        let store = InMemoryUnlockSecretStore()
        let key = AuroraUnlockSecretKey(tailnetId: "net", ownerId: "owner", hostId: "host")
        let other = [AuroraUnlockSecretKey(tailnetId: "other", ownerId: "owner", hostId: "host"),
                     .init(tailnetId: "net", ownerId: "other", hostId: "host"),
                     .init(tailnetId: "net", ownerId: "owner", hostId: "other")]
        XCTAssertFalse(try store.hasPassword(for: key))
        let password = String(repeating: "中", count: 170) + "ab"
        try store.savePassword(password, for: key)
        XCTAssertTrue(try store.hasPassword(for: key))
        XCTAssertEqual(try store.loadPassword(for: key), password)
        for alternative in other {
            XCTAssertNotEqual(key.account, alternative.account)
            XCTAssertNotEqual(key.preferenceKey, alternative.preferenceKey)
            XCTAssertNil(try store.loadPassword(for: alternative))
        }
        for invalid in ["", "a\n", "a\0b", "\u{2028}", String(repeating: "a", count: 513)] {
            XCTAssertThrowsError(try store.savePassword(invalid, for: key))
            XCTAssertEqual(try store.loadPassword(for: key), password)
        }
        try store.savePassword("replacement", for: key)
        XCTAssertEqual(try store.loadPassword(for: key), "replacement")
        try store.clearPassword(for: key)
        XCTAssertFalse(try store.hasPassword(for: key))
    }

    func testAccountScopeUsesStableTailnetOwnerAndPeerIDs() throws {
        let json = #"{"BackendState":"Running","CurrentTailnet":{"StableID":"tailnet-stable"},"Self":{"ID":"self-stable","UserID":9007199254740993},"TailscaleIPs":["100.64.0.1"]}"#
        let raw = try JSONDecoder().decode(AuroraUnlockAccountScope.Status.self, from: Data(json.utf8))
        var profile = AccountProfile(id: "local-profile", name: "Name", login: "alice", network: "display-net",
                                     address: "100.64.0.1")
        let scope = try XCTUnwrap(AuroraUnlockAccountScope(status: raw, profile: profile))
        XCTAssertEqual(scope.key(for: "peer-stable"),
                       .init(tailnetId: "tailnet-stable", ownerId: "9007199254740993", hostId: "peer-stable"))
        profile.address = "100.64.0.2"
        XCTAssertNil(AuroraUnlockAccountScope(status: raw, profile: profile))
    }

    @MainActor
    func testStatusClearsAfterCompletion() async throws {
        let script = try Script([Self.focused, Self.open])
        let controller = script.controller()
        controller.startAuto(script.target(windows: true))
        await wait { !controller.isBusy }
        XCTAssertEqual(controller.status, "远端桌面已解锁")
        await wait(timeout: .seconds(6)) { controller.status == nil }
    }

    func testUnlockKeyEncodingMatchesDesktop() {
        XCTAssertEqual(AuroraAppleStreamEngine.unlockKeyCode(Int32(AU_WAKE_SPACE_VK)), Int16(bitPattern: 0x8020))
        XCTAssertEqual(AuroraAppleStreamEngine.unlockKeyCode(Int32(AU_CTRL_LEFT_VK)), Int16(bitPattern: 0x80A2))
        XCTAssertEqual(AuroraAppleStreamEngine.unlockKeyCode(Int32(AU_KEY_A_VK)), Int16(bitPattern: 0x8041))
        XCTAssertEqual(AuroraAppleStreamEngine.unlockKeyCode(Int32(AU_WAKE_BACKSPACE_VK)), Int16(bitPattern: 0x8008))
        XCTAssertEqual(AuroraAppleStreamEngine.unlockKeyCode(Int32(AU_ENTER_VK)), Int16(bitPattern: 0x800D))
    }

    @MainActor
    private func wait(timeout: Duration = .seconds(2), until condition: () -> Bool) async {
        let deadline = ContinuousClock.now.advanced(by: timeout)
        while !condition(), ContinuousClock.now < deadline {
            try? await Task.sleep(for: .milliseconds(1))
        }
        XCTAssertTrue(condition(), "unlock controller did not reach expected state")
    }
}

@MainActor
private final class Script {
    enum Event: Equatable {
        case query, down(Int32), up(Int32), delay(Int32), text
    }

    let key = AuroraUnlockSecretKey(tailnetId: "net", ownerId: "owner", hostId: "peer")
    let secrets = InMemoryUnlockSecretStore()
    let password = " 密码! "
    var replies: [AuroraAgentLockState?]
    var events: [Event] = []
    var lastLock: AuroraAgentLockState?
    var blockDelay: Int32?
    var rejectKey = false
    var stallEmptyQuery = false

    init(_ replies: [AuroraAgentLockState?]) throws {
        self.replies = replies
        try secrets.savePassword(password, for: key)
    }

    func controller() -> AuroraUnlockController {
        AuroraUnlockController(secrets: secrets,
            config: .init(verify_delay_ms: 15, focus_poll_ms: 10, max_focus_polls: 3, remote_is_windows: false),
            delay: { [weak self] milliseconds in
                self?.events.append(.delay(milliseconds))
                if self?.blockDelay == milliseconds { try await Task.sleep(for: .seconds(10)) }
                try Task.checkCancellation()
            }, lockChanged: { [weak self] in self?.lastLock = $0 })
    }

    func target(windows: Bool) -> AuroraUnlockController.Target {
        .init(key: key, remoteWindows: windows, current: { true }, queryLockState: { [self] in
            events.append(.query)
            if replies.isEmpty {
                if stallEmptyQuery { try? await Task.sleep(for: .seconds(10)) }
                else { XCTFail("unexpected lock query") }
                return nil
            }
            return replies.removeFirst()
        }, sendKey: { [self] vk, down in
            events.append(down ? .down(vk) : .up(vk))
            return !rejectKey
        }, sendUtf8Text: { [self] text in
            XCTAssertEqual(text, password)
            events.append(.text)
            return true
        })
    }
}
