// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import XCTest
@testable import AuroraMobileKit

final class StreamShortcutTests: XCTestCase {
    private func storage() throws -> UserDefaults {
        let name = "shortcut-tests-" + UUID().uuidString
        let defaults = try XCTUnwrap(UserDefaults(suiteName: name))
        addTeardownBlock { defaults.removePersistentDomain(forName: name) }
        return defaults
    }

    func testTemplatesAndDedicatedActions() {
        let windows = StreamShortcut.defaults(mac: false)
        let mac = StreamShortcut.defaults(mac: true)
        for (items, isMac) in [(windows, false), (mac, true)] {
            XCTAssertEqual(items.count, 15)
            XCTAssertEqual(items.prefix(8).map(\.name), ["复制", "粘贴", "剪切", "撤销", "重做", "全选", "保存", "查找"])
            XCTAssertEqual(items[1].keys, [isMac ? "Cmd" : "Ctrl", "V"])
            for item in items {
                XCTAssertNotNil(StreamPCLayout.shortcut(item.keys, mac: isMac))
                if item.name == "锁屏" { XCTAssertEqual(StreamPCLayout.shortcut(item.keys, mac: isMac), .lock) }
            }
        }
        XCTAssertEqual(windows[13].name, "安全选项")
        XCTAssertEqual(StreamPCLayout.shortcut(windows[13].keys, mac: false), .security)
        XCTAssertEqual(windows[9].keys, ["PrtSc"])
        XCTAssertEqual(mac[9].keys, ["Cmd", "Shift", "3"])
        XCTAssertEqual(mac[12].keys, ["Cmd", "Opt", "Esc"])
        XCTAssertFalse(mac.contains { $0.name == "安全选项" })
    }

    func testDraftPersistenceIsolationAndEmptyLayout() throws {
        let defaults = try storage()
        var board = StreamShortcutLayout(mac: false, defaults: defaults)
        let saved = board.saved
        board.begin()
        XCTAssertTrue(board.replace(at: 15, name: "  测试  ", keys: ["K", "Ctrl", "C"]))
        XCTAssertEqual(board.items.last?.name, "测试")
        XCTAssertEqual(board.items.last?.keys, ["Ctrl", "K", "C"])
        XCTAssertEqual(StreamPCLayout.shortcut(board.items[15].keys, mac: false), .chord([75, 67], 2))
        XCTAssertEqual(StreamShortcutLayout(mac: false, defaults: defaults).saved.count, 15)
        board.cancel()
        XCTAssertEqual(board.items, saved)
        board.begin()
        XCTAssertTrue(board.replace(at: 0, name: "", keys: ["A", "S"], move: true))
        XCTAssertEqual(board.moving, 0)
        board.swap(0, 3)
        XCTAssertNil(board.moving)
        XCTAssertEqual(board.items[3].keys, ["A", "S"])
        XCTAssertEqual(board.items[0].id, saved[3].id)
        board.remove(0)
        XCTAssertEqual(board.items[2].keys, ["A", "S"])
        try board.finish()
        let reopened = StreamShortcutLayout(mac: false, defaults: defaults)
        XCTAssertEqual(reopened.saved, board.saved)
        XCTAssertEqual(StreamShortcutLayout(mac: true, defaults: defaults).items.first?.keys, ["Cmd", "C"])
        board.begin()
        board.restore()
        XCTAssertEqual(board.items.count, 15)
        board.cancel()
        XCTAssertEqual(board.saved, reopened.saved)
        board.begin()
        while !board.items.isEmpty { board.remove(0) }
        try board.finish()
        XCTAssertTrue(StreamShortcutLayout(mac: false, defaults: defaults).saved.isEmpty)
        XCTAssertEqual(StreamShortcutLayout(mac: true, defaults: defaults).saved.count, 15)
    }

    func testValidationAndMacFnAliases() throws {
        let defaults = try storage()
        var board = StreamShortcutLayout(mac: true, defaults: defaults)
        board.begin()
        let invalid: [[String]] = [[], ["Fn"], ["组合"], ["Win", "L"], ["Ctrl", "Cmd", "Q", "A"], ["not a key"]]
        for bad in invalid {
            XCTAssertFalse(board.replace(at: 0, name: "bad", keys: bad))
        }
        XCTAssertTrue(board.replace(at: 0, name: "一二三四五六七", keys: ["Home", "Opt", "Del", "Enter"]))
        XCTAssertEqual(board.items[0].name, "一二三四五六")
        XCTAssertEqual(board.items[0].binding(mac: true), "Opt+Home+Del+Return")
        XCTAssertEqual(board.items[0].keys, ["Opt", "Home", "Del", "Enter"])
        try board.finish()
        defaults.set(Data("corrupt".utf8), forKey: "aurora.stream.shortcuts.v1.mac")
        XCTAssertEqual(StreamShortcutLayout(mac: true, defaults: defaults).items.count, 15)
    }

