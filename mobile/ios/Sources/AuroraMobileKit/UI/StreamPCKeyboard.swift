// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI
#if os(iOS)
import UIKit
#endif

private struct StreamKeyboardHeightKey: EnvironmentKey {
    static let defaultValue: CGFloat = 390
}

extension EnvironmentValues {
    var streamKeyboardViewportHeight: CGFloat {
        get { self[StreamKeyboardHeightKey.self] }
        set { self[StreamKeyboardHeightKey.self] = newValue }
    }
}

@MainActor
struct StreamPCKeyPicker: View {
    let mac: Bool
    let maxHeight: CGFloat
    @Binding var selected: [String]
    @State private var fn = false

    var body: some View {
        StreamPCKeys(mac: mac, maxHeight: maxHeight, editing: true, combine: false, caps: false,
                     selected: Set(selected), held: [], fn: fn) { code, phase in
            guard phase == .down else { return }
            if code == StreamPCLayout.action {
                selected.removeAll()
                fn = false
            } else if code == "Fn" {
                fn.toggle()
            } else {
                let key = fn ? StreamPCLayout.fn[code] ?? code : code
                if selected.contains(key) { selected.removeAll { $0 == key } }
                else { selected.append(key) }
            }
        }
    }
}

@MainActor
struct StreamPCKeyboard: View {
    let mac: Bool
    let maxHeight: CGFloat
    let send: (StreamPCPresses.Event) -> Void
    @State private var presses = StreamPCPresses()

    var body: some View {
        StreamPCKeys(mac: mac, maxHeight: maxHeight, editing: false, combine: presses.combine, caps: presses.caps,
                     selected: presses.selected, held: presses.held, fn: presses.modifiers.contains("Fn")) { code, phase in
            let now = ProcessInfo.processInfo.systemUptime
            let events = phase == .down ? presses.press(code, mac: mac, time: now)
                : presses.lift(code, cancelled: phase == .cancel, time: now)
            events.forEach(send)
        }
        .onDisappear {
            presses = StreamPCPresses()
            send(.release)
        }
    }
}

private enum ContactPhase { case down, up, cancel }

private struct StreamPCKeys: View {
    @Environment(\.streamKeyboardViewportHeight) private var viewportHeight
    let mac: Bool
    let maxHeight: CGFloat
    let editing: Bool
    let combine: Bool
    let caps: Bool
    let selected: Set<String>
    let held: Set<String>
    let fn: Bool
    let contact: (String, ContactPhase) -> Void

    private var height: CGFloat {
        StreamPCLayout.panelHeight(viewportHeight: viewportHeight, available: maxHeight)
    }

    var body: some View {
        GeometryReader { proxy in
            let width = proxy.size.width
            let padding: CGFloat = width <= 640 ? 6 : 10
            let gap: CGFloat = min(6, max(3, width * 0.0065))
            let side = mac ? 0 : (width - 2 * padding - gap - 4) / 15
            let main = width - padding * 2 - (mac ? 0 : side + gap + 4)
            let rowHeight = max(1, (height - StreamPCLayout.panelInsets(viewportHeight)) / 6)
            let rows = StreamPCLayout.rows(mac: mac)
            VStack(spacing: 4) {
                ForEach(0..<6, id: \.self) { index in
                    HStack(spacing: gap + 4) {
                        row(rows[index], index: index, width: main, gap: index == 0 ? min(5, max(2, width * 0.005)) : gap)
                            .frame(width: main)
                        if !mac {
                            cap(StreamPCLayout.navigation[index], small: true)
                                .frame(width: side)
                        }
                    }
                    .frame(height: rowHeight)
                }
            }
            .padding(.horizontal, padding).padding(.top, viewportHeight <= 345 ? 6 : 8)
        }
        .frame(height: height)
    }

    private func weight(_ code: String) -> CGFloat {
        switch code {
        case "PrtSc", "ScrLk", "Pause": return 1.15
        case "Backspace": return mac ? 1.7 : 2.25
        case "Tab": return 1.4
        case "Caps", "Enter": return 1.55
        case "Space": return 5
        default: return 1
        }
    }

