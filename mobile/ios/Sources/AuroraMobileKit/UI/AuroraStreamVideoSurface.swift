// SPDX-License-Identifier: GPL-3.0-only
import AVFoundation
import AuroraCoreC
import SwiftUI
#if canImport(UIKit)
import UIKit
#endif

@MainActor
struct StreamVideoSurface: View {
    @ObservedObject var store: AuroraMobileStore
    let session: ActiveStreamSession
    let mode: TouchInputMode
    let enabled: Bool
    let systemInputActive: Bool
    let size: CGSize
    @State private var lastPoint: CGPoint?
    @State private var moved = false
    @GestureState private var tracking = false

    @Environment(\.displayScale) private var displayScale

    private func videoViewport(zoom: CGFloat, pan: CGSize) -> CGRect {
        let w = session.frameWidth
        let h = session.frameHeight
        let pixels = AuroraNativeBridge.shared.computeViewport(
            stageSize: CGSize(width: size.width * displayScale, height: size.height * displayScale),
            remoteWidth: max(1, w), remoteHeight: max(1, h), zoomScale: zoom,
            panOffset: CGSize(width: pan.width * displayScale,
                              height: pan.height * displayScale))
        return CGRect(x: pixels.minX / displayScale, y: pixels.minY / displayScale,
                      width: pixels.width / displayScale, height: pixels.height / displayScale)
    }

    var body: some View {
        let video = videoViewport(zoom: 1, pan: .zero).size
        let viewport = videoViewport(zoom: session.zoomScale, pan: session.panOffset)
        let scale = video.width > 0 ? viewport.width / video.width : 1
        ZStack {
            #if canImport(UIKit)
            UIKitVideoLayerBridge(engine: store.streamEngine, store: store,
                                 epoch: enabled ? session.displayEpoch : nil, mode: mode,
                                 systemInputActive: systemInputActive)
                .frame(width: video.width, height: video.height)
            #else
            AuroraPalette.clear
            #endif
            if !session.watchOnly && mode == .touchpad {
                StreamCursor()
                    .fill(AuroraPalette.white)
                    .overlay(StreamCursor().stroke(AuroraPalette.streamStageBg,
                                                   style: StrokeStyle(lineWidth: 1.3, lineJoin: .round)))
                    .frame(width: 13, height: 17)
                    .shadow(color: AuroraPalette.cursorShadow, radius: 2, y: 2)
                    .offset(x: (session.cursorX - 0.5) * video.width + 6.5,
                            y: (session.cursorY - 0.5) * video.height + 8.5)
                    .allowsHitTesting(false)
            }
        }
        .frame(width: video.width, height: video.height)
        .scaleEffect(scale)
        .offset(x: viewport.midX - size.width / 2, y: viewport.midY - size.height / 2)
        .frame(width: size.width, height: size.height)
        .contentShape(Rectangle())
        .simultaneousGesture(DragGesture(minimumDistance: 0, coordinateSpace: .named("streamStage"))
            .updating($tracking) { _, active, _ in active = true }
            .onChanged { value in
                guard enabled, mode == .touchpad else { return }
                if let previous = lastPoint {
                    let delta = CGSize(width: value.location.x - previous.x, height: value.location.y - previous.y)
                    store.handleTouchpadMove(delta: delta, dtMs: 16, stageWidth: video.width)
                }
                lastPoint = value.location
                if hypot(value.translation.width, value.translation.height) >= 5 { moved = true }
            }
            .onEnded { value in
                if enabled && mode == .touchpad && lastPoint != nil && !moved &&
                    hypot(value.translation.width, value.translation.height) < 5 {
                    store.handleTouchpadClick(right: false)
                }
                lastPoint = nil
                moved = false
            }, including: enabled && mode == .touchpad ? .all : .subviews)
        // A system gesture can cancel the drag without calling onEnded.
        .onChange(of: tracking) { if !$0 { lastPoint = nil; moved = false } }
        .onChange(of: enabled) { _ in lastPoint = nil; moved = false }
        .onChange(of: mode) { _ in lastPoint = nil; moved = false }
        .onChange(of: session.displayEpoch) { _ in lastPoint = nil; moved = false }
        .accessibilityLabel("远端桌面")
    }
}

private struct StreamCursor: Shape {
    func path(in rect: CGRect) -> Path {
        var path = Path()
        path.move(to: .zero)
        for point in [CGPoint(x: 12, y: 9), CGPoint(x: 7, y: 10), CGPoint(x: 10, y: 16),
                      CGPoint(x: 8, y: 17), CGPoint(x: 5, y: 11), CGPoint(x: 1, y: 15)] {
            path.addLine(to: point)
        }
        path.closeSubpath()
        return path
    }
}

@MainActor protocol StreamTouchSurface: AnyObject {
    func hasKeyboardFocus(epoch: UUID, hardware: Bool) -> Bool
    func cancelContacts()
}

// Bind a contact to its original input channel until up or cancellation.
struct StreamContacts<Key: Hashable> {
    enum Channel: Equatable { case mouse, finger(UInt32), pencil }
    private var active: [Key: Channel] = [:]
    var keys: [Key] { Array(active.keys) }
    subscript(key: Key) -> Channel? { active[key] }

