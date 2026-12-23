// SPDX-License-Identifier: GPL-3.0-only
import Foundation

struct StreamShortcut: Codable, Equatable, Identifiable {
    let id: UUID
    let name: String
    let keys: [String]

    init(id: UUID = UUID(), name: String, keys: [String]) {
        self.id = id
        self.name = String(name.trimmingCharacters(in: .whitespacesAndNewlines).prefix(6))
        self.keys = Self.ordered(keys)
    }

    static func ordered(_ input: [String]) -> [String] {
        let modifiers = StreamPCLayout.modifiers
        var seen = Set<String>()
        let keys = input.filter { seen.insert($0).inserted }
        return keys.filter { modifiers[$0] != nil } + keys.filter { modifiers[$0] == nil }
    }

    func binding(mac: Bool) -> String {
        keys.map { mac && $0 == "Enter" ? "Return" : $0 }.joined(separator: "+")
    }

    static func defaults(mac: Bool) -> [Self] {
        let command = mac ? "Cmd" : "Ctrl"
        let edit = [("复制", "C"), ("粘贴", "V"), ("剪切", "X"), ("撤销", "Z"),
                    ("重做", mac ? "Shift+Z" : "Y"), ("全选", "A"), ("保存", "S"), ("查找", "F")]
        let actions = mac
            ? [("切换应用", "Cmd+Tab"), ("截屏", "Cmd+Shift+3"), ("区域截屏", "Cmd+Shift+4"),
               ("聚焦搜索", "Cmd+Space"), ("强制退出", "Cmd+Opt+Esc"), ("锁屏", "Ctrl+Cmd+Q"), ("隐藏应用", "Cmd+H")]
            : [("切换窗口", "Alt+Tab"), ("截屏", "PrtSc"), ("区域截屏", "Win+Shift+S"),
               ("任务视图", "Win+Tab"), ("显示桌面", "Win+D"), ("安全选项", "Ctrl+Alt+Del"), ("锁屏", "Win+L")]
        return (edit.map { ($0.0, command + "+" + $0.1) } + actions).map { name, chord in
            Self(name: name, keys: chord.components(separatedBy: "+"))
        }
    }
}

struct StreamShortcutLayout {
    let mac: Bool
    private let defaults: UserDefaults
    private let storageKey: String
    private(set) var saved: [StreamShortcut]
    private(set) var draft: [StreamShortcut]?
    private(set) var moving: Int?
    var items: [StreamShortcut] { draft ?? saved }

    init(mac: Bool, defaults: UserDefaults = .standard) {
        self.mac = mac
        self.defaults = defaults
        let key = "aurora.stream.shortcuts.v1." + (mac ? "mac" : "windows")
        storageKey = key
        if let data = defaults.data(forKey: key),
           let rows = try? JSONDecoder().decode([StreamShortcut].self, from: data),
           Set(rows.map(\.id)).count == rows.count,
           rows.allSatisfy({ StreamPCLayout.shortcut($0.keys, mac: mac) != nil &&
               $0 == StreamShortcut(id: $0.id, name: $0.name, keys: $0.keys) }) {
            saved = rows
        } else {
            saved = StreamShortcut.defaults(mac: mac)
        }
    }

    mutating func begin() {
        draft = saved
        moving = nil
    }

    mutating func cancel() {
        draft = nil
        moving = nil
    }

    mutating func restore() {
        guard draft != nil else { return }
        draft = StreamShortcut.defaults(mac: mac)
        moving = nil
    }

    mutating func finish() throws {
        guard let draft else { return }
        let data = try JSONEncoder().encode(draft)
        defaults.set(data, forKey: storageKey)
        saved = draft
        cancel()
    }

    @discardableResult
    mutating func replace(at index: Int, name: String, keys: [String], move: Bool = false) -> Bool {
        guard let count = draft?.count, (0...count).contains(index), !keys.isEmpty,
              StreamPCLayout.shortcut(keys, mac: mac) != nil, !move || index < count else { return false }
        if index == count {
            draft?.append(StreamShortcut(name: name, keys: keys))
        } else {
            let id = items[index].id
            draft?[index] = StreamShortcut(id: id, name: name, keys: keys)
        }
        moving = move ? index : nil
        return true
    }

    mutating func remove(_ index: Int) {
        guard draft?.indices.contains(index) == true else { return }
        draft?.remove(at: index)
        moving = nil
    }

    mutating func swap(_ source: Int, _ target: Int) {
        guard let indices = draft?.indices, indices.contains(source), indices.contains(target) else { return }
        draft?.swapAt(source, target)
        moving = nil
    }

    mutating func stopMoving() { moving = nil }
}
