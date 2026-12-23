// SPDX-License-Identifier: GPL-3.0-only
#if os(iOS)
import SwiftUI
import UIKit

// scenePhase alone is insufficient with multiple foreground iPad windows.
@MainActor
struct StreamClipboardFocus: UIViewRepresentable {
    let store: AuroraMobileStore
    let active: Bool
    let clipboardEpoch: UUID?
    let gamepadEpoch: UUID?
    let keyboardBlur: () -> Void

    func makeUIView(context: Context) -> StreamClipboardFocusView {
        let view = StreamClipboardFocusView()
        view.store = store
        view.isUserInteractionEnabled = false
        return view
    }

    func updateUIView(_ view: StreamClipboardFocusView, context: Context) {
        view.active = active
        view.clipboardEpoch = clipboardEpoch
        view.gamepadEpoch = gamepadEpoch
        view.keyboardBlur = keyboardBlur
        view.refresh()
    }

    static func dismantleUIView(_ view: StreamClipboardFocusView, coordinator: ()) {
        view.active = false
        view.keyboardBlur = nil
        view.refresh()
        view.store = nil
    }
}

@MainActor
final class StreamClipboardFocusView: UIView {
    weak var store: AuroraMobileStore?
    var active = false
    var clipboardEpoch: UUID?
    var gamepadEpoch: UUID?
    var keyboardBlur: (() -> Void)?

    var hasStreamFocus: Bool {
        active && window?.isKeyWindow == true && window?.windowScene?.activationState == .foregroundActive
            && UIApplication.shared.applicationState == .active
    }

    override func didMoveToWindow() {
        super.didMoveToWindow()
        let center = NotificationCenter.default
        center.removeObserver(self, name: UIWindow.didBecomeKeyNotification, object: nil)
        center.removeObserver(self, name: UIWindow.didResignKeyNotification, object: nil)
        center.removeObserver(self, name: UIScene.willDeactivateNotification, object: nil)
        center.removeObserver(self, name: UIScene.didActivateNotification, object: nil)
        if let window {
            center.addObserver(self, selector: #selector(activate(_:)), name: UIWindow.didBecomeKeyNotification, object: window)
            center.addObserver(self, selector: #selector(resign(_:)), name: UIWindow.didResignKeyNotification, object: window)
            center.addObserver(self, selector: #selector(resign(_:)), name: UIScene.willDeactivateNotification, object: window.windowScene)
            center.addObserver(self, selector: #selector(activate(_:)), name: UIScene.didActivateNotification, object: window.windowScene)
        }
        refresh()
    }

    func refresh() {
        store?.streamEngine.focusGamepad(self, epoch: hasStreamFocus ? gamepadEpoch : nil)
        store?.clipboardWindow(self, focused: hasStreamFocus)
    }
    @objc private func activate(_ note: Notification) { refresh() }
    @objc private func resign(_ note: Notification) {
        keyboardBlur?()
        store?.streamEngine.focusGamepad(self, epoch: nil)
        store?.clipboardWindow(self, focused: false)
    }
}
#endif
