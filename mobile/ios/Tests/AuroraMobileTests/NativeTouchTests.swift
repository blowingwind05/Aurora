// SPDX-License-Identifier: GPL-3.0-only
import XCTest
@testable import AuroraMobileKit

final class NativeTouchTests: XCTestCase {
    func testMenuAndPreferenceAcrossPlaybackChanges() throws {
        let profile = HostStreamProfile(hostKey: "pc", inputMode: .nativeTouch)
        let data = try JSONEncoder().encode(profile)
        let preference = try JSONDecoder().decode(HostStreamProfile.self, from: data).inputMode
        XCTAssertEqual(preference, .nativeTouch)
        XCTAssertEqual(TouchInputMode(rawValue: "多点直触 / Apple Pencil"), .directTouch)
        var session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "PC", online: true),
                                          fps: 60, bitrateKbps: 10000)
        let standard: [[TouchInputMode]] = [[.touchpad, .directTouch], [.gamingVkPlan, .virtualGamepad]]
        session.playbackActive = true
        session.displayEpoch = UUID()
        session.nativeTouchNegotiated = true
        XCTAssertEqual(session.inputModeRows, standard)
        for platform in ["macOS", "darwin", "", "unknown"] {
            session.device.platform = platform
            XCTAssertEqual(session.inputModeRows, standard)
            XCTAssertEqual(session.effectiveInputMode(preference), .directTouch)
        }
        session.device.platform = "Windows"
        XCTAssertEqual(session.inputModeRows, [[.touchpad, .directTouch], [.nativeTouch, .gamingVkPlan], [.virtualGamepad]])
        XCTAssertEqual(session.inputModeRows.flatMap { $0 }, TouchInputMode.allCases)
        XCTAssertEqual(session.effectiveInputMode(.directTouch), .directTouch)
        session.watchOnly = true
        XCTAssertEqual(session.inputModeRows, standard)
        session.watchOnly = false
        session.displayEpoch = nil
        XCTAssertEqual(session.effectiveInputMode(preference), .directTouch)
        session.nativeTouchNegotiated = false
        session.displayEpoch = UUID()
        XCTAssertEqual(session.inputModeRows, standard)
        session.nativeTouchNegotiated = true
        XCTAssertEqual(session.effectiveInputMode(preference), .nativeTouch)
        session.playbackActive = false
        XCTAssertEqual(session.inputModeRows, standard)
    }

    func testDirectDragHasOneOwnerAndNeverSendsPen() {
        var contacts = StreamContacts<Int>()
        for mode in TouchInputMode.allCases where mode != .nativeTouch {
            XCTAssertFalse(contacts.begin(0, mode: mode, pencil: true))
        }
        XCTAssertTrue(contacts.begin(1, mode: .directTouch, pencil: false))
        XCTAssertFalse(contacts.begin(2, mode: .directTouch, pencil: false))
        contacts.end(2)
        XCTAssertEqual(contacts[1], .mouse)
        contacts.end(1)
        XCTAssertNil(contacts[1])
        XCTAssertTrue(contacts.begin(3, mode: .directTouch, pencil: false))
    }

    func testNativeSlotsAndPencilAreIndependent() {
        var contacts = StreamContacts<Int>()
        for key in 0..<10 {
            XCTAssertTrue(contacts.begin(key, mode: .nativeTouch, pencil: false))
            XCTAssertEqual(contacts[key], .finger(UInt32(key)))
        }
        XCTAssertFalse(contacts.begin(10, mode: .nativeTouch, pencil: false))
        XCTAssertTrue(contacts.begin(11, mode: .nativeTouch, pencil: true))
        XCTAssertEqual(contacts[11], .pencil)
        contacts.end(3)
        XCTAssertTrue(contacts.begin(12, mode: .nativeTouch, pencil: false))
        XCTAssertEqual(contacts[12], .finger(3))
        for key in contacts.keys { contacts.end(key) }
        XCTAssertTrue(contacts.keys.isEmpty)
    }
}