    func testGridAndScrollClamp() {
        for width in [CGFloat(568), 640, 844, 1024] {
            for count in [0, 7, 8, 15, 16, 23, 24, 70] {
                let height = ShortcutGridMetrics.height(count: count, editing: true, limit: 240)
                let grid = ShortcutGridMetrics(width: width, height: height, count: count, editing: true)
                XCTAssertEqual(grid.viewport.height, count > 15 ? 124 : 95)
                XCTAssertEqual(grid.frame(slot: 7, offset: 0).maxX, grid.viewport.maxX, accuracy: 0.001)
                XCTAssertEqual(grid.frame(slot: 8, offset: 0).minY - grid.viewport.minY, 50)
                XCTAssertLessThanOrEqual(grid.frame(slot: count, offset: grid.maxOffset).maxY, grid.viewport.maxY)
                XCTAssertEqual(grid.trash.midX, width / 2)
                if count > 15 {
                    XCTAssertEqual(grid.viewport.maxY - grid.frame(slot: 16, offset: 0).minY, 24)
                }
            }
        }
    }

    func testSwapPreviewTrashAndCancellation() throws {
        let grid = ShortcutGridMetrics(width: 568, height: 159, count: 15, editing: true)
        let start = grid.frame(slot: 2, offset: 0)
        let end = grid.frame(slot: 11, offset: 0)
        let origin = CGPoint(x: start.midX, y: start.midY)
        let time = Date()
        var drag = ShortcutDrag(origin: origin, time: time, offset: 0, grid: grid)
        drag.update(CGPoint(x: origin.x + 6, y: origin.y), time: time, grid: grid, movingByTap: false)
        XCTAssertNil(drag.floating)
        drag.update(CGPoint(x: end.midX, y: end.midY), time: time, grid: grid, movingByTap: false)
        XCTAssertEqual(drag.position(of: 11), 2)
        XCTAssertEqual(drag.position(of: 2), 11)
        XCTAssertEqual(drag.position(of: 0), 0)
        drag.update(CGPoint(x: grid.trash.midX, y: grid.trash.midY), time: time, grid: grid, movingByTap: false)
        XCTAssertTrue(drag.removing)
        XCTAssertEqual(drag.position(of: 11), 11)
        let floating = try XCTUnwrap(drag.floating)
        XCTAssertLessThanOrEqual(floating.maxY, grid.trash.maxY)
        drag.update(CGPoint(x: grid.trash.midX, y: grid.bounds.maxY + 30), time: time, grid: grid, movingByTap: false)
        XCTAssertFalse(drag.removing)
        XCTAssertNil(drag.target)
        XCTAssertEqual(drag.floating?.maxY, grid.trash.maxY)
        let before = CGPoint(x: grid.trash.midX, y: grid.trash.minY - 5)
        let rect = CGRect(x: before.x - 20, y: grid.trash.minY - 33, width: 40, height: 44)
        XCTAssertTrue(grid.removes(pointer: before, floating: rect))
        XCTAssertFalse(grid.removes(pointer: before, floating: rect.offsetBy(dx: 0, dy: -1)))
    }

    func testQuickVerticalScrollVersusDelayedDrag() {
        let grid = ShortcutGridMetrics(width: 844, height: 180, count: 23, editing: true)
        let region = grid.frame(slot: 1, offset: 0)
        let origin = CGPoint(x: region.midX, y: region.midY)
        let end = CGPoint(x: region.midX, y: region.midY + 50)
        let time = Date()
        var quick = ShortcutDrag(origin: origin, time: time, offset: 0, grid: grid)
        var held = quick
        quick.update(end, time: time.addingTimeInterval(0.03), grid: grid, movingByTap: false)
        held.update(end, time: time.addingTimeInterval(0.25), grid: grid, movingByTap: false)
        XCTAssertEqual(quick.mode, .scroll)
        XCTAssertEqual(held.mode, .move)
        XCTAssertEqual(held.target, 9)
    }
}
