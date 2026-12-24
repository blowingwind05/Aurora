// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI

@MainActor
struct StreamGameControls: View {
    @ObservedObject var store: AuroraMobileStore
    let profile: HostStreamProfile
    let size: CGSize
    let usePreset: Bool
    let epoch: UUID
    let gamepad: Bool
    @State private var pad = PadState()

    var body: some View {
        ZStack {
            if gamepad {
                shoulders
                stick.position(x: 90, y: size.height - 84)
                faceButtons.position(x: size.width - 94, y: size.height - 88)
            } else if usePreset, let preset = store.vkPresets.first(where: { $0.id == profile.activeVkPresetId }) {
                presetControls(preset)
            } else {
                stick.position(x: 90, y: size.height - 84)
                shortcutKeys.position(x: size.width - 110, y: size.height - 76.5)
            }
        }
        .frame(width: size.width, height: size.height)
        .onDisappear {
            if gamepad {
                pad = PadState()
                pad.send(to: store.streamEngine, epoch: epoch)
            } else {
                store.onVkWheelVector(dx: 0, dy: 0)
            }
        }
    }

    private var stick: some View {
        StreamStick(wasd: !gamepad) { vector in
            if gamepad {
                pad.vector = vector
                pad.send(to: store.streamEngine, epoch: epoch)
            } else {
                store.onVkWheelVector(dx: Float(vector.width), dy: Float(vector.height))
            }
        }
    }

    private var shoulders: some View {
        HStack(spacing: 8) {
            padButton(.l2)
            padButton(.l1)
            Spacer()
            padButton(.r1)
            padButton(.r2)
        }
        .padding(.horizontal, 32)
        .position(x: size.width / 2, y: 58)
    }

    private var faceButtons: some View {
        ZStack {
            padButton(.y).offset(y: -41)
            padButton(.x).offset(x: -41)
            padButton(.b).offset(x: 41)
            padButton(.a).offset(y: 41)
        }
        .frame(width: 126, height: 126)
    }

    private func padButton(_ key: PadButton) -> some View {
        StreamHoldKey(label: key.rawValue, diameter: 44, shoulder: key.shoulder, primary: key == .a) { down in
            if down { pad.buttons.insert(key) } else { pad.buttons.remove(key) }
            pad.send(to: store.streamEngine, epoch: epoch)
        }
    }

    private var shortcutKeys: some View {
        VStack(spacing: 9) {
            HStack(spacing: 9) {
                shortcut("Q", 81)
                shortcut("E", 69)
                shortcut("R", 82)
            }
            HStack(spacing: 9) {
                shortcut("Shift", 16)
                StreamHoldKey(label: "左键", primary: true) { down in
                    store.streamEngine.sendMouseButton(button: 1, pressed: down)
                }
                shortcut("Space", 32)
            }
        }
    }

    private func shortcut(_ label: String, _ vk: Int) -> some View {
        StreamHoldKey(label: label) { store.sendKeyTap(vk: vk, mod: 0, pressed: $0) }
    }

    private func presetControls(_ preset: VkPlanPreset) -> some View {
        ForEach(preset.controls) { control in
            let diameter = max(44, CGFloat(control.radiusDp) * 2)
            let x = size.width * CGFloat(control.relX / 100)
            let y = size.height * CGFloat(control.relY / 100)
            Group {
                if control.type == "direction_wheel" {
                    StreamStick(wasd: true, diameter: diameter) { vector in
                        store.onVkWheelVector(dx: Float(vector.width), dy: Float(vector.height))
                    }
                } else if control.type == "scroll_strip" {
                    ScrollStrip(label: control.label, diameter: diameter, scroll: store.handleTouchpadScroll)
                } else {
                    let primary = control.type == "mouse_button" && control.mouseButton == 1
                    StreamHoldKey(label: control.label, diameter: diameter, primary: primary) { down in
                        if control.type == "mouse_button", let button = UInt8(exactly: control.mouseButton) {
                            store.streamEngine.sendMouseButton(button: button, pressed: down)
                        } else if control.vkCode > 0 {
                            store.sendKeyTap(vk: control.vkCode, mod: control.modifiers, pressed: down)
                        }
                    }
                }
            }
            .position(x: x, y: y)
        }
    }
}

private enum PadButton: String, Hashable {
    case x = "X", y = "Y", a = "A", b = "B", l1 = "L1", l2 = "L2", r1 = "R1", r2 = "R2"
    var shoulder: Bool { self == .l1 || self == .l2 || self == .r1 || self == .r2 }
    var mask: Int32 {
        switch self {
        case .a: return 0x1000
        case .b: return 0x2000
        case .x: return 0x4000
        case .y: return 0x8000
        case .l1: return 0x0100
        case .r1: return 0x0200
        case .l2, .r2: return 0
        }
    }
}

// Each Moonlight packet represents the entire pad, even when only one finger moved.
private struct PadState {
    var vector: CGSize = .zero
    var buttons: Set<PadButton> = []

