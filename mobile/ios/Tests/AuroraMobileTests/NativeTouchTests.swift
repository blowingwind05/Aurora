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
        let standard: [TouchInputMode] = [.touchpad, .directTouch]
        session.playbackActive = true
        session.displayEpoch = UUID()
        session.nativeTouchNegotiated = true
        XCTAssertEqual(session.inputModes, standard)
        for platform in ["macOS", "darwin", "", "unknown"] {
            session.device.platform = platform
            XCTAssertEqual(session.inputModes, standard)
            XCTAssertEqual(session.effectiveInputMode(preference), .directTouch)
        }
        session.device.platform = "Windows"
        XCTAssertEqual(session.inputModes, [.touchpad, .directTouch, .nativeTouch])
        XCTAssertEqual(session.inputModes, TouchInputMode.allCases)
        XCTAssertEqual(session.effectiveInputMode(.directTouch), .directTouch)
        session.watchOnly = true
        XCTAssertEqual(session.inputModes, standard)
        session.watchOnly = false
        session.displayEpoch = nil
        XCTAssertEqual(session.effectiveInputMode(preference), .directTouch)
        session.nativeTouchNegotiated = false
        session.displayEpoch = UUID()
        XCTAssertEqual(session.inputModes, standard)
        session.nativeTouchNegotiated = true
        XCTAssertEqual(session.effectiveInputMode(preference), .nativeTouch)
        session.playbackActive = false
        XCTAssertEqual(session.inputModes, standard)
    }

    func testRetiredModesOnlyResetInputPreference() throws {
        XCTAssertEqual(TouchInputMode.allCases.map(\.shortLabel), ["触控板", "直接触控", "原生触控"])
        XCTAssertEqual(VirtualControlMode.allCases.map(\.rawValue), ["关闭", "游戏键位", "虚拟手柄"])
        XCTAssertEqual(HostResolutionMode.drawerOptions, [.followHost, .p720, .p1080, .p1440])
        XCTAssertEqual(TouchInputMode.saved("直接触控"), .directTouch)
        for label in ["游戏键鼠轮盘", "键鼠轮盘", "游戏键位", "虚拟手柄", "unknown"] {
            XCTAssertEqual(TouchInputMode.saved(label), .touchpad)
            let json = #"{"hostKey":"pc","inputMode":"\#(label)","fps":60,"hdrEnabled":true,"activeVkPresetId":"custom"}"#
            let profile = try JSONDecoder().decode(HostStreamProfile.self, from: Data(json.utf8))
            XCTAssertEqual(profile.inputMode, .touchpad)
            XCTAssertTrue(profile.hdrEnabled)
            XCTAssertEqual(profile.activeVkPresetId, "custom")
        }
    }

    func testVirtualControlsInitiallyOff() {
        let session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "PC", online: true))
        XCTAssertEqual(session.virtualControls, .off)
    }

    func testBootstrapLicenseInAppBundle() throws {
        let url = try XCTUnwrap(Bundle.module.url(forResource: "Bootstrap-Icons-LICENSE", withExtension: "txt"))
        let license = try String(contentsOf: url, encoding: .utf8)
        XCTAssertTrue(license.contains("The Bootstrap Authors"))
        XCTAssertTrue(license.contains("The MIT License"))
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
