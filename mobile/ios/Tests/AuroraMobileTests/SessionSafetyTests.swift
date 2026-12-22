// SPDX-License-Identifier: GPL-3.0-only
import XCTest
@testable import AuroraMobileKit

final class SessionSafetyTests: XCTestCase {
    private let pin = String(repeating: "ab", count: 32)

    func testLogicalIDRetainedOnlyForSameOwnerHostAndApp() throws {
        func bind(_ old: SessionSafetyBinding? = nil, account: String = "alice",
                  host: String = "192.168.0.3", device: String = "pc", app: Int = 1,
                  certificate: String? = nil) throws -> SessionSafetyBinding {
            try XCTUnwrap(SessionSafetyBinding(account: account, device: device, app: app, host: host,
                                               fingerprint: certificate ?? pin, continuing: old))
        }
        let initial = try bind()
        XCTAssertTrue(SessionSafetyBinding.validID(initial.id))
        XCTAssertNotEqual(initial.id, try bind().id)
        let moved = try bind(initial, host: "2001:db8::1", certificate: pin.uppercased())
        XCTAssertEqual(initial.id, moved.id)
        XCTAssertEqual(moved.host, "2001:db8::1")
        XCTAssertEqual(initial.scope.preferenceKey, moved.scope.preferenceKey)
        for next in [try bind(initial, account: "bob"), try bind(initial, device: "pc2"),
                     try bind(initial, certificate: String(repeating: "0", count: 64))] {
            XCTAssertNotEqual(initial.id, next.id)
            XCTAssertNotEqual(initial.scope.preferenceKey, next.scope.preferenceKey)
        }
        XCTAssertNotEqual(initial.id, try bind(initial, app: 2).id)
        XCTAssertNil(SessionSafetyBinding(account: "alice", device: "pc", app: 1, host: "192.168.0.3",
                                          fingerprint: "invalid", continuing: initial))
        for invalid in ["", pin, String(repeating: "A", count: 32), String(repeating: "0", count: 31) + "\n"] {
            XCTAssertFalse(SessionSafetyBinding.validID(invalid))
        }
    }

    func testCanonicalQueriesAndStrictReplies() throws {
        let binding = try XCTUnwrap(SessionSafetyBinding(account: nil, device: "pc", app: 0,
                                                         host: "192.168.0.3", fingerprint: pin))
        let cases: [(SessionSafetyAction, String)] = [
            (.status, "status"), (.set(.mute, true), "mute-on"), (.set(.mute, false), "mute-off"),
            (.set(.restore, true), "restore-on"), (.set(.restore, false), "restore-off"),
            (.set(.lock, true), "lock-on"), (.set(.lock, false), "lock-off"),
            (.gainStatus, "gain-status"), (.gain(0), "gain-0"), (.gain(100), "gain-100"), (.finish, "finish")
        ]
        for (action, expected) in cases {
            XCTAssertEqual(binding.query(action), "session=\(binding.id)&action=\(expected)")
        }
        XCTAssertNil(binding.query(.gain(-1)))
        XCTAssertNil(binding.query(.gain(101)))
        for value in 0...100 { XCTAssertEqual(parse("gain \(value)"), .gain(value)) }
        for invalid in ["gain 00", "gain +1", "gain -1", "gain 101", "gain 8\n", "ok 1 0 1 0 1",
                        "ok 1 0 1 0 1 0 1", "ok 2 0 1 1 1 1", "ok  1 0 0 1 1 1", "starting",
                        "ok 1 1 1 1 1 1\0", "OK 0 0 0 0 0 0", String(repeating: " ", count: 99)] {
            XCTAssertEqual(parse(invalid), .invalid, invalid)
        }
        XCTAssertEqual(parse("starting 0 1 0 1 1 1"), .starting)
        guard case let .ok(snapshot) = parse("ok 1 0 1 1 0 0") else { return XCTFail("invalid snapshot") }
        XCTAssertTrue(snapshot.muted)
        XCTAssertFalse(snapshot.restoreAudio)
        XCTAssertTrue(snapshot.lockOnEnd)
        XCTAssertTrue(snapshot.muteAvailable)
        XCTAssertFalse(snapshot.keepMutedAvailable)
        XCTAssertFalse(snapshot.lockAvailable)
    }