    @MainActor func send(to engine: AuroraAppleStreamEngine, epoch: UUID) {
        engine.sendGamepadState(
            buttonFlags: buttons.reduce(Int32(0)) { $0 | $1.mask },
            leftTrigger: buttons.contains(.l2) ? 255 : 0,
            rightTrigger: buttons.contains(.r2) ? 255 : 0,
            lx: Int16(vector.width * 32767), ly: Int16(-vector.height * 32767), rx: 0, ry: 0, epoch: epoch
        )
    }
}

private struct StreamHoldKey: View {
    let label: String
    var diameter: CGFloat = 46
    var shoulder = false
    var primary = false
    let change: (Bool) -> Void
    @State private var held = false
    @GestureState private var touching = false

    var body: some View {
        let shape = RoundedRectangle(cornerRadius: shoulder ? 16 : diameter / 2)
        Text(label)
            .font(.system(size: 11.5, weight: .bold)).foregroundColor(AuroraPalette.white)
            .lineLimit(1).minimumScaleFactor(0.7)
            .frame(width: shoulder ? 56 : diameter, height: diameter)
            .background(held ? AuroraPalette.gamePressed : (primary ? AuroraPalette.gamePrimary : AuroraPalette.gameGlass), in: shape)
            .overlay(shape.strokeBorder(AuroraPalette.gameOutline, lineWidth: 1.5))
            .scaleEffect(held ? 0.92 : 1)
            .contentShape(shape)
            .gesture(DragGesture(minimumDistance: 0)
                .updating($touching) { _, active, _ in active = true }
                .onChanged { _ in setHeld(true) }
                .onEnded { _ in setHeld(false) })
            .onChange(of: touching) { if !$0 { setHeld(false) } }
            .onDisappear { setHeld(false) }
            .accessibilityAddTraits(.isButton)
            .accessibilityAction { setHeld(true); setHeld(false) }
    }

    private func setHeld(_ down: Bool) {
        guard held != down else { return }
        held = down
        change(down)
    }
}

private struct StreamStick: View {
    let wasd: Bool
    var diameter: CGFloat = 116
    let change: (CGSize) -> Void
    @State private var vector: CGSize = .zero
    @GestureState private var touching = false

    var body: some View {
        let radius = diameter / 2
        let travel = max(1, radius - 21)
        ZStack {
            Circle().fill(AuroraPalette.wheelGlass)
                .overlay(Circle().strokeBorder(AuroraPalette.wheelOutline, lineWidth: 1.5))
            if wasd {
                direction("W", 0, -1)
                direction("S", 0, 1)
                direction("A", -1, 0)
                direction("D", 1, 0)
            }
            Circle().fill(touching ? AuroraPalette.white : AuroraPalette.wheelThumb)
                .frame(width: 42, height: 42).shadow(color: AuroraPalette.wheelShadow, radius: 6, y: 4)
                .offset(x: vector.width * travel, y: vector.height * travel)
        }
        .frame(width: diameter, height: diameter)
        .contentShape(Circle())
        .gesture(DragGesture(minimumDistance: 0, coordinateSpace: .local)
            .updating($touching) { _, down, _ in down = true }
            .onChanged { value in
                let x = value.location.x - radius
                let y = value.location.y - radius
                let length = max(travel, hypot(x, y))
                vector = CGSize(width: x / length, height: y / length)
                change(vector)
            }
            .onEnded { _ in reset() })
        .onChange(of: touching) { if !$0 { reset() } }
        .onDisappear { reset() }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(wasd ? "WASD 方向轮盘" : "左摇杆")
        .accessibilityAction(named: Text("向上")) { nudge(0, -1) }
        .accessibilityAction(named: Text("向下")) { nudge(0, 1) }
        .accessibilityAction(named: Text("向左")) { nudge(-1, 0) }
        .accessibilityAction(named: Text("向右")) { nudge(1, 0) }
    }

    private func direction(_ name: String, _ x: CGFloat, _ y: CGFloat) -> some View {
        let active = vector.width * x + vector.height * y > 0.35
        return Text(name).font(.system(size: 11, weight: .bold))
            .foregroundColor(active ? AuroraPalette.gameHighlight : AuroraPalette.gameLabel)
            .offset(x: x * (diameter / 2 - 14), y: y * (diameter / 2 - 14))
    }

    private func reset() {
        guard vector != .zero else { return }
        vector = .zero
        change(.zero)
    }

    private func nudge(_ x: CGFloat, _ y: CGFloat) {
        change(CGSize(width: x, height: y))
        change(.zero)
    }
}

private struct ScrollStrip: View {
    let label: String
    let diameter: CGFloat
    let scroll: (CGFloat) -> Void
    @State private var lastY: CGFloat = 0
    @GestureState private var tracking = false

    var body: some View {
        Text(label).font(.system(size: 11, weight: .bold)).foregroundColor(AuroraPalette.white)
            .frame(width: diameter, height: diameter)
            .background(AuroraPalette.gameGlass, in: Circle())
            .gesture(DragGesture(minimumDistance: 0)
                .updating($tracking) { _, active, _ in active = true }
                .onChanged { value in
                    scroll(value.translation.height - lastY)
                    lastY = value.translation.height
                }
                .onEnded { _ in lastY = 0 })
            .onChange(of: tracking) { if !$0 { lastY = 0 } }
            .accessibilityAdjustableAction { scroll($0 == .increment ? -32 : 32) }
    }
}
