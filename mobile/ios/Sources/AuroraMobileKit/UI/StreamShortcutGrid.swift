// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI

@MainActor
struct StreamShortcutGrid: View {
    let items: [StreamShortcut]
    let mac: Bool
    let editing: Bool
    let moving: Int?
    let limit: CGFloat
    @Binding var offset: CGFloat
    let tap: (Int) -> Void
    let swap: (Int, Int) -> Void
    let remove: (Int) -> Void

    @State private var drag: ShortcutDrag?
    @GestureState private var tracking = false
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.scenePhase) private var phase

    var body: some View {
        GeometryReader { proxy in
            let grid = ShortcutGridMetrics(width: proxy.size.width, height: proxy.size.height,
                                           count: items.count, editing: editing)
            ZStack(alignment: .topLeading) {
                if editing {
                    content(grid)
                        .offset(y: -grid.clamp(offset))
                        .frame(width: grid.viewport.width, height: grid.viewport.height, alignment: .topLeading)
                        .clipped()
                        .offset(x: grid.viewport.minX, y: grid.viewport.minY)
                        .accessibilityScrollAction { direction in
                            if direction == .top { offset = grid.clamp(offset + 50) }
                            if direction == .bottom { offset = grid.clamp(offset - 50) }
                        }
                    trash(grid)
                    // Stable hit surface: swapping a pair never changes the
                    // coordinate space, nor clips the floating key to a row.
                    AuroraPalette.clear
                        .frame(width: grid.bounds.width, height: grid.bounds.height)
                        .contentShape(Rectangle())
                        .gesture(editGesture(grid))
                        .accessibilityHidden(true)
                    if let drag, let slot = drag.source, let rect = drag.floating, items.indices.contains(slot - 1) {
                        face(items[slot - 1], grid: grid)
                            .frame(width: rect.width, height: rect.height)
                            .background(AuroraPalette.white, in: RoundedRectangle(cornerRadius: 7))
                            .overlay(RoundedRectangle(cornerRadius: 7)
                                .strokeBorder(drag.removing ? AuroraPalette.keyDanger : AuroraPalette.keyOutline,
                                              lineWidth: 1))
                            .shadow(color: AuroraPalette.keyboardShadow, radius: 6, y: 4)
                            .position(x: rect.midX, y: rect.midY)
                            .allowsHitTesting(false)
                            .accessibilityHidden(true)
                    }
                } else {
                    ScrollView(.vertical, showsIndicators: false) {
                        content(grid)
                    }
                    .scrollDisabled(grid.maxOffset == 0)
                    .frame(width: grid.viewport.width, height: grid.viewport.height, alignment: .topLeading)
                    .offset(x: grid.viewport.minX, y: grid.viewport.minY)
                }
            }
            .frame(width: proxy.size.width, height: proxy.size.height, alignment: .topLeading)
            .onChange(of: grid) { next in
                drag = nil
                offset = next.clamp(offset)
            }
        }
        .frame(height: ShortcutGridMetrics.height(count: items.count, editing: editing, limit: limit))
        .onChange(of: tracking) { if !$0 { drag = nil } }
        .onChange(of: phase) { if $0 != .active { drag = nil } }
        .onDisappear { drag = nil }
    }

    private func content(_ grid: ShortcutGridMetrics) -> some View {
        ZStack(alignment: .topLeading) {
            Button { tap(0) } label: {
                HStack(spacing: 4) {
                    StreamIcon(editing ? .plus : .pencil, size: 16)
                    Text(editing ? "添加" : "编辑")
                        .font(.system(size: grid.bounds.width <= 720 ? 12 : 13, weight: .semibold))
                }
                .foregroundStyle(editing ? AuroraPalette.strongBlue : AuroraPalette.ink)
                .frame(width: grid.keyWidth, height: ShortcutGridMetrics.keyHeight)
                .contentShape(Rectangle())
            }
            .buttonStyle(ShortcutKeyStyle(manage: true, editing: editing, selected: false,
                                          pressed: drag?.source == 0 && drag?.mode == .tap))
            .disabled(moving != nil)
            .accessibilityIdentifier("shortcuts.manage")
            ForEach(Array(items.enumerated()), id: \.element.id) { index, item in
                let slot = index + 1
                let display = drag?.position(of: slot) ?? slot
                let frame = grid.frame(slot: display, offset: 0)
                let lifted = drag?.source == slot && drag?.mode == .move
                Button { tap(slot) } label: {
                    face(item, grid: grid)
                        .frame(width: grid.keyWidth, height: ShortcutGridMetrics.keyHeight)
                        .contentShape(Rectangle())
                }
                .buttonStyle(ShortcutKeyStyle(manage: false, editing: editing, selected: moving == index,
                                              pressed: drag?.source == slot && drag?.mode == .tap))
                .accessibilityLabel(item.name.isEmpty ? item.binding(mac: mac) : item.name)
                .accessibilityValue(item.name.isEmpty ? "" : item.binding(mac: mac))
                .accessibilityAddTraits(moving == index ? .isSelected : [])
                .accessibilityIdentifier("shortcuts.slot.\(slot)")
                .opacity(lifted ? 0 : 1)
                .offset(x: frame.minX - grid.viewport.minX, y: frame.minY - grid.viewport.minY)
                .animation(reduceMotion || lifted ? nil : .easeOut(duration: 0.125), value: display)
            }
        }
        .frame(width: grid.viewport.width, height: grid.contentHeight, alignment: .topLeading)
    }

    private func face(_ item: StreamShortcut, grid: ShortcutGridMetrics) -> some View {
        let narrow = grid.bounds.width <= 720
        let code = item.binding(mac: mac)
        return VStack(spacing: 2) {
            Text(verbatim: item.name.isEmpty ? code : item.name)
                .font(.system(size: narrow ? 12 : 13, weight: item.name.isEmpty ? .regular : .semibold))
            if !item.name.isEmpty {
                Text(verbatim: code)
                    .font(.system(size: min(11, max(9, grid.bounds.width * 0.0158))))
                    .foregroundStyle(AuroraPalette.muted)
            }
        }
        .lineLimit(1)
        .truncationMode(.tail)
        .padding(.horizontal, 2)
    }

    private func trash(_ grid: ShortcutGridMetrics) -> some View {
        let armed = drag?.removing == true
        return HStack(spacing: 6) {
            StreamIcon(.trash, size: 17)
            Text(armed ? "松手移除" : "拖到此处移除")
                .font(.system(size: 13, weight: armed ? .semibold : .regular))
        }
        .foregroundStyle(armed ? AuroraPalette.dangerText : AuroraPalette.muted)
        .frame(width: grid.trash.width, height: grid.trash.height)
        .background(armed ? AuroraPalette.dangerFill : AuroraPalette.keySurface,
                    in: RoundedRectangle(cornerRadius: 8))
        .position(x: grid.trash.midX, y: grid.trash.midY)
        .accessibilityIdentifier("shortcuts.trash")
    }

    private func editGesture(_ grid: ShortcutGridMetrics) -> some Gesture {
        DragGesture(minimumDistance: 0, coordinateSpace: .local)
            .updating($tracking) { _, active, _ in active = true }
            .onChanged { value in
                guard phase == .active, grid.viewport.contains(value.startLocation) else { return }
                var next = drag ?? ShortcutDrag(origin: value.startLocation, time: value.time,
                                                 offset: grid.clamp(offset), grid: grid)
                next.update(value.location, time: value.time, grid: grid, movingByTap: moving != nil)
                if next.mode == .scroll { offset = grid.clamp(next.offset - value.translation.height) }
                drag = next
            }
            .onEnded { value in
                guard var gesture = drag, phase == .active else { return }
                gesture.update(value.location, time: value.time, grid: grid, movingByTap: moving != nil)
                drag = nil
                switch gesture.mode {
                case .tap:
                    if let slot = gesture.source, grid.slot(at: value.location, offset: gesture.offset) == slot {
                        tap(slot)
                    }
                case .scroll:
                    let proposed = grid.clamp(gesture.offset - value.predictedEndTranslation.height)
                    let snapped = (proposed / ShortcutGridMetrics.pitch).rounded() * ShortcutGridMetrics.pitch
                    let destination = grid.maxOffset - proposed < abs(proposed - snapped) ? grid.maxOffset : grid.clamp(snapped)
                    withAnimation(reduceMotion ? nil : .easeOut(duration: 0.18)) { offset = destination }
                case .move:
                    guard let source = gesture.source else { return }
                    if gesture.removing { remove(source - 1) }
                    else if let target = gesture.target, source != target, grid.viewport.contains(value.location) {
                        swap(source - 1, target - 1)
                    }
                case .ignored: break
                }
            }
    }
}

private struct ShortcutKeyStyle: ButtonStyle {
    let manage: Bool
    let editing: Bool
    let selected: Bool
    let pressed: Bool

    func makeBody(configuration: Configuration) -> some View {
        let down = configuration.isPressed || pressed
        let add = editing && manage
        let base = add ? AuroraPalette.clear : (manage ? AuroraPalette.keyAuxiliary : AuroraPalette.keySurface)
        let shape = RoundedRectangle(cornerRadius: 7)
        configuration.label
            .foregroundStyle(selected ? AuroraPalette.strongBlue : AuroraPalette.ink)
            .background(down ? AuroraPalette.keyDown : (selected ? AuroraPalette.keySelected : base), in: shape)
            .overlay {
                if add {
                    shape.strokeBorder(AuroraPalette.keyHint, style: StrokeStyle(lineWidth: 1, dash: [4, 3]))
                } else if editing {
                    shape.strokeBorder(selected ? AuroraPalette.blue : AuroraPalette.keyOutline, lineWidth: 1)
                }
            }
            .shadow(color: add || down ? AuroraPalette.clear : AuroraPalette.keyOutline, radius: 0, y: 1)
    }
}