    @MainActor
    func testRestoreWaitsForReadyThenReadsBackPendingMute() async {
        let test = SafetyScript(["unavailable", "starting 0 1 0 1 1 1", "ok 0 1 0 1 1 1",
                                 "ok 0 1 1 1 1 1", "pending", "ok 1 1 1 1 1 1", "ok 1 0 1 1 1 1",
                                 "gain 100", "gain 57"])
        var saved = SessionSafetyPreferences()
        saved.switches = ["mute": true, "restore": false, "lock": true]
        saved.gain = 57
        let client = test.start(saved)
        await test.wait { client.state.gainPhase == .ready }
        XCTAssertEqual(test.sent, [.status, .status, .status, .set(.lock, true), .set(.mute, true), .status,
                                   .set(.restore, false), .gainStatus, .gain(57)])
        XCTAssertEqual(client.state.snapshot?.lockOnEnd, true)
        XCTAssertEqual(client.state.gain, 57)
        XCTAssertTrue(test.persisted.isEmpty)
        XCTAssertTrue(test.errors.isEmpty)
        XCTAssertEqual(Array(test.delays.prefix(2)), [350_000_000, 700_000_000])
    }

    @MainActor
    func testOnlyConfirmedChangesPersistAndFailedWritesAreNotReplayed() async {
        let test = SafetyScript(["ok 0 1 0 1 1 1", "gain 100", "pending", "pending", "ok 1 1 0 1 1 1",
                                 "failed", "ok 1 1 0 1 1 1", "ok 1 1 0 1 1 1",
                                 "rejected", "gain 100", "gain 23"])
        let client = test.start()
        await test.wait { client.state.gainPhase == .ready }
        client.set(.mute, enabled: true)
        client.set(.mute, enabled: true)
        XCTAssertEqual(client.state.snapshot?.muted, false)
        XCTAssertTrue(test.persisted.isEmpty)
        await test.wait { client.state.phase == .ready }
        XCTAssertEqual(test.persisted.last?.switches, ["mute": true])
        client.set(.restore, enabled: false)
        await test.wait { client.state.phase == .ready }
        client.set(.lock, enabled: true)
        await test.wait { client.state.phase == .ready }
        XCTAssertEqual(client.state.snapshot?.lockOnEnd, false)
        client.setGain(13)
        await test.wait { client.state.gainPhase == .ready }
        XCTAssertEqual(client.state.gain, 100)
        XCTAssertEqual(test.persisted.count, 1)
        XCTAssertEqual(test.errors.count, 3)
        client.setGain(23)
        await test.wait { client.state.gainPhase == .ready }
        XCTAssertEqual(test.persisted.last?.gain, 23)
        XCTAssertEqual(test.sent.filter { $0 == .set(.mute, true) }.count, 1)
    }

    @MainActor
    func testMatchingReadAfterExplicitFailureOnlyUpdatesDisplayedGain() async {
        let test = SafetyScript(["ok 0 1 0 1 1 1", "gain 80", "failed", "gain 0"])
        let client = test.start()
        await test.wait { client.state.gainPhase == .ready }
        client.setGain(0)
        await test.wait { client.state.gainPhase == .ready }
        XCTAssertEqual(client.state.gain, 0)
        XCTAssertEqual(test.sent, [.status, .gainStatus, .gain(0), .gainStatus])
        XCTAssertTrue(test.persisted.isEmpty)
        XCTAssertEqual(test.errors.count, 1)
    }

