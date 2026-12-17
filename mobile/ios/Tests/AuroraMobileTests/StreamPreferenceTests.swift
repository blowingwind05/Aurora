// SPDX-License-Identifier: GPL-3.0-only
import XCTest
@testable import AuroraMobileKit

final class StreamPreferenceTests: XCTestCase {
    func testUpgradeKeepsOldProfile() throws {
        let old = Data(#"{"hostKey":"desktop","bitrateMbps":17,"playAudioOnPhone":false,"muteHostSpeakers":true,"fps":120}"#.utf8)
        var profile = try JSONDecoder().decode(HostStreamProfile.self, from: old)
        XCTAssertEqual(profile.bitrateKbps, 17_000)
        XCTAssertEqual(profile.fps, 120)
        XCTAssertEqual(profile.streamVolumePercent, 80)
        XCTAssertFalse(profile.playAudioOnPhone)
        XCTAssertTrue(profile.muteHostSpeakers)
        profile.bitrateKbps = 500
        profile.streamVolumePercent = 37
        let copy = try JSONDecoder().decode(HostStreamProfile.self, from: JSONEncoder().encode(profile))
        XCTAssertEqual(copy, profile)
    }

    func testWallpaperResourcesAndResetAreDistinct() {
        let presets = WallpaperChoice.builtInPresets
        XCTAssertEqual(Set(presets.map(\.id)).count, 8)
        XCTAssertFalse(presets.contains(.auroraDefault))
        for item in presets {
            XCTAssertNotNil(item.privacyPNG(), item.id)
        }
    }

    func testTabSelection() {
        XCTAssertEqual(BottomTab.active(for: .settings), .more)
        XCTAssertEqual(BottomTab.active(for: .accounts), .account)
        XCTAssertEqual(BottomTab.active(for: .portForward, portFromDevice: true), .devices)
    }
}
