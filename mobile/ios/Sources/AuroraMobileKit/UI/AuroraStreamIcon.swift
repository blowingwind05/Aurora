// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI

/// Single-stroke artwork on the same 24 pt grid as the mobile preview.
struct StreamIcon: View {
    enum Symbol {
        case sliders, monitor, pointer, touch, nativeTouch, grid, gamepad, volume, mute, privacy, shield
        case signal, keyboard, logout, next, back, close, plus, image, lock, key, clipboard
    }

    let symbol: Symbol
    let size: CGFloat

    init(_ symbol: Symbol, size: CGFloat = 17) {
        self.symbol = symbol
        self.size = size
    }

    var body: some View {
        drawing.applying(CGAffineTransform(scaleX: size / 24, y: size / 24))
            .stroke(style: StrokeStyle(lineWidth: size / 12, lineCap: .round, lineJoin: .round))
            .frame(width: size, height: size)
            .accessibilityHidden(true)
    }

    private var drawing: Path {
        var p = Path()
        func line(_ x: CGFloat, _ y: CGFloat, _ points: (CGFloat, CGFloat)...) {
            p.move(to: CGPoint(x: x, y: y))
            for (a, b) in points { p.addLine(to: CGPoint(x: a, y: b)) }
        }
        func box(_ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat, _ r: CGFloat) {
            p.addRoundedRect(in: CGRect(x: x, y: y, width: w, height: h),
                             cornerSize: CGSize(width: r, height: r))
        }
        func dot(_ x: CGFloat, _ y: CGFloat, _ r: CGFloat) {
            p.addEllipse(in: CGRect(x: x - r, y: y - r, width: r * 2, height: r * 2))
        }
        func curve(_ x: CGFloat, _ y: CGFloat, _ a: CGFloat, _ b: CGFloat) {
            p.addQuadCurve(to: CGPoint(x: x, y: y), control: CGPoint(x: a, y: b))
        }

        switch symbol {
        case .sliders:
            line(3, 7, (5.5, 7)); dot(8, 7, 2.5); line(10.5, 7, (21, 7))
            line(3, 17, (13.5, 17)); dot(16, 17, 2.5); line(18.5, 17, (21, 17))
        case .monitor:
            box(2, 3, 20, 14, 2); line(12, 17, (12, 21)); line(8, 21, (16, 21))
        case .pointer:
            box(3, 4, 18, 16, 4); line(3, 15, (21, 15)); line(12, 15, (12, 20))
        case .nativeTouch:
            dot(7, 8, 4); dot(17, 15, 4)
            dot(7, 8, 0.6); dot(17, 15, 0.6)
        case .touch:
            line(8, 14, (8, 4)); curve(11, 4, 9.5, 0); line(11, 4, (11, 11))
            line(11, 7); curve(14, 7, 12.5, 3); line(14, 7, (14, 11))
            line(14, 8); curve(17, 8, 15.5, 4); line(17, 8, (17, 12))
            line(17, 10); curve(20, 10, 18.5, 6); line(20, 10, (20, 15))
            curve(7, 20, 19, 26); line(7, 20, (3, 14)); curve(5, 12, 2, 11); line(5, 12, (8, 14))
        case .grid:
            box(3, 3, 18, 18, 2); line(12, 3, (12, 21)); line(3, 12, (21, 12))
        case .gamepad:
            line(8, 6, (16, 6)); curve(21, 10, 20, 6); line(21, 10, (22, 17))
            curve(18, 18, 21, 21); line(18, 18, (16, 15), (8, 15), (6, 18))
            curve(2, 17, 3, 21); line(2, 17, (3, 10)); curve(8, 6, 4, 6)
            line(6, 11, (10, 11)); line(8, 9, (8, 13)); line(15, 12, (15.1, 12)); line(18, 10, (18.1, 10))
        case .volume, .mute:
            line(2, 9, (6, 9), (11, 5), (11, 19), (6, 15), (2, 15), (2, 9))
            if symbol == .mute {
                line(16, 9, (22, 15)); line(16, 15, (22, 9))
            } else {
                line(15, 8); curve(15, 16, 18, 12); line(19, 5); curve(19, 19, 25, 12)
            }
        case .privacy:
            line(2, 2, (22, 22)); line(6, 6); curve(2, 12, 3, 8); curve(17, 17, 7, 22)
            line(11, 5); curve(22, 12, 19, 5); line(22, 12, (20.5, 14.5))
            line(10, 10); curve(14, 14, 8, 16)
        case .shield:
            line(12, 2, (20, 5), (20, 12)); curve(12, 22, 20, 19); curve(4, 12, 4, 19)
            line(4, 12, (4, 5), (12, 2)); line(9, 12, (11, 14), (15, 10))
        case .keyboard:
            box(2, 5, 20, 14, 2)
            for x: CGFloat in [6, 10, 14, 18] {
                line(x, 9, (x + 0.01, 9)); line(x, 12.5, (x + 0.01, 12.5))
            }
            line(8, 16, (16, 16))
        case .logout:
            line(16, 7, (21, 12), (16, 17)); line(9, 12, (21, 12))
            line(9, 3, (5, 3)); curve(3, 5, 3, 3); line(3, 5, (3, 19)); curve(5, 21, 3, 21); line(5, 21, (9, 21))
        case .next: line(9, 6, (15, 12), (9, 18))
        case .back: line(15, 6, (9, 12), (15, 18))
        case .close: line(6, 6, (18, 18)); line(6, 18, (18, 6))
        case .plus: line(5, 12, (19, 12)); line(12, 5, (12, 19))
        case .signal:
            line(4, 20, (4, 18)); line(9, 20, (9, 15)); line(14, 20, (14, 11)); line(19, 20, (19, 6))
        case .image:
            box(3, 3, 18, 18, 2); dot(9, 9, 2); line(6, 21, (16, 11), (21, 16))
        case .lock:
            box(4, 11, 16, 10, 2); line(8, 11, (8, 7)); curve(16, 7, 12, -2); line(16, 7, (16, 11))
        case .key:
            dot(15, 9, 6); line(9, 10, (3, 16), (3, 21), (7, 21), (7, 18), (10, 18), (13, 15))
            line(16, 8, (16.2, 8))
        case .clipboard:
            box(5, 5, 14, 17, 2); box(9, 2, 6, 5, 1); line(9, 12, (15, 12)); line(9, 16, (13, 16))
        }
        return p
    }
}