    @MainActor
    func testMissingCapabilitiesCannotMutateButGainIsIndependent() async {
        let test = SafetyScript(["ok 0 1 0 0 0 0", "gain 100", "gain 0"])
        let client = test.start()
        await test.wait { client.state.gainPhase == .ready }
        for setting in SessionSafetySetting.allCases {
            XCTAssertFalse(client.state.canChange(setting))
            client.set(setting, enabled: true)
        }
        client.setGain(0)
        await test.wait { client.state.gain == 0 }
        XCTAssertEqual(test.sent, [.status, .gainStatus, .gain(0)])
        XCTAssertEqual(test.persisted.last?.gain, 0)
    }

    @MainActor
    func testLostWriteReplyOnlyPersistsAfterMatchingReadBack() async {
        let test = SafetyScript(["ok 0 1 0 1 1 1", "gain 100", "no response", "ok 0 1 1 1 1 1",
                                 "no response", "gain 100"])
        let client = test.start()
        await test.wait { client.state.gainPhase == .ready }
        client.set(.lock, enabled: true)
        await test.wait { client.state.phase == .ready }
        client.setGain(42)
        await test.wait { client.state.gainPhase == .ready }
        XCTAssertEqual(test.sent, [.status, .gainStatus, .set(.lock, true), .status, .gain(42), .gainStatus])
        XCTAssertEqual(test.persisted.count, 1)
        XCTAssertEqual(test.persisted.last?.switches, ["lock": true])
        XCTAssertNil(test.persisted.last?.gain)
        XCTAssertEqual(client.state.gain, 100)
        XCTAssertEqual(test.errors.count, 1)
    }

    func testPreferencesDoNotCrossAccountOrCertificate() throws {
        let suite = "safety-tests." + UUID().uuidString
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        func endpoint(_ account: String, _ certificate: String) throws -> SessionSafetyBinding {
            try XCTUnwrap(SessionSafetyBinding(account: account, device: "pc", app: 1,
                                               host: "192.168.0.3", fingerprint: certificate))
        }
        var preferences = SessionSafetyPreferences()
        preferences.switches["lock"] = true
        preferences.gain = 0
        preferences.save(for: try endpoint("a", pin), defaults: defaults)
        XCTAssertEqual(SessionSafetyPreferences.load(for: try endpoint("a", pin), defaults: defaults), preferences)
        for binding in [try endpoint("b", pin), try endpoint("a", String(repeating: "3", count: 64))] {
            XCTAssertEqual(SessionSafetyPreferences.load(for: binding, defaults: defaults), SessionSafetyPreferences())
        }
    }

    @MainActor
    func testLatestSwitchPerKeySurvivesOlderSnapshot() async {
        let test = SafetyScript(["ok 0 1 0 1 1 1", "gain 100", "ok 1 1 0 1 1 1",
                                 "ok 1 1 1 1 1 1", "ok 0 1 1 1 1 1"])
        let client = test.start()
        await test.wait { client.state.canChangeGain }
        test.beforeReply = {
            client.set(.mute, enabled: false)
            client.set(.lock, enabled: true)
            client.set(.restore, enabled: false)
            client.set(.restore, enabled: true)
            XCTAssertFalse(client.state.selection(.mute))
            XCTAssertTrue(client.state.selection(.lock))
        }
        client.set(.mute, enabled: true)
        XCTAssertTrue(client.state.selection(.mute))
        XCTAssertTrue(client.state.canChange(.mute))
        await test.wait { client.state.phase == .ready }
        XCTAssertEqual(test.sent.count, 5)
        XCTAssertTrue(test.sent.contains(.set(.lock, true)))
        XCTAssertTrue(test.sent.contains(.set(.mute, false)))
        XCTAssertFalse(client.state.selection(.mute))
        XCTAssertTrue(client.state.selection(.lock))
        XCTAssertTrue(client.state.desired.isEmpty)
    }

    @MainActor
    func testUserCanOverrideAutomaticGainRestore() async {
        let test = SafetyScript(["ok 0 1 0 1 1 1", "gain 100", "gain 40", "gain 65"])
        var saved = SessionSafetyPreferences()
        saved.gain = 40
        let client = test.start(saved)
        test.onAction = { action in
            if action == .gain(40) {
                client.setGain(65)
                XCTAssertEqual(client.state.desiredGain, 65)
            }
        }
        await test.wait { client.state.gainPhase == .ready }
        test.onAction = nil
        XCTAssertEqual(test.sent, [.status, .gainStatus, .gain(40), .gain(65)])
        XCTAssertEqual(test.persisted.map { $0.gain }, [65])
    }