    mutating func begin(_ key: Key, mode: TouchInputMode, pencil: Bool) -> Bool {
        guard active[key] == nil else { return false }
        switch mode {
        case .directTouch:
            guard active.isEmpty, !pencil else { return false }
            active[key] = .mouse
        case .nativeTouch:
            if pencil {
                guard !active.values.contains(.pencil) else { return false }
                active[key] = .pencil
            } else {
                guard let id = (UInt32(0)..<10).first(where: { !active.values.contains(.finger($0)) })
                    else { return false }
                active[key] = .finger(id)
            }
        default: return false
        }
        return true
    }

    mutating func end(_ key: Key) { active.removeValue(forKey: key) }
}

#if canImport(UIKit)
private struct UIKitVideoLayerBridge: UIViewRepresentable {
    let engine: AuroraAppleStreamEngine
    let store: AuroraMobileStore
    let epoch: UUID?
    let mode: TouchInputMode
    let systemInputActive: Bool

    func makeUIView(context: Context) -> AppleTouchPencilVideoView {
        let view = AppleTouchPencilVideoView()
        view.engine = engine
        view.store = store
        engine.touchSurface?.cancelContacts()
        engine.touchSurface = view
        view.isMultipleTouchEnabled = true
        view.layer.addSublayer(engine.displayLayer)
        return view
    }

    func updateUIView(_ view: AppleTouchPencilVideoView, context: Context) {
        if epoch != view.epoch || mode != view.mode { view.cancelContacts() }
        view.epoch = epoch
        view.mode = mode
        view.isUserInteractionEnabled = epoch != nil
        view.keyboardEpoch = systemInputActive ? nil : epoch.flatMap { store.canUseHardwareKeyboard($0) ? $0 : nil }
    }

    static func dismantleUIView(_ view: AppleTouchPencilVideoView, coordinator: ()) {
        view.endKeyboardFocus()
        view.cancelContacts()
        if view.engine?.displayLayer.superlayer === view.layer { view.engine?.displayLayer.removeFromSuperlayer() }
    }
}

private final class AppleTouchPencilVideoView: UIView, StreamTouchSurface {
    weak var engine: AuroraAppleStreamEngine?
    var epoch: UUID?
    var mode: TouchInputMode = .touchpad
    private var contacts = StreamContacts<UITouch>()
    weak var store: AuroraMobileStore?
    var keyboardEpoch: UUID? {
        didSet {
            guard keyboardEpoch != oldValue else { return }
            // Never publish session changes from updateUIView.
            DispatchQueue.main.async { [weak self] in self?.refreshKeyboardFocus() }
        }
    }
    private var focusedEpoch: UUID?
    private var forwarded: [Int: Int] = [:]

    private var eligible: Bool {
        guard let keyboardEpoch, keyboardEpoch == epoch, engine?.touchSurface === self,
              isUserInteractionEnabled, window?.isKeyWindow == true,
              window?.windowScene?.activationState == .foregroundActive,
              UIApplication.shared.applicationState == .active else { return false }
        return store?.canUseHardwareKeyboard(keyboardEpoch) == true
    }

    func hasKeyboardFocus(epoch: UUID, hardware: Bool) -> Bool {
        guard keyboardEpoch == epoch, eligible, let window, !hasLocalInput(window) else { return false }
        return !hardware || (isFirstResponder && focusedEpoch == epoch)
    }

    override var canBecomeFirstResponder: Bool { eligible }

    private func hasLocalInput(_ view: UIView) -> Bool {
        if view.isFirstResponder && view is UITextInput { return true }
        return view.subviews.contains(where: hasLocalInput)
    }

    private func refreshKeyboardFocus() {
        if focusedEpoch != keyboardEpoch || !eligible { endKeyboardFocus() }
        guard eligible, let window, !hasLocalInput(window) else { return }
        if let keyboardEpoch, isFirstResponder || becomeFirstResponder() {
            focusedEpoch = keyboardEpoch
            store?.resumeKeyboardFocus(epoch: keyboardEpoch)
        }
    }

    private func releaseForwarded() {
        let previous = focusedEpoch
        focusedEpoch = nil
        forwarded.removeAll()
        if let previous { store?.releaseKeyboardModifiers(epoch: previous, hardware: true) }
    }

    func endKeyboardFocus() {
        releaseForwarded()
        if isFirstResponder { resignFirstResponder() }
    }

    override func resignFirstResponder() -> Bool {
        let resigned = super.resignFirstResponder()
        if resigned { releaseForwarded() }
        return resigned
    }

