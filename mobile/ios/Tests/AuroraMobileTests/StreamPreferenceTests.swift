// SPDX-License-Identifier: GPL-3.0-only
import XCTest
@testable import AuroraMobileKit

final class StreamPreferenceTests: XCTestCase {
    func testDisplayInventoryDuringSwitch() throws {
        let wire = """
        {"status":"pending","activeDisplayId":42,"pendingDisplayId":17,"switchGeneration":99,
         "firstFrame":1874,"canCreate":false,"canSelect":false,"displays":[
          {"id":42,"kind":"physical","name":"Main","ready":true,"removable":true,
           "selectable":true,"width":1920,"height":1080,"refreshRate":60},
          {"id":17,"kind":"virtual","name":"Aux","ready":true,"removable":true,
           "selectable":true,"width":1920,"height":1080,"refreshRate":60}]}
        """
        let value = try XCTUnwrap(DisplayInventory.parse(Data(wire.utf8)))
        XCTAssertEqual(value.active?.id, 42)
        XCTAssertEqual(value.pendingDisplayId, 17)
        XCTAssertEqual(value.switchGeneration, 99)
        XCTAssertEqual(value.firstFrame, 1874)
        XCTAssertFalse(value.displays[0].display(canSelect: value.canSelect).removable)
        XCTAssertFalse(value.displays[1].display(canSelect: value.canSelect).selectable)
        XCTAssertTrue(value.displays[1].display(canSelect: value.canSelect).removable)
        XCTAssertNil(DisplayInventory.parse(Data(wire.replacingOccurrences(of: "\"id\":17", with: "\"id\":42").utf8)))
        XCTAssertNil(DisplayInventory.parse(Data(wire.replacingOccurrences(of: "\"pending\"", with: "\"denied\"").utf8)))
    }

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
