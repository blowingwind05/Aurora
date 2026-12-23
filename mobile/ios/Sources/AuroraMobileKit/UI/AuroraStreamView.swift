// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI
#if os(iOS)
import UIKit
#endif

@MainActor
struct AuroraStreamView: View {
    @ObservedObject var store: AuroraMobileStore
    let session: ActiveStreamSession

    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.scenePhase) private var phase
    #if os(iOS)
    // UIKit's idle timer belongs to the whole app, including other iPad windows.
    private var shouldKeepAwake: Bool { phase == .active && session.playbackActive }
    @State private var screenOwner = UUID()
    private static var activeStreams = Set<UUID>()
    private static var previousIdleSetting = false

    private func keepScreenAwake(_ active: Bool) {
        if active {
            guard Self.activeStreams.insert(screenOwner).inserted,
                  Self.activeStreams.count == 1 else { return }
            Self.previousIdleSetting = UIApplication.shared.isIdleTimerDisabled
            UIApplication.shared.isIdleTimerDisabled = true
        } else if Self.activeStreams.remove(screenOwner) != nil && Self.activeStreams.isEmpty {
            UIApplication.shared.isIdleTimerDisabled = Self.previousIdleSetting
        }
    }
    #endif
    @State private var drawerOpen = false
    @State private var keyboardPage = StreamKeyboardPage.ime
    @State private var keyboardEditing = false
    @State private var usePreset = false
    @State private var keyboardHeight: CGFloat = 0
    @AccessibilityFocusState private var orbFocused: Bool

    private var keyboardVisible: Bool { !session.watchOnly && session.extendedKeyboardVisible }
    private var localTyping: Bool { keyboardVisible && (keyboardPage == .ime || keyboardEditing) }

    private var inputEpoch: UUID? {
        guard keyboardVisible, controllable, session.playbackActive, !session.switchingDisplay,
              let epoch = session.displayEpoch, store.canUseHardwareKeyboard(epoch) else { return nil }
        return epoch
    }

    var body: some View {
        GeometryReader { proxy in
            let portrait = proxy.size.height > proxy.size.width
            let size = portrait ? CGSize(width: proxy.size.height, height: proxy.size.width) : proxy.size
            // All gestures use this landscape space, including when the OS stays in portrait.
            stage(size: size, profile: store.profile(for: session.device))
                .frame(width: size.width, height: size.height)
                .coordinateSpace(name: "streamStage")
                .allowsHitTesting(session.connectionPhase == nil)
                .accessibilityHidden(session.connectionPhase != nil)
                .overlay {
                    if let step = session.connectionPhase {
                        StreamConnectionStatus(name: session.device.name, step: step, cancel: store.cancelStreamStartup)
                    }
                }
                .rotationEffect(.degrees(portrait ? 90 : 0))
                .position(x: proxy.size.width / 2, y: proxy.size.height / 2)
        }
        .background((session.connectionPhase == nil ? AuroraPalette.streamStageBg : AuroraPalette.connectionBackground)
            .ignoresSafeArea())
        #if os(iOS)
        .onAppear { keepScreenAwake(shouldKeepAwake) }
        .onChange(of: shouldKeepAwake) { keepScreenAwake($0) }
        .onDisappear { keepScreenAwake(false) }
        .background(StreamClipboardFocus(store: store, active: phase == .active && !localTyping,
                                         clipboardEpoch: session.playbackActive && !session.watchOnly &&
                                            !session.editingVkLayout && session.pendingResolution == nil
                                            ? session.displayEpoch : nil,
                                         gamepadEpoch: controllable ? session.displayEpoch : nil,
                                         keyboardBlur: dismissKeyboard))
        .onReceive(NotificationCenter.default.publisher(for: UIPasteboard.changedNotification)) { _ in
            store.clipboardChanged()
        }
        #endif
        .ignoresSafeArea(.keyboard)
        .onChange(of: phase) { if $0 != .active { dismissKeyboard() } }
        .onChange(of: inputEpoch) { epoch in
            if epoch == nil { releaseModifiers() }
        }
        .onChange(of: session.displayEpoch) { _ in dismissKeyboard() }
        .onChange(of: session.device.platform) { _ in dismissKeyboard() }
        .onDisappear { releaseModifiers() }
        .task(id: phase == .active ? session.displayEpoch : nil) {
            guard phase == .active, let epoch = session.displayEpoch else { return }
            await store.pollReceiveStats(epoch: epoch)
        }
        .task(id: phase == .active ? session.displayEpoch : nil) {
            guard phase == .active, let epoch = session.displayEpoch else { return }
            await store.pollMediaPath(epoch: epoch)
        }
        #if os(iOS)
        .statusBarHidden()
        #endif
    }

    private var controllable: Bool {
        interactive && !session.editingVkLayout && session.pendingResolution == nil
    }

    private var interactive: Bool {
        session.connectionPhase == nil && store.activeSheet == nil && !drawerOpen && phase == .active &&
            !session.watchOnly && !store.unlockBusy
    }

    private func stage(size: CGSize, profile: HostStreamProfile) -> some View {
        let mode = session.effectiveInputMode(profile.inputMode)
        let playing = !session.watchOnly && session.virtualControls != .off
        let animation: Animation? = reduceMotion ? nil : .timingCurve(0.22, 1, 0.36, 1, duration: 0.22)
        return ZStack(alignment: .trailing) {
            ZStack {
                StreamVideoSurface(store: store, session: session, mode: mode,
                                   enabled: controllable && !keyboardEditing && session.playbackActive && session.displayEpoch != nil,
                                   systemInputActive: localTyping,
                                   size: size)
                if playing && !keyboardVisible && controllable, let epoch = session.displayEpoch {
                    StreamGameControls(store: store, profile: profile, size: size, usePreset: usePreset, epoch: epoch,
                                       gamepad: session.virtualControls == .gamepad)
                        .id(epoch.uuidString + mode.rawValue)
                }
                if keyboardVisible {
                    StreamKeyboard(store: store, session: session, size: size,
                                   inputEpoch: inputEpoch, page: $keyboardPage, editing: $keyboardEditing,
                                   close: dismissKeyboard)
                        .id(session.device.platform)
                        .background(GeometryReader { geometry in
                            AuroraPalette.clear.preference(key: KeyboardHeight.self, value: geometry.size.height)
                        })
                        .disabled(!interactive)
                        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .bottom)
                }
                if !session.watchOnly && !keyboardVisible {
                    VStack(spacing: 6) {
                        if store.streamLockState?.locked == true && store.canUnlockStream &&
                            !store.autoUnlockEnabled(for: session.device) {
                            Button(store.unlockBusy ? "正在解锁…" : "一键解锁") {
                                releaseModifiers()
                                store.unlockStreamNow()
                            }
                                .font(.system(size: 14, weight: .semibold))
                                .foregroundStyle(AuroraPalette.ink)
                                .padding(.horizontal, 22).frame(minHeight: 44)
                                .background(AuroraPalette.white, in: Capsule())
                                .buttonStyle(.plain)
                                .disabled(store.unlockBusy)
                        } else if store.unlockBusy {
                            Text("正在解锁…").font(.system(size: 13, weight: .medium))
                                .foregroundStyle(AuroraPalette.white).padding(8)
                                .background(AuroraPalette.streamHudBg, in: Capsule())
                        }
                        if let status = store.unlockStatus {
                            Text(status).font(.system(size: 13)).foregroundStyle(AuroraPalette.white)
                                .padding(8).background(AuroraPalette.streamHudBg, in: Capsule())
                                .allowsHitTesting(false)
                        }
                    }
                    .padding(.bottom, keyboardVisible ? max(143, keyboardHeight) + 20 : 24)
                    .frame(maxHeight: .infinity, alignment: .bottom)
                }
                StreamOrb(size: size, playing: playing, keyboardHeight: keyboardVisible ? max(143, keyboardHeight) : 0,
                          obstructed: drawerOpen || keyboardEditing) {
                    releaseModifiers()
                    withAnimation(animation) { drawerOpen = true }
                }
                .accessibilityFocused($orbFocused)
            }
            .onPreferenceChange(KeyboardHeight.self) { keyboardHeight = $0 }
            .allowsHitTesting(!drawerOpen)
            .accessibilityHidden(drawerOpen)

            if drawerOpen {
                AuroraPalette.drawerScrim.ignoresSafeArea()
                    .onTapGesture { dismissDrawer() }.accessibilityHidden(true)
                    .transition(.opacity)
                StreamDrawer(store: store, session: session, size: size, usePreset: $usePreset,
                             toggleKeyboard: toggleKeyboard, close: dismissDrawer)
                    .transition(reduceMotion ? .identity : .move(edge: .trailing))
            }
        }
    }

    private func dismissDrawer() {
        withAnimation(reduceMotion ? nil : .easeOut(duration: 0.2)) { drawerOpen = false }
        orbFocused = true
    }

    private func releaseModifiers() {
        store.releaseKeyboardModifiers(epoch: session.displayEpoch, hardware: true)
    }

    private func dismissKeyboard() {
        releaseModifiers()
        keyboardEditing = false
        guard store.activeSession?.displayEpoch == session.displayEpoch,
              store.activeSession?.extendedKeyboardVisible == true else { return }
        store.toggleExtendedKeyboard()
    }

    private func toggleKeyboard() {
        guard !session.watchOnly else { return }
        releaseModifiers()
        keyboardEditing = false
        keyboardPage = .ime
        store.toggleExtendedKeyboard()
        if drawerOpen { dismissDrawer() }
    }
}

