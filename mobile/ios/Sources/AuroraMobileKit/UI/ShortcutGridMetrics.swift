// SPDX-License-Identifier: GPL-3.0-only
import Foundation

// Coordinates are local to the landscape panel below the toolbar. Slot zero
// always belongs to Edit/Add, so draft item i occupies slot i + 1.
struct ShortcutGridMetrics: Equatable {
    static let columns = 8
    static let pitch: CGFloat = 50
    static let keyHeight: CGFloat = 44
    let count: Int
    let bounds: CGRect
    let viewport: CGRect
    let trash: CGRect
    let keyWidth: CGFloat
    let contentHeight: CGFloat

    static func height(count: Int, editing: Bool, limit: CGFloat) -> CGFloat {
        let normal: CGFloat = count >= columns * 2 ? 132 : 111
        return max(0, min(limit, normal + (editing ? 48 : 0)))
    }

    static func visibleHeight(height: CGFloat, count: Int, editing: Bool) -> CGFloat {
        let bottom: CGFloat = (editing ? 48 : 0) + (count >= columns * 2 ? 0 : 8)
        return max(0, height - bottom - 8)
    }

    init(width: CGFloat, height: CGFloat, count: Int, editing: Bool) {
        self.count = count
        let inset: CGFloat = width <= 640 ? 6 : 10
        let inner = max(0, width - 2 * inset)
        bounds = CGRect(x: 0, y: 0, width: width, height: height)
        keyWidth = max(0, (inner - 6 * CGFloat(Self.columns - 1)) / CGFloat(Self.columns))
        let overflow = count >= Self.columns * 2
        let rows = count / Self.columns + 1
        contentHeight = CGFloat(rows) * Self.pitch - 6 + (overflow ? 9 : 1)
        viewport = CGRect(x: inset, y: 8, width: inner,
                          height: Self.visibleHeight(height: height, count: count, editing: editing))
        let binWidth = max(0, min(width - 20, max(276, width * 0.39)))
        trash = editing ? CGRect(x: (width - binWidth) / 2, y: height - 48, width: binWidth, height: 40) : .null
    }

    var maxOffset: CGFloat { max(0, contentHeight - viewport.height) }

    func clamp(_ offset: CGFloat) -> CGFloat { min(max(0, offset), maxOffset) }

    func frame(slot: Int, offset: CGFloat) -> CGRect {
        CGRect(x: viewport.minX + CGFloat(slot % Self.columns) * (keyWidth + 6),
               y: viewport.minY + CGFloat(slot / Self.columns) * Self.pitch - offset,
               width: keyWidth, height: Self.keyHeight)
    }

    func slot(at point: CGPoint, offset: CGFloat) -> Int? {
        guard viewport.contains(point) else { return nil }
        let column = Int((point.x - viewport.minX) / (keyWidth + 6))
        let row = Int((point.y - viewport.minY + offset) / Self.pitch)
        let slot = row * Self.columns + column
        guard column < Self.columns, slot <= count, frame(slot: slot, offset: offset).contains(point) else { return nil }
        return slot
    }

    func lifted(slot: Int, offset: CGFloat, translation: CGSize) -> CGRect {
        let requested = frame(slot: slot, offset: offset).offsetBy(dx: translation.width, dy: translation.height)
        let bottom = trash.maxY - requested.height
        let lift = min(6, max(0, (bottom - requested.minY) * 0.2))
        return CGRect(x: max(viewport.minX, min(viewport.maxX - requested.width, requested.minX)),
                      y: max(viewport.minY, min(bottom, requested.minY - lift)),
                      width: requested.width, height: requested.height)
    }

    func removes(pointer: CGPoint, floating: CGRect) -> Bool {
        guard !trash.isNull, bounds.contains(pointer), pointer.y <= trash.maxY else { return false }
        return trash.contains(pointer) || (floating.midX >= trash.minX && floating.midX <= trash.maxX &&
            floating.maxY >= trash.minY + floating.height / 4)
    }
}

struct ShortcutDrag {
    enum Mode { case tap, scroll, move, ignored }

    let origin: CGPoint
    let time: Date
    let offset: CGFloat
    let source: Int?
    private(set) var mode = Mode.tap
    private(set) var target: Int?
    private(set) var floating: CGRect?
    private(set) var removing = false

    init(origin: CGPoint, time: Date, offset: CGFloat, grid: ShortcutGridMetrics) {
        self.origin = origin
        self.time = time
        self.offset = offset
        source = grid.slot(at: origin, offset: offset)
    }

    mutating func update(_ point: CGPoint, time now: Date, grid: ShortcutGridMetrics, movingByTap: Bool) {
        let dx = point.x - origin.x
        let dy = point.y - origin.y
        if mode == .tap {
            guard hypot(dx, dy) >= 7 else { return }
            if grid.maxOffset > 0 && abs(dy) > abs(dx) && (movingByTap || now.timeIntervalSince(time) < 0.18) {
                mode = .scroll
            } else {
                mode = !movingByTap && (source ?? 0) > 0 ? .move : .ignored
            }
        }
        guard mode == .move, let source else { return }
        let rect = grid.lifted(slot: source, offset: offset, translation: CGSize(width: dx, height: dy))
        floating = rect
        removing = grid.removes(pointer: point, floating: rect)
        if removing || !grid.viewport.contains(point) {
            target = nil
        } else if let slot = grid.slot(at: point, offset: offset) {
            target = slot == 0 ? nil : slot
        }
    }

    // Preview never mutates the draft. Cancelling a gesture discards this value.
    func position(of slot: Int) -> Int {
        guard let source, let target else { return slot }
        if slot == source { return target }
        if slot == target { return source }
        return slot
    }
}
