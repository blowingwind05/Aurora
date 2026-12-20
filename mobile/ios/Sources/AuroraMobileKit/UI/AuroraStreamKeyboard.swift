// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI

@MainActor
struct StreamKeyboard: View {
    @ObservedObject var store: AuroraMobileStore
    let session: ActiveStreamSession
    let maxHeight: CGFloat
    let compose: () -> Void
    let close: () -> Void

    private enum Tab { case common, function, layout }
    @State private var tab = Tab.common
    private typealias Key = ExtendedKeySpec

    private var rows: [[Key]] {
        switch tab {
        case .common:
            let mac = session.activeKeyboardKey == "macos"
            let command = mac ? 8 : 2
            return [
                [
                    Key(label: "Esc", vk: 27), Key(label: "Tab", vk: 9),
                    Key(label: "Ctrl", sticky: true, modBit: 2),
                    Key(label: mac ? "Opt" : "Alt", sticky: true, modBit: 4),
                    Key(label: "Shift", sticky: true, modBit: 1),
                    Key(label: mac ? "Cmd" : "Win", sticky: true, modBit: 8),
                    Key(label: "Del", vk: 46), Key(label: "←", vk: 37),
                    Key(label: "↑", vk: 38), Key(label: "↓", vk: 40), Key(label: "→", vk: 39)
                ],
                [
                    Key(label: "复制", vk: 67, mod: command), Key(label: "粘贴", vk: 86, mod: command),
                    Key(label: "撤销", vk: 90, mod: command), Key(label: "切换窗口", vk: 9, mod: mac ? 8 : 4, weight: 1.2),
                    Key(label: "显示桌面", vk: 68, mod: 8, weight: 1.2), Key(label: "Ctrl+Alt+Del", vk: 46, mod: 6, weight: 1.4)
                ]
            ]
        case .function:
            return [
                (1...12).map { Key(label: "F\($0)", vk: 111 + $0) },
                [Key(label: "Home", vk: 36), Key(label: "End", vk: 35), Key(label: "PgUp", vk: 33),
                 Key(label: "PgDn", vk: 34), Key(label: "截屏", vk: 44), Key(label: "Enter", vk: 13)]
            ]
        case .layout:
            return store.keyboardLayouts[session.activeKeyboardKey]?.rows
                ?? AuroraVkPlanRepository.fallbackKeyboards[session.activeKeyboardKey]?.rows ?? []
        }
    }

