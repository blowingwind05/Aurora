// SPDX-License-Identifier: GPL-3.0-only
import AVFoundation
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
    let size: CGSize
    @State private var lastPoint: CGPoint?
    @State private var moved = false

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
            UIKitVideoLayerBridge(engine: store.streamEngine, epoch: enabled ? session.displayEpoch : nil, mode: mode)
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
            .onChanged { value in
                guard enabled, mode == .touchpad else { return }
                if let previous = lastPoint {
                    let delta = CGSize(width: value.location.x - previous.x, height: value.location.y - previous.y)
                    store.handleTouchpadMove(delta: delta, dtMs: 16, stageWidth: video.width)
                }
                lastPoint = value.location
                if hypot(value.translation.width, value.translation.height) >= 5 { moved = true }
            }
            .onEnded { _ in
                if enabled && mode == .touchpad && lastPoint != nil && !moved {
                    store.handleTouchpadClick(right: false)
                }
                lastPoint = nil
                moved = false
            }, including: enabled && mode == .touchpad ? .all : .subviews)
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
    let epoch: UUID?
    let mode: TouchInputMode

    func makeUIView(context: Context) -> AppleTouchPencilVideoView {
        let view = AppleTouchPencilVideoView()
        view.engine = engine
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
    }

    static func dismantleUIView(_ view: AppleTouchPencilVideoView, coordinator: ()) {
        view.cancelContacts()
        if view.engine?.displayLayer.superlayer === view.layer { view.engine?.displayLayer.removeFromSuperlayer() }
    }
}

private final class AppleTouchPencilVideoView: UIView, StreamTouchSurface {
    weak var engine: AuroraAppleStreamEngine?
    var epoch: UUID?
    var mode: TouchInputMode = .touchpad
    private var contacts = StreamContacts<UITouch>()

    override func didMoveToWindow() {
        super.didMoveToWindow()
        cancelContacts()
        let center = NotificationCenter.default
        center.removeObserver(self, name: UIWindow.didResignKeyNotification, object: nil)
        center.removeObserver(self, name: UIScene.willDeactivateNotification, object: nil)
        if let window {
            center.addObserver(self, selector: #selector(lostFocus(_:)), name: UIWindow.didResignKeyNotification, object: window)
            center.addObserver(self, selector: #selector(lostFocus(_:)), name: UIScene.willDeactivateNotification, object: window.windowScene)
        }
    }

    @objc private func lostFocus(_ notification: Notification) { cancelContacts() }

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
