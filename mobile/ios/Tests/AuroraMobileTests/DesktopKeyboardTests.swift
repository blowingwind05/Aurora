// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import XCTest
@testable import AuroraMobileKit

final class DesktopKeyboardTests: XCTestCase {
    func testOnlyConfirmedOrdinaryDesktopAcceptsKeys() {
        XCTAssertTrue(AuroraAgentLockState(rawLocked: false, supported: true,
                                           sessionStateKnown: true).ordinaryDesktop)
        XCTAssertFalse(AuroraAgentLockState(rawLocked: false, supported: true).ordinaryDesktop)
        XCTAssertFalse(AuroraAgentLockState(rawLocked: true, supported: true,
                                            sessionStateKnown: true).ordinaryDesktop)
        XCTAssertFalse(AuroraAgentLockState(rawLocked: false, sessionStateKnown: true).ordinaryDesktop)
        XCTAssertFalse(AuroraAgentLockState(rawLocked: false, supported: true, passwordFocused: true,
                                            sessionStateKnown: true).ordinaryDesktop)
    }

    func testKeyQueueFailuresDoNotLatchOrReleaseBorrowedModifiers() {
        var state = aurora_ios_keys_t()
        let press = aurora_ios_keyboard(&state, Int32(AIK_TOGGLE), 0, 8) { _, _, _, _ in 0 }
        XCTAssertEqual(press.error, 0)
        XCTAssertEqual(state.sticky, 8)
        let chord = aurora_ios_keyboard(&state, Int32(AIK_TAP), 67, 8) { vk, down, mask, raw in
            XCTAssertEqual(UInt16(bitPattern: vk), 0x8043)
            XCTAssertEqual(mask, 8)
            XCTAssertFalse(raw)
            return down ? 0 : 2
        }
        XCTAssertEqual(chord.stage, Int32(AIK_KEY_UP))
        XCTAssertTrue(state.pending)
        XCTAssertEqual(state.sticky, 8)
        let close = aurora_ios_keyboard(&state, Int32(AIK_CLOSE), 0, 0) { _, down, _, _ in
            XCTAssertFalse(down)
            return 0
        }
        XCTAssertEqual(close.error, 0)
        XCTAssertEqual(state.pressed, 0)
        XCTAssertFalse(state.pending)
    }
}