    var body: some View {
        let keys = rows
        let rowsHeight = max(44, min(maxHeight - 55, CGFloat(keys.count) * 46 - 4))
        VStack(spacing: 5) {
            HStack(spacing: 4) {
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 4) {
                        tabButton("常用键", .common)
                        tabButton("功能 / 方向", .function)
                        Button(action: compose) {
                            HStack(spacing: 4) {
                                StreamIcon(.keyboard, size: 13)
                                Text("系统输入法")
                            }
                            .padding(.horizontal, 8).frame(height: 36)
                            .background(AuroraPalette.frame, in: RoundedRectangle(cornerRadius: 6))
                        }
                        Menu {
                            ForEach(["windows", "macos", "terminal"], id: \.self) { id in
                                Button(layoutTitle(id)) {
                                    store.switchKeyboardLayout(id)
                                    tab = .layout
                                }
                            }
                        } label: {
                            Text(tab == .layout ? layoutTitle(session.activeKeyboardKey) : "更多布局")
                                .padding(.horizontal, 8).frame(height: 36)
                                .foregroundColor(tab == .layout ? AuroraPalette.blue : AuroraPalette.muted)
                        }
                    }
                }
                Button(action: close) {
                    StreamIcon(.close, size: 16).frame(width: 44, height: 36).contentShape(Rectangle())
                }
                .accessibilityLabel("收起扩展键盘")
                .keyboardShortcut(.cancelAction)
            }
            .font(.system(size: 12)).foregroundColor(AuroraPalette.muted)
            ScrollView {
                VStack(spacing: 4) {
                    ForEach(keys.indices, id: \.self) { index in
                        keyRow(keys[index], combo: tab == .common && index == 1)
                    }
                }
            }
            .frame(height: rowsHeight)
            .id(tab)
        }
        .buttonStyle(.plain)
        .padding(.horizontal, 8).padding(.vertical, 6)
        .contentShape(Rectangle())
        .background(AuroraPalette.keyboardSurface, in: RoundedRectangle(cornerRadius: 12))
        .overlay(RoundedRectangle(cornerRadius: 12).strokeBorder(AuroraPalette.line))
        .shadow(color: AuroraPalette.keyboardShadow, radius: 8, y: 4)
        .environment(\.colorScheme, .light)
        .accessibilityElement(children: .contain)
        .accessibilityLabel("快捷扩展键盘")
        .accessibilityAction(.escape) { close() }
    }

    private func layoutTitle(_ id: String) -> String {
        switch id {
        case "windows": return "Windows"
        case "macos": return "macOS"
        default: return "终端"
        }
    }

    private func tabButton(_ title: String, _ target: Tab) -> some View {
        Button { tab = target } label: {
            Text(title).fontWeight(tab == target ? .semibold : .regular)
                .foregroundColor(tab == target ? AuroraPalette.blue : AuroraPalette.muted)
                .padding(.horizontal, 8).frame(height: 36)
                .background(tab == target ? AuroraPalette.white : AuroraPalette.frame, in: RoundedRectangle(cornerRadius: 6))
        }
        .accessibilityAddTraits(tab == target ? .isSelected : [])
    }

    private func keyRow(_ keys: [Key], combo: Bool) -> some View {
        GeometryReader { geo in
            let total = max(1, keys.reduce(0.0) { $0 + $1.weight })
            let unit = (geo.size.width - CGFloat(keys.count - 1) * 4) / CGFloat(total)
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 4) {
                    ForEach(keys.indices, id: \.self) { index in
                        let key = keys[index]
                        keyButton(key, combo: combo, width: max(42, unit * CGFloat(key.weight)))
                    }
                }
            }
        }
        .frame(height: 42)
    }

    private func keyButton(_ key: Key, combo: Bool, width: CGFloat) -> some View {
        let sticky = key.sticky && (session.stickyModifiers & key.modBit != 0)
        let foreground = combo ? AuroraPalette.strongBlue : AuroraPalette.ink
        let background = combo ? AuroraPalette.presetFill : AuroraPalette.white
        return Button {
            guard !session.watchOnly else { return }
            if key.sticky && key.modBit != 0 {
                store.toggleStickyModifier(key.modBit)
            } else if let text = key.text, !text.isEmpty {
                store.sendKeyboardText(text)
            } else if key.vk > 0 {
                store.sendKeyTap(vk: key.vk, mod: key.mod, pressed: true)
                store.sendKeyTap(vk: key.vk, mod: key.mod, pressed: false)
            }
        } label: {
            Text(key.label).font(.system(size: 11.5, weight: .semibold))
                .foregroundColor(sticky ? AuroraPalette.white : foreground)
                .lineLimit(1).minimumScaleFactor(0.75)
                .frame(width: width, height: 42)
                .background(sticky ? AuroraPalette.blue : background, in: RoundedRectangle(cornerRadius: 7))
                .overlay(RoundedRectangle(cornerRadius: 7).strokeBorder(AuroraPalette.line))
        }
        .accessibilityAddTraits(sticky ? .isSelected : [])
    }
}

struct StreamTextComposer: View {
    let send: (String) -> Void
    @Environment(\.dismiss) private var dismiss
    @State private var text = ""
    @FocusState private var focused: Bool

    var body: some View {
        VStack(spacing: 12) {
            HStack {
                Button("取消") { dismiss() }.keyboardShortcut(.cancelAction)
                Spacer()
                Text("发送文字到电脑").font(.headline)
                Spacer()
                Button("发送") {
                    send(text)
                    dismiss()
                }
                .disabled(text.trimmingCharacters(in: .newlines).isEmpty)
            }
            TextEditor(text: $text)
                .focused($focused)
                .overlay(RoundedRectangle(cornerRadius: 8).stroke(AuroraPalette.line))
                .accessibilityLabel("输入发送到电脑的文字")
        }
        .padding()
        .tint(AuroraPalette.blue)
        .onAppear { focused = true }
    }
}