    @MainActor
    func testGainCoalescesAndFallsBackToLastConfirmation() async {
        let test = SafetyScript(["ok 0 1 0 1 1 1", "gain 100", "gain 20", "failed", "gain 20"])
        let client = test.start()
        await test.wait { client.state.canChangeGain }
        test.beforeReply = {
            XCTAssertTrue(client.state.canChangeGain)
            client.setGain(40)
            client.setGain(80)
            XCTAssertEqual(client.state.desiredGain, 80)
        }
        client.setGain(20)
        await test.wait { client.state.gainPhase == .ready }
        XCTAssertEqual(test.sent, [.status, .gainStatus, .gain(20), .gain(80), .gainStatus])
        XCTAssertNil(client.state.desiredGain)
        XCTAssertEqual(client.state.gain, 20)
        XCTAssertEqual(test.persisted.last?.gain, 20)
    }

    @MainActor
    func testOldHostTransportFailureAndRevocation() async {
        let legacy = SafetyScript(["unsupported", "unsupported"])
        let old = legacy.start()
        await legacy.wait { old.state.phase == .unsupported }
        XCTAssertNil(old.state.snapshot)
        XCTAssertFalse(old.state.canChange(.lock))
        let silent = SafetyScript(Array(repeating: "no response", count: 5))
        let unavailable = silent.start()
        await silent.wait { unavailable.state.phase == .unconfirmed }
        XCTAssertNil(unavailable.state.snapshot)
        let test = SafetyScript(["ok 0 1 0 1 1 1", "gain 100", "ok 0 1 1 1 1 1"])
        let client = test.start()
        await test.wait { client.state.gainPhase == .ready }
        test.beforeReply = {
            client.set(.mute, enabled: true)
            client.revoke()
            XCTAssertTrue(client.state.desired.isEmpty)
        }
        client.set(.lock, enabled: true)
        await test.wait { test.sent.count == 3 }
        XCTAssertTrue(test.persisted.isEmpty)
        XCTAssertEqual(client.state.snapshot?.lockOnEnd, false)
    }
}

private func parse(_ wire: String) -> SessionSafetyReply {
    SessionSafetyReply.parse(Data(wire.utf8))
}

@MainActor
private final class SafetyScript {
    private var replies: [String]
    var sent: [SessionSafetyAction] = []
    var persisted: [SessionSafetyPreferences] = []
    var errors: [String] = []
    var delays: [UInt64] = []
    var onAction: ((SessionSafetyAction) -> Void)?
    var beforeReply: (() -> Void)?

    init(_ replies: [String]) { self.replies = replies }

    func start(_ saved: SessionSafetyPreferences = .init()) -> SessionSafetyController {
        let binding = SessionSafetyBinding(account: "a", device: "pc", app: 1, host: "192.168.0.3",
                                           fingerprint: String(repeating: "b", count: 64))!
        let client = SessionSafetyController(
            binding: binding, preferences: saved, current: { true }, publish: { _ in },
            persist: { self.persisted.append($0) }, report: { self.errors.append($0) },
            send: { action in
                self.sent.append(action)
                self.onAction?(action)
                guard !self.replies.isEmpty else {
                    XCTFail("unexpected request: \(action)")
                    return .invalid
                }
                let wire = self.replies.removeFirst()
                self.beforeReply?()
                self.beforeReply = nil
                return wire == "no response" ? .noResponse : parse(wire)
            }, delay: { self.delays.append($0) })
        client.refresh()
        return client
    }

    func wait(_ done: () -> Bool) async {
        for _ in 0..<1000 {
            if done() { return }
            await Task.yield()
        }
        XCTFail("did not settle after \(sent)")
    }
}