private struct StreamConnectionStatus: View {
    let name: String
    let step: StreamConnectionPhase
    let cancel: () -> Void
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @State private var spinning = false

    var body: some View {
        VStack(spacing: 12) {
            Circle().trim(from: 0, to: 0.72)
                .stroke(AuroraPalette.connectionSpinner, style: StrokeStyle(lineWidth: 2.2, lineCap: .round))
                .frame(width: 28, height: 28)
                .rotationEffect(.degrees(spinning && !reduceMotion ? 360 : 0))
                .animation(reduceMotion ? nil : .linear(duration: 0.85).repeatForever(autoreverses: false),
                           value: spinning)
                .onAppear { spinning = true }
                .accessibilityHidden(true)
            Text("正在连接「\(name)」")
                .font(.system(size: 14, weight: .semibold))
                .foregroundStyle(AuroraPalette.connectionTitle)
                .lineLimit(1).truncationMode(.middle)
            Text(step.rawValue)
                .font(.system(size: 12))
                .foregroundStyle(AuroraPalette.connectionDetail)
                .accessibilityIdentifier("stream.connection.phase")
            Button(action: cancel) {
                Text("取消连接").font(.system(size: 12))
                    .foregroundStyle(AuroraPalette.connectionCancelText)
                    .padding(.horizontal, 16).padding(.vertical, 7)
                    .background(AuroraPalette.connectionCancelFill, in: RoundedRectangle(cornerRadius: 8))
                    .frame(minHeight: 44)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("stream.connection.cancel")
        }
        .padding(24)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(AuroraPalette.connectionBackground)
    }
}

private struct KeyboardHeight: PreferenceKey {
    static let defaultValue: CGFloat = 0
    static func reduce(value: inout CGFloat, nextValue: () -> CGFloat) { value = nextValue() }
}

private struct StreamOrb: View {
    enum Dock { case left, right, bottom }
    let size: CGSize
    let playing: Bool
    let keyboardHeight: CGFloat
    let obstructed: Bool
    let open: () -> Void

    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @State private var dock: Dock?
    @State private var fraction: CGFloat = 0
    @State private var stowed = false
    @State private var origin: CGPoint?
    @State private var drag: CGPoint?
    @State private var idleCycle = 0
    @GestureState private var touching = false

