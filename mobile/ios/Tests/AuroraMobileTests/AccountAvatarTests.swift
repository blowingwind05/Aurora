// SPDX-License-Identifier: GPL-3.0-only
import XCTest
@testable import AuroraMobileKit

final class AccountAvatarTests: XCTestCase {
    func testProviderURLAndMissingImage() throws {
        let old = AccountProfile(id: "a", name: "C", login: "c", network: "n", address: "100.64.0.1")
        let json = #"{"id":"a","name":"C","login":"c","network":"n","address":"100.64.0.1","avatarUrl":"https://avatars.githubusercontent.com/u/123?v=4"}"#
        let account = try JSONDecoder().decode(AccountProfile.self, from: Data(json.utf8))
        XCTAssertEqual(old, account)
        XCTAssertNotNil(AccountAvatar.source(account.avatarUrl))
        XCTAssertNil(AccountAvatar.source(old.avatarUrl))
        XCTAssertEqual(old.initial, "C")
        for url in ["https://avatars.githubusercontent.com.example/u/1", "http://avatars.githubusercontent.com/u/1",
                    "https://user@lh3.googleusercontent.com/a", "https://127.0.0.1/a"] {
            XCTAssertNil(AccountAvatar.source(url))
        }
    }
}
