// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI

private struct DialogScrollTop: PreferenceKey {
    static let defaultValue: CGFloat = 0
    static func reduce(value: inout CGFloat, nextValue: () -> CGFloat) { value = nextValue() }
}

private struct PasswordContentHeight: PreferenceKey {
    static let defaultValue: CGFloat = 0
    static func reduce(value: inout CGFloat, nextValue: () -> CGFloat) { value = nextValue() }
}

struct CenteredDialog<BodyContent: View>: View {
    let title: String
    var back: (() -> Void)? = nil
    var passwordLayout = false
    var focusClose = true
    @State private var passwordHeight: CGFloat = 0
    let dismiss: () -> Void
    @ViewBuilder let content: () -> BodyContent

    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @AccessibilityFocusState private var readingTitle: Bool
    @FocusState private var closeFocused: Bool
    @Namespace private var viewport
    @State private var scrollTop: CGFloat = 0
    @State private var closing = false
    @GestureState private var drag: Drag? = nil

    private struct Drag {
        let began: Date
        let accepted: Bool
        var distance: CGFloat
    }

    var body: some View {
        GeometryReader { proxy in
            ZStack {
                AuroraPalette.sheetBackdrop.ignoresSafeArea()
                    .onTapGesture(perform: dismiss)
                    .accessibilityHidden(true)

                Group {
                    if passwordLayout {
                        passwordDialog(availableHeight: proxy.size.height)
                    } else {
                        standardDialog
                            .frame(maxWidth: 360, maxHeight: min(proxy.size.height * 0.8, 645))
                    }
                }
                .foregroundStyle(AuroraPalette.ink)
                .homeCard(radius: passwordLayout ? 16 : 13)
                .shadow(color: AuroraPalette.dialogShadow, radius: 18, y: 12)
                .padding(.horizontal, 16)
                .offset(y: closing ? proxy.size.height : (drag?.distance ?? 0))
                .animation(reduceMotion || drag != nil ? nil : .easeOut(duration: 0.18), value: drag == nil)
                .accessibilityElement(children: .contain)
                .accessibilityAddTraits(.isModal)
                .accessibilityAction(.escape, dismiss)
            }
            .frame(width: proxy.size.width, height: proxy.size.height)
            .allowsHitTesting(!closing)
        }
        .task(id: closing) {
            guard closing else { return }
            do { try await Task.sleep(for: .milliseconds(180)) } catch { return }
            dismiss()
        }
        .task(id: title) {
            scrollTop = 0
            closeFocused = focusClose
            readingTitle = true
        }
    }

    // Keep one editor mounted while the keyboard resizes the viewport.
    // Switching ViewThatFits branches would clear the password on disappearance.
    private func passwordDialog(availableHeight: CGFloat) -> some View {
        let limit = max(0, availableHeight - 16)
        return ScrollView {
            VStack(spacing: 0) {
                header
                content()
                    .padding(.horizontal, 20)
                    .padding(.bottom, 20)
            }
            .background {
                GeometryReader { proxy in
                    AuroraPalette.clear.preference(key: PasswordContentHeight.self, value: proxy.size.height)
                }
            }
        }
        .scrollDismissesKeyboard(.interactively)
        .onPreferenceChange(PasswordContentHeight.self) { passwordHeight = $0 }
        .frame(maxWidth: 360)
        .frame(height: passwordHeight > 0 ? min(passwordHeight, limit) : limit)
    }

    private var standardDialog: some View {
        VStack(spacing: 0) {
            header
                .layoutPriority(1)
                .simultaneousGesture(dragGesture(header: true))
            ViewThatFits(in: .vertical) {
                rows.fixedSize(horizontal: false, vertical: true)
                    .simultaneousGesture(dragGesture(header: true))
                ScrollView {
                    rows.background {
                        GeometryReader { content in
                            AuroraPalette.clear.preference(key: DialogScrollTop.self,
                                value: content.frame(in: .named(viewport)).minY)
                        }
                    }
                }
                .coordinateSpace(name: viewport)
                .onPreferenceChange(DialogScrollTop.self) { scrollTop = $0 }
                .simultaneousGesture(dragGesture(header: false))
            }
            .id(title)
        }
    }

    private var rows: some View {
        VStack(alignment: .leading, spacing: 0) { content() }
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, 9).padding(.bottom, 11)
            .contentShape(Rectangle())
    }

    private var header: some View {
        HStack(spacing: 0) {
            if let back {
                Button(action: back) {
                    HomeIcon.next.image(20).rotationEffect(.degrees(180))
                        .frame(width: 44, height: 44).contentShape(Rectangle())
                }
                .accessibilityLabel("返回设备工具")
            }
            Text(title)
                .font(.system(size: passwordLayout ? 18 : 16.5, weight: .semibold))
                .multilineTextAlignment(back == nil ? .leading : .center)
                .lineLimit(2)
                .padding(.leading, passwordLayout ? 20 : (back == nil ? 12 : 0))
                .frame(maxWidth: .infinity, alignment: back == nil ? .leading : .center)
                .accessibilityAddTraits(.isHeader)
                .accessibilityFocused($readingTitle)
            Button(action: dismiss) {
                HomeIcon.close.image(passwordLayout ? 24 : 20).frame(width: 44, height: 44).contentShape(Rectangle())
            }
            .accessibilityLabel("关闭菜单")
            .keyboardShortcut(.cancelAction)
            .focused($closeFocused)
        }
        .buttonStyle(.plain)
        .padding(.leading, passwordLayout ? 0 : 5)
        .padding(.trailing, 5)
        .padding(.top, 6)
        .frame(minHeight: 53)
        .overlay(alignment: .top) {
            if !passwordLayout {
                Capsule().fill(AuroraPalette.sheetHandle).frame(width: 29, height: 3).padding(.top, 6)
            }
        }
        .contentShape(Rectangle())
    }

    private func dragGesture(header: Bool) -> some Gesture {
        DragGesture(minimumDistance: 8, coordinateSpace: .global)
            .updating($drag) { value, state, _ in
                let dy = value.translation.height
                // Lock direction and scroll ownership for the entire gesture.
                if state == nil {
                    state = Drag(began: value.time,
                                 accepted: (header || scrollTop >= -1) && dy > abs(value.translation.width),
                                 distance: 0)
                }
                if state?.accepted == true { state?.distance = max(0, dy) }
            }
            .onEnded { value in
                guard let drag, drag.accepted else { return }
                let distance = value.translation.height
                let elapsed = max(0.001, value.time.timeIntervalSince(drag.began))
                guard distance >= 84 || (distance >= 36 && Double(distance - 8) / elapsed >= 550) else { return }
                if reduceMotion { dismiss() }
                else { withAnimation(.easeOut(duration: 0.18)) { closing = true } }
            }
    }
}