    private func row(_ codes: [String], index: Int, width: CGFloat, gap: CGFloat) -> some View {
        let unit = (width - 13 * gap) / 14
        let bottom = unit * 11 + gap * 10
        let regular = index == 5 ? Array(codes.dropLast(3)) : codes
        let available = index == 5 ? bottom : width
        let step = (available - CGFloat(regular.count - 1) * gap) / regular.reduce(CGFloat.zero) { $0 + weight($1) }
        return HStack(spacing: gap) {
            ForEach(regular, id: \.self) { code in
                cap(code, small: index == 0)
                    .frame(width: index == 4 ? (code == "Shift" ? 2 * unit + gap : unit) : step * weight(code))
            }
            if index == 4 {
                AuroraPalette.clear.frame(width: unit)
            } else if index == 5 {
                ForEach(Array(codes.suffix(3)), id: \.self) { code in
                    cap(code, small: false).frame(width: unit)
                }
            }
        }
    }

    private func cap(_ code: String, small: Bool) -> some View {
        let action = code == StreamPCLayout.action
        let resolved = fn ? StreamPCLayout.fn[code] ?? code : code
        let shift = held.contains("Shift") || selected.contains("Shift")
        let label = action && editing ? "清空" : StreamPCLayout.label(resolved, mac: mac, shift: shift, caps: caps)
        let selectedKey = code == "Fn" ? fn : selected.contains(resolved) || (action && combine) || (code == "Caps" && caps)
        let pressed = held.contains(code)
        let auxiliary = code.count > 1 && code != "Space" && !(code.first == "F" && code != "Fn") || "←↑↓→".contains(code)
        let base = auxiliary ? AuroraPalette.keyAuxiliary : AuroraPalette.keySurface
        let fill = pressed ? AuroraPalette.keyDown : selectedKey ? AuroraPalette.keySelected : base
        return Text(label)
            .font(.system(size: small ? 12 : auxiliary ? 13 : 14, weight: selectedKey ? .semibold : auxiliary ? .medium : .regular))
            .lineLimit(1).minimumScaleFactor(0.58)
            .foregroundColor(selectedKey && !pressed ? AuroraPalette.strongBlue : AuroraPalette.ink)
            .padding(.horizontal, 1)
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(fill, in: RoundedRectangle(cornerRadius: 7))
            .overlay {
                if selectedKey && !pressed {
                    RoundedRectangle(cornerRadius: 7).strokeBorder(AuroraPalette.blue, lineWidth: 1)
                }
            }
            .shadow(color: pressed || selectedKey ? AuroraPalette.clear : AuroraPalette.keyOutline, radius: 0, y: 1)
            .contentShape(Rectangle())
            #if os(iOS)
            .overlay(KeyContact { contact(code, $0) }.accessibilityHidden(true))
            #else
            .onTapGesture { contact(code, .down); contact(code, .up) }
            #endif
            .accessibilityAddTraits(selectedKey ? [.isButton, .isSelected] : .isButton)
            .accessibilityAction { contact(code, .down); contact(code, .up) }
    }
}

#if os(iOS)
// One UIKit touch owner per key. UIKit delivers the matching up/cancel even
// when a finger leaves its original cap, independently of all other fingers.
private struct KeyContact: UIViewRepresentable {
    let contact: (ContactPhase) -> Void

    func makeUIView(context: Context) -> ContactView { ContactView() }
    func updateUIView(_ view: ContactView, context: Context) { view.contact = contact }

    final class ContactView: UIView {
        var contact: ((ContactPhase) -> Void)?
        private var finger: UITouch?

        override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
            guard finger == nil, let first = touches.first else { return }
            finger = first
            contact?(.down)
        }

        private func finish(_ touches: Set<UITouch>, _ phase: ContactPhase) {
            guard let active = finger, touches.contains(active) else { return }
            finger = nil
            contact?(phase)
        }

        override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) { finish(touches, .up) }
        override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) { finish(touches, .cancel) }
    }
}
#endif
