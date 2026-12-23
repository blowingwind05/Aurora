// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI

enum StreamKeyboardPage: String, CaseIterable {
    case ime = "系统输入法"
    case shortcuts = "快捷键"
    case computer = "电脑键盘"
}

@MainActor
struct StreamKeyboard: View {
    @ObservedObject var store: AuroraMobileStore
    let session: ActiveStreamSession
    let size: CGSize
    let inputEpoch: UUID?
    @Binding var page: StreamKeyboardPage
    @Binding var editing: Bool
    let close: () -> Void

    private var mac: Bool { session.device.isMacHost }
    private var barHeight: CGFloat { size.height <= 330 ? 36 : 42 }
    private var available: CGFloat { max(0, size.height - 72 - (editing ? 0 : barHeight)) }

    var body: some View {
        VStack(spacing: 0) {
            if !editing && (page != .ime || inputEpoch == nil) { bar }
            switch page {
            case .ime:
                #if os(iOS)
                if let epoch = inputEpoch {
                    StreamSystemInput(bar: bar, height: barHeight, send: { event in
                        guard page == .ime, !editing else { return }
                        store.forwardSystemInput(event, epoch: epoch)
                    }, blur: {
                        if page == .ime && store.activeSession?.displayEpoch == epoch &&
                            store.activeSession?.extendedKeyboardVisible == true { close() }
                    })
                    .id(epoch)
                    .frame(width: 1, height: 1).clipped()
                }
                #else
                bar
                #endif
            case .shortcuts:
                StreamShortcutPanel(mac: mac, maxHeight: available, editing: $editing) { codes in
                    guard !editing, page == .shortcuts, let epoch = inputEpoch,
                          let action = StreamPCLayout.shortcut(codes, mac: mac) else { return }
                    store.remoteKeyboard(.action(action), epoch: epoch, mac: mac)
                }
            case .computer:
                if let epoch = inputEpoch {
                    StreamPCKeyboard(mac: mac, maxHeight: available) { event in
                        guard page == .computer, !editing else { return }
                        store.remoteKeyboard(event, epoch: epoch, mac: mac)
                    }
                    .id(epoch)
                }
            }
        }
        .buttonStyle(.plain)
        .frame(maxWidth: .infinity)
        .background(AuroraPalette.frame)
        .shadow(color: AuroraPalette.keyboardShadow, radius: 9, y: -3)
        .environment(\.streamKeyboardViewportHeight, size.height)
        .environment(\.colorScheme, .light)
        .onChange(of: editing) { _ in release() }
        .onDisappear { release() }
        .accessibilityElement(children: .contain)
        .accessibilityLabel("远程键盘")
    }

    private func release() {
        store.releaseKeyboardModifiers(epoch: session.displayEpoch, hardware: true)
    }

    private var bar: some View {
        GeometryReader { geometry in
            let width = geometry.size.width
            let compact = width <= 380
            HStack(spacing: compact ? 0 : 4) {
                ForEach(StreamKeyboardPage.allCases, id: \.self) { target in
                    let active = page == target
                    Button {
                        guard !active else { return }
                        release()
                        page = target
                    } label: {
                        Text(target.rawValue)
                            .font(.system(size: compact ? 12 : width <= 510 ? 13 : 14,
                                          weight: active ? .semibold : .regular))
                            .foregroundStyle(active ? AuroraPalette.blue : AuroraPalette.muted)
                            .lineLimit(1).minimumScaleFactor(0.8)
                            .padding(.horizontal, compact ? 4 : width <= 510 ? 7 : min(24, width * 0.022))
                            .frame(height: barHeight)
                            .contentShape(Rectangle())
                            .overlay(alignment: .bottom) {
                                if active {
                                    Capsule().fill(AuroraPalette.blue).frame(width: 24, height: 3)
                                }
                            }
                    }
                    .accessibilityAddTraits(active ? .isSelected : [])
                    .layoutPriority(1)
                }
                Spacer(minLength: 0)
                #if os(iOS)
                if page == .ime, let epoch = inputEpoch {
                    PasteButton(payloadType: String.self) { strings in
                        guard page == .ime, !editing, let text = strings.first else { return }
                        for event in StreamIMEEvent.committed(text, marked: false) {
                            store.forwardSystemInput(event, epoch: epoch)
                        }
                    }
                    .labelStyle(.iconOnly).controlSize(.small).tint(AuroraPalette.blue)
                    .accessibilityLabel("粘贴本机文字")
                }
                #endif
                Button(action: close) {
                    HStack(spacing: 5) {
                        StreamIcon(.chevronDown, size: 17)
                        if width > 510 { Text("收起").font(.system(size: 13)) }
                    }
                    .foregroundStyle(AuroraPalette.muted)
                    .padding(.horizontal, compact ? 5 : 10)
                    .frame(minWidth: compact ? 34 : 42, minHeight: barHeight)
                    .contentShape(Rectangle())
                }
                .accessibilityLabel("收起键盘")
                .keyboardShortcut(.cancelAction)
            }
            .buttonStyle(.plain)
            .padding(.horizontal, compact ? 2 : 8)
        }
        .frame(height: barHeight)
        .background(AuroraPalette.white)
        .environment(\.colorScheme, .light)
    }
}
