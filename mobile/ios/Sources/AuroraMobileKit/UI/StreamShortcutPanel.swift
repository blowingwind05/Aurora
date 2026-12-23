// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI

@MainActor
struct StreamShortcutPanel: View {
    let mac: Bool
    let maxHeight: CGFloat
    @Binding var editing: Bool
    let send: ([String]) -> Void

    var body: some View {
        ShortcutBoard(mac: mac, maxHeight: maxHeight, editing: $editing, send: send)
            .id(mac)
            .environment(\.colorScheme, .light)
            .foregroundStyle(AuroraPalette.ink)
            .background(AuroraPalette.frame)
            .buttonStyle(.plain)
            .onChange(of: mac) { _ in editing = false }
            .onDisappear { editing = false }
    }
}

private struct ShortcutField: Identifiable {
    let index: Int
    let existing: Bool
    var name: String
    var selected: [String]
    var id: Int { index }

    init(index: Int, item: StreamShortcut?) {
        self.index = index
        existing = item != nil
        name = item?.name ?? ""
        selected = item?.keys ?? []
    }
}

// SwiftUI can recreate the value view on every stream statistics update.
// Read and validate the persisted layout only once per mounted host.
private final class ShortcutSession: ObservableObject {
    @Published var layout: StreamShortcutLayout

    init(mac: Bool) { layout = StreamShortcutLayout(mac: mac) }
}

@MainActor
private struct ShortcutBoard: View {
    let maxHeight: CGFloat
    @Binding var editing: Bool
    let send: ([String]) -> Void
    @StateObject private var session: ShortcutSession
    private var board: StreamShortcutLayout { session.layout }
    @State private var field: ShortcutField?
    @State private var offset: CGFloat = 0
    @State private var saveFailed = false
    @Environment(\.scenePhase) private var phase
    @Environment(\.isEnabled) private var enabled

    init(mac: Bool, maxHeight: CGFloat, editing: Binding<Bool>, send: @escaping ([String]) -> Void) {
        self.maxHeight = maxHeight
        _editing = editing
        self.send = send
        _session = StateObject(wrappedValue: ShortcutSession(mac: mac))
    }

    @Environment(\.streamKeyboardViewportHeight) private var viewportHeight
    private var barHeight: CGFloat { viewportHeight <= 330 ? 36 : 42 }

    var body: some View {
        VStack(spacing: 0) {
            if let item = field, editing {
                ShortcutItemEditor(mac: board.mac, field: item, height: maxHeight, barHeight: barHeight,
                                   cancel: { field = nil }, remove: {
                    session.layout.remove(item.index)
                    field = nil
                }, commit: saveItem)
                .id(item.id)
            } else {
                if editing { toolbar }
                StreamShortcutGrid(items: board.items, mac: board.mac, editing: editing,
                    moving: board.moving, limit: maxHeight - (editing ? barHeight : 0),
                    offset: $offset, tap: tap, swap: { session.layout.swap($0, $1) }, remove: { session.layout.remove($0) })
            }
        }
        .onChange(of: editing) { active in
            if !active { field = nil; session.layout.cancel(); offset = 0 }
        }
        .accessibilityAction(.escape) { if editing { cancelLayer() } }
        .alert("未能保存快捷键", isPresented: $saveFailed) {
            Button("确定", role: .cancel) {}
        }
    }

    private func barAction(_ label: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(label).padding(.horizontal, 12).frame(height: barHeight).contentShape(Rectangle())
        }
    }

    private var toolbar: some View {
        HStack(spacing: 0) {
            barAction("取消", action: cancelLayer).keyboardShortcut(.cancelAction)
            Spacer(minLength: 0)
            if board.moving != nil {
                Text("点按目标位置交换").fontWeight(.semibold).foregroundStyle(AuroraPalette.ink)
                Spacer(minLength: 0)
                barAction("返回") { session.layout.stopMoving() }
                    .foregroundStyle(AuroraPalette.strongBlue)
            } else {
                barAction("恢复默认") { session.layout.restore(); offset = 0 }
                barAction("完成") {
                    do {
                        try session.layout.finish()
                        offset = 0
                        editing = false
                    } catch { saveFailed = true }
                }
                .fontWeight(.semibold).foregroundStyle(AuroraPalette.strongBlue)
            }
        }
        .font(.system(size: 14))
        .foregroundStyle(AuroraPalette.muted)
        .padding(.horizontal, 8)
        .frame(height: barHeight)
        .background(AuroraPalette.white)
    }

    private func cancelLayer() {
        if field != nil { field = nil }
        else if board.moving != nil { session.layout.stopMoving() }
        else { session.layout.cancel(); editing = false; offset = 0 }
    }

    private func tap(_ slot: Int) {
        guard enabled, phase == .active, field == nil, editing == (board.draft != nil) else { return }
        if slot == 0 {
            if editing {
                guard board.moving == nil else { return }
                field = ShortcutField(index: board.items.count, item: nil)
            } else {
                session.layout.begin()
                offset = 0
                editing = true
            }
            return
        }
        let index = slot - 1
        guard board.items.indices.contains(index) else { return }
        if let moving = board.moving {
            session.layout.swap(moving, index)
        } else if editing {
            field = ShortcutField(index: index, item: board.items[index])
        } else if board.draft == nil {
            // One atomic chord. The playback owner validates the current
            // authorization and handles lock/security operations separately.
            send(board.saved[index].keys)
        }
    }

    private func saveItem(_ value: ShortcutField, move: Bool) {
        guard session.layout.replace(at: value.index, name: value.name, keys: value.selected, move: move) else { return }
        let height = ShortcutGridMetrics.height(count: board.items.count, editing: true, limit: maxHeight - barHeight)
        let row = (value.index + 1) / ShortcutGridMetrics.columns
        let rowBottom = CGFloat(row) * ShortcutGridMetrics.pitch + ShortcutGridMetrics.keyHeight
        let visible = ShortcutGridMetrics.visibleHeight(height: height, count: board.items.count, editing: true)
        if rowBottom > visible + offset { offset = max(0, rowBottom - visible + 9) }
        field = nil
    }
}

