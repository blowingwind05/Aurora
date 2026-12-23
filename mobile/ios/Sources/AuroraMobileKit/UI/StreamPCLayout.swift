// SPDX-License-Identifier: GPL-3.0-only
import Foundation

enum StreamPCLayout {
    static func panelInsets(_ viewportHeight: CGFloat) -> CGFloat {
        5 * 4 + (viewportHeight <= 345 ? 13 : 17)
    }

    static func panelHeight(viewportHeight: CGFloat, available: CGFloat) -> CGFloat {
        let keyHeight: CGFloat = viewportHeight <= 345 ? 28 : viewportHeight >= 450 ? 40 : 32
        return min(max(0, available), keyHeight * 6 + panelInsets(viewportHeight))
    }

    static let action = "组合"
    static let navigation = ["Ins", "Del", "Home", "End", "PgUp", "PgDn"]
    static let fn = ["←": "Home", "→": "End", "↑": "PgUp", "↓": "PgDn", "Backspace": "Del"]
    static let modifiers = ["Shift": 1, "Ctrl": 2, "Alt": 4, "Opt": 4, "Win": 8, "Cmd": 8]
    private static let shifted = Dictionary(uniqueKeysWithValues:
        zip("`1234567890-=[]\\;',./", "~!@#$%^&*()_+{}|:\"<>?").map { (String($0.0), String($0.1)) })
    private static let special: [String: UInt8] = [
        "Esc": 27, "PrtSc": 44, "ScrLk": 145, "Pause": 19, "Backspace": 8, "Tab": 9,
        "Caps": 20, "Enter": 13, "Space": 32, "←": 37, "↑": 38, "→": 39, "↓": 40,
        "Ins": 45, "Del": 46, "Home": 36, "End": 35, "PgUp": 33, "PgDn": 34,
        "`": 192, "-": 189, "=": 187, "[": 219, "]": 221, "\\": 220, ";": 186,
        "'": 222, ",": 188, ".": 190, "/": 191
    ]

    static func rows(mac: Bool) -> [[String]] {
        let functions = ["Esc"] + (1...12).map { "F" + String($0) }
        let left = mac ? ["Fn", "Ctrl", "Opt", "Cmd"] : ["Ctrl", "Win", "Alt"]
        return [
            functions + (mac ? [] : ["PrtSc", "ScrLk", "Pause"]),
            "`1234567890-=".map(String.init) + ["Backspace"],
            ["Tab"] + "QWERTYUIOP[]\\".map(String.init),
            ["Caps"] + "ASDFGHJKL;'".map(String.init) + ["Enter"],
            ["Shift"] + "ZXCVBNM,./".map(String.init) + ["↑"],
            left + ["Space", action, "←", "↓", "→"]
        ]
    }

    static func codes(mac: Bool) -> Set<String> {
        var result = Set(rows(mac: mac).flatMap { $0 })
        result.remove(action)
        result.remove("Fn")
        if mac { result.formUnion(fn.values) } else { result.formUnion(navigation) }
        return result
    }

    static func vk(_ code: String) -> UInt8? {
        if let special = special[code] { return special }
        if code.hasPrefix("F"), let n = UInt8(code.dropFirst()), (1...12).contains(n) { return n + 111 }
        guard code.utf8.count == 1, let byte = code.utf8.first,
              (65...90).contains(byte) || (48...57).contains(byte) else { return nil }
        return byte
    }

    static func label(_ code: String, mac: Bool, shift: Bool, caps: Bool) -> String {
        if mac && code == "Enter" { return "Return" }
        if mac && code == "Backspace" { return "Delete" }
        if shift, let upper = shifted[code] { return upper }
        if code.count == 1 && shift == caps { return code.lowercased() }
        return code
    }

    enum Shortcut: Equatable {
        case chord([UInt8], Int)
        case lock, security
    }

    static func shortcut(_ codes: [String], mac: Bool) -> Shortcut? {
        let unique = Set(codes)
        guard !codes.isEmpty, unique.count == codes.count, unique.isSubset(of: self.codes(mac: mac)) else { return nil }
        let mask = codes.reduce(0) { $0 | (modifiers[$1] ?? 0) }
        let keys = codes.compactMap(vk)
        if !mac && mask & 6 == 6 && keys.contains(46) {
            return mask == 6 && keys == [46] ? .security : nil
        }
        let lockMask = mac ? 10 : 8
        let lockKey: UInt8 = mac ? 81 : 76
        if mask & lockMask == lockMask && keys.contains(lockKey) {
            return mask == lockMask && keys == [lockKey] ? .lock : nil
        }
        return .chord(keys, mask)
    }
}

// Physical holds and one-shot selections are independent. Each finger owns
// the resolved key from touch-down, even if Fn changes before it lifts.
struct StreamPCPresses {
    enum Event: Equatable {
        case modifier(Int, Bool)
        case key(UInt8, Bool, Int)
        case action(StreamPCLayout.Shortcut)
        case release
    }
    private(set) var combine = false
    private(set) var caps = false
    private(set) var selected = Set<String>()
    private(set) var held = Set<String>()
    private var used = Set<String>()
    private var down: [String: UInt8] = [:]
    private var started: [String: TimeInterval] = [:]
    var modifiers: Set<String> { held.union(selected) }

    mutating func press(_ code: String, mac: Bool, time: TimeInterval) -> [Event] {
        if code == StreamPCLayout.action {
            let enabled = !combine
            self = Self()
            combine = enabled
            return [.release]
        }
        guard held.insert(code).inserted else { return [] }
        if code == "Fn" || StreamPCLayout.modifiers[code] != nil {
            started[code] = time
            if !combine, let bit = StreamPCLayout.modifiers[code] {
                used.insert(code)
                return [.modifier(bit, true)]
            }
            return []
        }
        let resolved = mac && modifiers.contains("Fn") ? StreamPCLayout.fn[code] ?? code : code
        guard let vk = StreamPCLayout.vk(resolved) else { return [] }
        let heldMods = held.filter { StreamPCLayout.modifiers[$0] != nil || $0 == "Fn" }
        let allMods = heldMods.union(selected).subtracting(["Fn"])
        let action = StreamPCLayout.shortcut(Array(allMods) + [resolved], mac: mac)
        guard case .some(.chord(_, _)) = action else {
            let enabled = combine
            self = Self()
            combine = enabled
            if let action { return [.release, .action(action)] }
            return [.release]
        }
        var events: [Event] = []
        for mod in heldMods.sorted() where !used.contains(mod) {
            if let bit = StreamPCLayout.modifiers[mod] { events.append(.modifier(bit, true)) }
        }
        used.formUnion(heldMods)
        let mask = selected.subtracting(heldMods).reduce(0) { $0 | (StreamPCLayout.modifiers[$1] ?? 0) }
        selected.removeAll()
        if code == "Caps" { caps.toggle() }
        down[code] = vk
        events.append(.key(vk, true, mask))
        return events
    }

    mutating func lift(_ code: String, cancelled: Bool, time: TimeInterval) -> [Event] {
        guard held.remove(code) != nil else { return [] }
        if let vk = down.removeValue(forKey: code) { return [.key(vk, false, 0)] }
        guard let start = started.removeValue(forKey: code) else { return [] }
        if used.remove(code) != nil {
            if let bit = StreamPCLayout.modifiers[code] { return [.modifier(bit, false)] }
        } else if !cancelled && (code == "Fn" || time - start < 0.42) {
            if !selected.insert(code).inserted { selected.remove(code) }
        }
        return []
    }
}
