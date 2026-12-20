// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI

private struct DialogScrollTop: PreferenceKey {
    static let defaultValue: CGFloat = 0
    static func reduce(value: inout CGFloat, nextValue: () -> CGFloat) { value = nextValue() }
}

struct CenteredDialog<BodyContent: View>: View {
    let title: String
    var back: (() -> Void)? = nil
    var allowContentDrag = true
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

                VStack(spacing: 0) {
                    header
                        .layoutPriority(1)
                        .simultaneousGesture(dragGesture(header: true))
                    ViewThatFits(in: .vertical) {
                        rows.fixedSize(horizontal: false, vertical: true)
                            .simultaneousGesture(dragGesture(header: true), including: allowContentDrag ? .all : .subviews)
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
                        .simultaneousGesture(dragGesture(header: false), including: allowContentDrag ? .all : .subviews)
                    }
                    .id(title)
                }
                .frame(maxWidth: 360, maxHeight: min(proxy.size.height * 0.8, 645))
                .foregroundStyle(AuroraPalette.ink)
                .homeCard(radius: 13)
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
            closeFocused = true
            readingTitle = true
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
                .font(.system(size: 16.5, weight: .semibold))
                .multilineTextAlignment(back == nil ? .leading : .center)
                .lineLimit(2)
                .padding(.leading, back == nil ? 12 : 0)
                .frame(maxWidth: .infinity, alignment: back == nil ? .leading : .center)
                .accessibilityAddTraits(.isHeader)
                .accessibilityFocused($readingTitle)
            Button(action: dismiss) {
                HomeIcon.close.image(20).frame(width: 44, height: 44).contentShape(Rectangle())
            }
            .accessibilityLabel("关闭菜单")
            .keyboardShortcut(.cancelAction)
            .focused($closeFocused)
        }
        .buttonStyle(.plain)
        .padding(.horizontal, 5)
        .padding(.top, 6)
        .frame(minHeight: 53)
        .overlay(alignment: .top) {
            Capsule().fill(AuroraPalette.sheetHandle).frame(width: 29, height: 3).padding(.top, 6)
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
