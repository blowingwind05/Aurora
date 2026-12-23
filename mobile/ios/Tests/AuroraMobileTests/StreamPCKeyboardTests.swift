// SPDX-License-Identifier: GPL-3.0-only
import XCTest
@testable import AuroraMobileKit

final class StreamPCKeyboardTests: XCTestCase {
    func testBothPanelsUseViewportHeightBeforeClamping() {
        for (viewport, height) in [(320, 28), (345, 28), (346, 32), (390, 32), (449, 32), (450, 40)] {
            let h = CGFloat(viewport)
            let bar: CGFloat = h <= 330 ? 36 : 42
            // The ordinary keyboard and the shortcut editor both reserve a single bar.
            let available = h - 72 - bar
            XCTAssertEqual(StreamPCLayout.panelHeight(viewportHeight: h, available: available),
                           6 * CGFloat(height) + StreamPCLayout.panelInsets(h))
        }
        XCTAssertEqual(StreamPCLayout.panelHeight(viewportHeight: 390, available: 276), 229)
        XCTAssertEqual(StreamPCLayout.panelHeight(viewportHeight: 450, available: 201), 201)
    }

    func testHostLayoutsAndAllDefaultActions() {
        for mac in [false, true] {
            let rows = StreamPCLayout.rows(mac: mac)
            XCTAssertEqual(rows.count, 6)
            XCTAssertEqual(rows[0].count, mac ? 13 : 16)
            XCTAssertEqual(rows[0][12], "F12")
            XCTAssertEqual(rows[1][1], "1")
            XCTAssertEqual(rows[4].last, "↑")
            XCTAssertEqual(Array(rows[5].suffix(5)), ["Space", "组合", "←", "↓", "→"])
            XCTAssertEqual(rows[5].first, mac ? "Fn" : "Ctrl")
            let codes = StreamPCLayout.codes(mac: mac)
            XCTAssertFalse(codes.contains("Fn"))
            XCTAssertEqual(codes.contains("Ins"), !mac)
            for code in codes where StreamPCLayout.modifiers[code] == nil {
                XCTAssertNotNil(StreamPCLayout.vk(code), code)
            }
            let shortcuts = StreamShortcut.defaults(mac: mac)
            XCTAssertEqual(shortcuts.count, 15)
            for item in shortcuts {
                XCTAssertNotNil(StreamPCLayout.shortcut(item.keys, mac: mac), item.name)
            }
            XCTAssertEqual(StreamPCLayout.shortcut(shortcuts[1].keys, mac: mac), .chord([86], mac ? 8 : 2))
        }
        XCTAssertEqual(StreamPCLayout.shortcut(["A", "S"], mac: false), .chord([65, 83], 0))
        XCTAssertEqual(StreamPCLayout.shortcut(["Ctrl", "K", "C"], mac: false), .chord([75, 67], 2))
        XCTAssertNil(StreamPCLayout.shortcut(["A", "A"], mac: false))
        XCTAssertNil(StreamPCLayout.shortcut(["Win", "L", "K"], mac: false))
    }

    func testHeldModifiersAndIndependentFingers() {
        var board = StreamPCPresses()
        XCTAssertEqual(board.press("Win", mac: false, time: 0), [.modifier(8, true)])
        XCTAssertEqual(board.lift("Win", cancelled: false, time: 0.1), [.modifier(8, false)])
        XCTAssertEqual(board.press("Ctrl", mac: false, time: 1), [.modifier(2, true)])
        XCTAssertEqual(board.press("A", mac: false, time: 2), [.key(65, true, 0)])
        XCTAssertEqual(board.press("S", mac: false, time: 3), [.key(83, true, 0)])
        XCTAssertEqual(board.lift("Ctrl", cancelled: false, time: 4), [.modifier(2, false)])
        XCTAssertEqual(board.lift("A", cancelled: true, time: 5), [.key(65, false, 0)])
        XCTAssertEqual(board.held, ["S"])
        XCTAssertEqual(board.lift("S", cancelled: false, time: 6), [.key(83, false, 0)])
    }

    func testOneShotSelectionAndCancel() {
        var board = StreamPCPresses()
        XCTAssertEqual(board.press("组合", mac: false, time: 0), [.release])
        for mod in ["Ctrl", "Ctrl", "Ctrl", "Shift"] {
            XCTAssertTrue(board.press(mod, mac: false, time: 1).isEmpty)
            XCTAssertTrue(board.lift(mod, cancelled: false, time: 1.1).isEmpty)
        }
        XCTAssertEqual(board.selected, ["Ctrl", "Shift"])
        XCTAssertEqual(board.press("Esc", mac: false, time: 2), [.key(27, true, 3)])
        XCTAssertTrue(board.selected.isEmpty && board.combine)
        XCTAssertEqual(board.lift("Esc", cancelled: false, time: 2.1), [.key(27, false, 0)])
        XCTAssertEqual(board.press("Esc", mac: false, time: 3), [.key(27, true, 0)])
        XCTAssertEqual(board.press("组合", mac: false, time: 4), [.release])
        XCTAssertFalse(board.combine)
        XCTAssertTrue(board.lift("Esc", cancelled: false, time: 5).isEmpty)
    }

    func testFnTranslationSurvivesReleaseOrder() {
        var board = StreamPCPresses()
        _ = board.press("Fn", mac: true, time: 0)
        _ = board.lift("Fn", cancelled: false, time: 0.1)
        XCTAssertEqual(board.press("←", mac: true, time: 1), [.key(36, true, 0)])
        XCTAssertFalse(board.modifiers.contains("Fn"))
        XCTAssertEqual(board.lift("←", cancelled: false, time: 2), [.key(36, false, 0)])
        _ = board.press("Fn", mac: true, time: 3)
        XCTAssertEqual(board.press("Backspace", mac: true, time: 4), [.key(46, true, 0)])
        _ = board.lift("Fn", cancelled: false, time: 5)
        XCTAssertEqual(board.lift("Backspace", cancelled: false, time: 6), [.key(46, false, 0)])
        XCTAssertEqual(board.press("Backspace", mac: true, time: 7), [.key(8, true, 0)])
    }
}