@MainActor
private struct ShortcutItemEditor: View {
    let mac: Bool
    @State var field: ShortcutField
    let height: CGFloat
    let barHeight: CGFloat
    let cancel: () -> Void
    let remove: () -> Void
    let commit: (ShortcutField, Bool) -> Void
    @FocusState private var naming: Bool

    private var valid: Bool {
        StreamPCLayout.shortcut(field.selected, mac: mac) != nil
    }

    private var preview: String {
        StreamShortcut(name: "", keys: field.selected).binding(mac: mac)
    }

    var body: some View {
        VStack(spacing: 0) {
            GeometryReader { proxy in
                let narrow = proxy.size.width <= 640
                HStack(spacing: narrow ? 2 : 6) {
                    tool("取消", action: cancel).keyboardShortcut(.cancelAction)
                    TextField("名称（可选）", text: $field.name)
                        .focused($naming)
                        .onChange(of: field.name) { value in
                            if value.count > 6 { field.name = String(value.prefix(6)) }
                        }
                        .textFieldStyle(.plain)
                        .font(.system(size: narrow ? 12 : 13))
                        .foregroundStyle(AuroraPalette.ink)
                        .padding(.horizontal, 10)
                        .frame(width: proxy.size.width * 0.22, height: 32)
                        .background(AuroraPalette.keySurface, in: RoundedRectangle(cornerRadius: 7))
                        .overlay(RoundedRectangle(cornerRadius: 7).strokeBorder(AuroraPalette.keyOutline))
                        .accessibilityLabel("快捷键名称")
                        .onSubmit { naming = false }
                    ViewThatFits(in: .horizontal) {
                        Text(preview.isEmpty ? "点按键位组合" : preview).fixedSize()
                        ScrollViewReader { scroll in
                            ScrollView(.horizontal, showsIndicators: false) {
                                Text(verbatim: preview).lineLimit(1).fixedSize().id("binding")
                            }
                            .onChange(of: preview) { _ in scroll.scrollTo("binding", anchor: .trailing) }
                        }
                    }
                    .frame(maxWidth: .infinity)
                    .font(.system(size: narrow ? 12 : 14, weight: .semibold))
                    .foregroundStyle(AuroraPalette.strongBlue)
                    .onTapGesture { naming = false }
                    if field.existing {
                        tool("移动", enabled: valid) { commit(field, true) }
                        tool("移除", color: AuroraPalette.keyDanger, action: remove)
                    }
                    tool("确定", color: AuroraPalette.strongBlue, enabled: valid) {
                        commit(field, false)
                    }
                }
                .padding(.horizontal, narrow ? 4 : 8)
                .frame(height: barHeight)
                .background(AuroraPalette.white)
            }
            .frame(height: barHeight)
            StreamPCKeyPicker(mac: mac, maxHeight: max(0, height - barHeight), selected: $field.selected)
                .simultaneousGesture(TapGesture().onEnded { naming = false })
        }
    }

    private func tool(_ label: String, color: Color = AuroraPalette.muted, enabled: Bool = true,
                      action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(label)
                .font(.system(size: barHeight == 36 ? 12 : 14, weight: label == "确定" ? .semibold : .regular))
                .foregroundStyle(enabled ? color : AuroraPalette.disabledText)
                .fixedSize()
                .padding(.horizontal, barHeight == 36 ? 7 : 12)
                .frame(height: barHeight)
                .contentShape(Rectangle())
        }
        .disabled(!enabled)
    }
}