    // UIKit handles reserved shortcuts first. Never install global commands
    // or forward a lone modifier (e.g. Command held for the local switcher).
    override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        guard eligible, isFirstResponder, let focusedEpoch, focusedEpoch == keyboardEpoch, let store else {
            super.pressesBegan(presses, with: event)
            return
        }
        var local = presses
        for press in presses {
            guard let key = press.key else { continue }
            let usage = Int(key.keyCode.rawValue)
            let flags = key.modifierFlags
            var mask = 0
            if flags.contains(.shift) { mask |= 1 }
            if flags.contains(.control) { mask |= 2 }
            if flags.contains(.alternate) { mask |= 4 }
            if flags.contains(.command) { mask |= 8 } // Cmd on Mac, Win on Windows
            if usage == 41 && store.activeSession?.extendedKeyboardVisible == true { continue }
            let vk = Int(aurora_ios_desktop_vk(Int32(clamping: usage), Int32(mask)))
            guard vk != 0 else { continue }
            local.remove(press)
            guard forwarded[usage] == nil else { continue }
            if !forwarded.values.contains(vk) {
                store.hardwareKey(vk: vk, mods: mask, down: true, epoch: focusedEpoch)
            }
            forwarded[usage] = vk
        }
        if !local.isEmpty { super.pressesBegan(local, with: event) }
    }

    private func finishPresses(_ presses: Set<UIPress>) -> Set<UIPress> {
        var local = presses
        for press in presses {
            guard let key = press.key, let vk = forwarded.removeValue(forKey: Int(key.keyCode.rawValue)) else { continue }
            local.remove(press)
            if let focusedEpoch, !forwarded.values.contains(vk) {
                store?.hardwareKey(vk: vk, mods: 0, down: false, epoch: focusedEpoch)
            }
        }
        return local
    }

    override func pressesEnded(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        let local = finishPresses(presses)
        if !local.isEmpty { super.pressesEnded(local, with: event) }
    }

    override func pressesCancelled(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        let local = finishPresses(presses)
        if !local.isEmpty { super.pressesCancelled(local, with: event) }
    }

    override func didMoveToWindow() {
        super.didMoveToWindow()
        cancelContacts()
        let center = NotificationCenter.default
        center.removeObserver(self, name: UIWindow.didBecomeKeyNotification, object: nil)
        center.removeObserver(self, name: UIScene.didActivateNotification, object: nil)
        center.removeObserver(self, name: UIWindow.didResignKeyNotification, object: nil)
        center.removeObserver(self, name: UIScene.willDeactivateNotification, object: nil)
        if let window {
            center.addObserver(self, selector: #selector(gainedFocus(_:)), name: UIWindow.didBecomeKeyNotification, object: window)
            center.addObserver(self, selector: #selector(gainedFocus(_:)), name: UIScene.didActivateNotification, object: window.windowScene)
            center.addObserver(self, selector: #selector(lostFocus(_:)), name: UIWindow.didResignKeyNotification, object: window)
            center.addObserver(self, selector: #selector(lostFocus(_:)), name: UIScene.willDeactivateNotification, object: window.windowScene)
        }
        DispatchQueue.main.async { [weak self] in self?.refreshKeyboardFocus() }
    }

    @objc private func gainedFocus(_ notification: Notification) { refreshKeyboardFocus() }

    @objc private func lostFocus(_ notification: Notification) {
        endKeyboardFocus()
        cancelContacts()
    }

    // AURORA_TOUCH_* values passed unchanged through aurora_ml_send_touch.
    private enum Phase: UInt8 { case down = 1, up = 2, move = 3, cancel = 4 }

    override func layoutSubviews() {
        super.layoutSubviews()
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        engine?.displayLayer.frame = bounds
        CATransaction.commit()
    }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
        guard let epoch, engine?.connected(to: epoch) == true, engine?.touchSurface === self,
              window?.isKeyWindow == true, window?.windowScene?.activationState == .foregroundActive else { return }
        for touch in touches where touch.type == .direct || touch.type == .pencil {
            guard contacts.begin(touch, mode: mode, pencil: touch.type == .pencil) else { continue }
            forward(touch, .down)
        }
    }

    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) {
        for touch in touches { forward(touch, .move) }
    }

    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) {
        for touch in touches { forward(touch, .up) }
    }

    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) {
        for touch in touches { forward(touch, .cancel) }
    }

    func cancelContacts() {
        for touch in contacts.keys { forward(touch, .cancel) }
    }

    private func forward(_ touch: UITouch, _ phase: Phase) {
        guard let channel = contacts[touch] else { return }
        if phase == .up || phase == .cancel { contacts.end(touch) }
        guard let epoch, engine?.connected(to: epoch) == true else { return }
        // UIKit has already converted the contact to the fitted view's local coordinates.
        let (x, y) = AuroraNativeBridge.shared.mapPointer(viewport: bounds, point: touch.location(in: self))
        switch channel {
        case .mouse:
            if phase != .cancel { engine?.sendAbsoluteMouse(x: x, y: y) }
            if phase != .move { engine?.sendMouseButton(button: 1, pressed: phase == .down) }
        case .pencil:
            let pressure = touch.maximumPossibleForce > 0 ? Float(min(1, max(0, touch.force / touch.maximumPossibleForce))) : 0.5
            engine?.sendApplePencil(eventType: phase.rawValue, normX: x, normY: y, pressure: pressure,
                                    altitudeRadians: Float(touch.altitudeAngle))
        case .finger(let id):
            engine?.sendNativeTouch(eventType: phase.rawValue, pointerId: id, normX: x, normY: y)
        }
    }
}
#endif
