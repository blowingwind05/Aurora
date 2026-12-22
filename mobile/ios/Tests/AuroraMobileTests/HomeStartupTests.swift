// SPDX-License-Identifier: GPL-3.0-only
import XCTest
import ImageIO
@testable import AuroraMobileKit

final class HomeStartupTests: XCTestCase {
    private let account = AccountProfile(id: "p", name: "Alice", login: "a", network: "net", address: "100.64.0.1")
    private let pc = AuroraDevice(id: "private-id", name: "PC", online: true, lanAddress: "192.168.0.1",
                                  certSha256Hex: "private-pin", supportsClipboard: true)

    private func storage() throws -> UserDefaults {
        let suite = UUID().uuidString
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        addTeardownBlock { defaults.removePersistentDomain(forName: suite) }
        return defaults
    }

    func testUpgradeWithoutSnapshotWaitsForIdentityAndPresence() throws {
        let defaults = try storage()
        defaults.set(true, forKey: "aurora.defaultHDR")
        var home = HomeStartup(defaults: defaults)
        XCTAssertEqual(home.phase, .checking)
        XCTAssertNil(home.preview)
        for raw in ["NoState", "Starting", "", "Stopped", "Starting"] {
            home.observe(MobileTailnetState(raw), profile: account, discover: true)
            XCTAssertNotNil(home.phase.message)
            XCTAssertFalse(home.refreshingCards)
        }
        home.observe(.connected, profile: nil, discover: true)
        XCTAssertEqual(home.phase, .waiting)
        home.observe(.connected, profile: account, discover: true)
        home.finish([], for: account, warming: true)
        XCTAssertEqual(home.phase, .discovering)
        home.finish([pc], for: account, warming: true)
        XCTAssertEqual(home.phase, .ready)
        XCTAssertEqual(home.cards.first?.name, "PC")
    }

    func testFirstInstallAndLogout() throws {
        let defaults = try storage()
        var home = HomeStartup(defaults: defaults)
        home.observe(MobileTailnetState("NeedsLogin"), profile: account, discover: true)
        XCTAssertEqual(home.phase, .signedOut)
        home.observe(.connected, profile: account, discover: true)
        home.finish([], for: account, warming: false)
        XCTAssertEqual(home.phase, .ready)
        XCTAssertTrue(home.cards.isEmpty)
        home.finish([pc], for: account, warming: false)
        home.clear(.signedOut)
        home.observe(.stopped, profile: account, discover: false)
        home.finish([pc], for: account, warming: false)
        XCTAssertEqual(home.phase, .signedOut)
        XCTAssertNil(HomeStartup(defaults: defaults).preview)
    }

    func testCachedCardsSurviveReconnectWithoutRestoringAuthority() throws {
        let defaults = try storage()
        var home = HomeStartup(defaults: defaults)
        home.observe(.connected, profile: account, discover: true)
        let key = String(repeating: "A", count: 64)
        home.finish([pc], for: account, warming: false, coverKeys: [pc.id: key])
        var restored = HomeStartup(defaults: defaults)
        XCTAssertTrue(restored.refreshingCards)
        XCTAssertEqual(restored.preview?.name, account.name)
        XCTAssertEqual(restored.preview?.id, "")
        XCTAssertEqual(restored.preview?.address, "")
        XCTAssertEqual(restored.cards.first?.coverKey, key)
        let data = try XCTUnwrap(defaults.data(forKey: "aurora.home.display.v1"))
        let plist = try PropertyListSerialization.propertyList(from: data, format: nil)
        let root = try XCTUnwrap(plist as? [String: Any])
        let rows = try XCTUnwrap(root["cards"] as? [[String: Any]])
        XCTAssertEqual(Set(root.keys), ["scope", "name", "login", "cards"])
        XCTAssertEqual(Set(rows[0].keys), ["name", "wallpaper", "coverKey"])
        restored.observe(.unknown, profile: nil, discover: true)
        XCTAssertEqual(restored.phase, .waiting)
        XCTAssertFalse(restored.refreshingCards)
        restored.observe(.connected, profile: account, discover: true)
        restored.finish([], for: account, warming: true)
        XCTAssertTrue(restored.refreshingCards)
        XCTAssertEqual(restored.cards, home.cards)
        restored.finish([], for: account, warming: false)
        XCTAssertTrue(restored.cards.isEmpty)
    }

    func testAvatarAndCardsCannotFollowChangedIdentity() throws {
        let defaults = try storage()
        var first = account
        let url = try XCTUnwrap(URL(string: "https://avatars.githubusercontent.com/u/123"))
        first.avatarUrl = url.absoluteString
        let context = try XCTUnwrap(CGContext(data: nil, width: 8, height: 8, bitsPerComponent: 8,
            bytesPerRow: 32, space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue))
        let image = try XCTUnwrap(context.makeImage())
        var home = HomeStartup(defaults: defaults)
        home.observe(.connected, profile: first, discover: true)
        home.remember(image, url: url, for: first)
        home.finish([pc], for: first, warming: false)
        XCTAssertEqual(HomeStartup(defaults: defaults).avatar?.width, 8)
        var second = first
        second.login = "other"
        home.observe(.connected, profile: second, discover: true)
        home.remember(image, url: url, for: first)
        home.finish([pc], for: first, warming: false)
        XCTAssertNil(home.avatar)
        XCTAssertTrue(home.cards.isEmpty)
        XCTAssertEqual(home.phase, .discovering)
        home.observe(.needsLogin, profile: second, discover: true)
        XCTAssertNil(home.preview)
    }
}