    private var allowsBottom: Bool { !playing && keyboardHeight == 0 }
    private var edge: Dock { dock == .bottom && !allowsBottom ? .right : dock ?? .right }

    private var parked: CGPoint {
        let minY: CGFloat = playing ? 112 : 34
        let reserved = max(playing ? 158 : 12, keyboardHeight + 12)
        let maxY = max(22, size.height - 22 - reserved)
        let inset: CGFloat = dock == nil && !stowed ? 34 : 22
        let y = min(maxY, max(minY, dock == .bottom ? minY : fraction * size.height))
        switch edge {
        case .left: return CGPoint(x: inset, y: y)
        case .right: return CGPoint(x: size.width - inset, y: y)
        case .bottom: return CGPoint(x: max(34, min(size.width - 34, size.width * fraction)), y: size.height - 22)
        }
    }

    var body: some View {
        let compact = stowed && drag == nil
        let bottom = edge == .bottom
        let position = drag ?? parked
        ZStack {
            RoundedRectangle(cornerRadius: compact ? 11 : 13)
                .fill(AuroraPalette.floatingSurface)
                .overlay(RoundedRectangle(cornerRadius: compact ? 11 : 13).stroke(AuroraPalette.line))
                .shadow(color: AuroraPalette.controlShadow, radius: 7, y: 4)
                .overlay {
                    if compact {
                        Capsule().fill(AuroraPalette.muted)
                            .frame(width: bottom ? 15 : 3, height: bottom ? 3 : 15)
                    } else {
                        StreamIcon(.sliders, size: 18).foregroundColor(AuroraPalette.ink)
                    }
                }
                .frame(width: compact && !bottom ? 20 : 44, height: compact && bottom ? 20 : 44)
                .offset(x: compact && !bottom ? (edge == .left ? -12 : 12) : 0, y: compact && bottom ? 12 : 0)
        }
        .frame(width: 44, height: 44).contentShape(Rectangle())
        .gesture(DragGesture(minimumDistance: 0, coordinateSpace: .named("streamStage"))
            .updating($touching) { _, state, _ in state = true }
            .onChanged { value in
                if origin == nil { origin = parked }
                let d = value.translation
                guard let start = origin, drag != nil || hypot(d.width, d.height) > 6 else { return }
                drag = CGPoint(x: min(size.width - 22, max(22, start.x + d.width)),
                               y: min(size.height - 22, max(22, start.y + d.height)))
            }
            .onEnded { _ in
                origin = nil
                guard let point = drag else { open(); return }
                let right = size.width - point.x
                let bottom = allowsBottom && size.height - point.y < min(point.x, right)
                withAnimation(reduceMotion ? nil : .easeOut(duration: 0.18)) {
                    dock = bottom ? .bottom : (point.x < right ? .left : .right)
                    fraction = bottom ? point.x / max(1, size.width) : point.y / max(1, size.height)
                    drag = nil
                    stowed = false
                }
            })
        .accessibilityElement(children: .ignore)
        .accessibilityLabel("打开控制中心")
        .accessibilityAddTraits(.isButton)
        .accessibilityAction { open() }
        .position(position)
        .opacity(obstructed ? 0 : 1)
        .onChange(of: touching) { down in
            if !down { origin = nil; drag = nil }
            idleCycle += 1
        }
        .onChange(of: obstructed) { _ in stowed = false; idleCycle += 1 }
        .task(id: idleCycle) {
            guard !obstructed, !touching else { return }
            do { try await Task.sleep(nanoseconds: 2_200_000_000) } catch { return }
            withAnimation(reduceMotion ? nil : .easeOut(duration: 0.14)) { stowed = true }
        }
    }
}
