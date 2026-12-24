// SPDX-License-Identifier: GPL-3.0-only
import Foundation

enum StreamIMEEvent: Equatable {
    case text(String)
    case key(Int)

    // UIKit may commit a phrase, a pasted paragraph or a single key. Keep
    // UTF-8 runs intact and use the existing desktop key path for controls.
    static func committed(_ value: String, marked: Bool) -> [Self] {
        guard !marked, !value.isEmpty else { return [] }
        if value == " " { return [.key(32)] }
        var events: [Self] = []
        var run = ""
        for character in value {
            let vk: Int
            switch character {
            case "\r", "\n", "\r\n": vk = 13
            case "\t": vk = 9
            case "\u{8}", "\u{7f}": vk = 8
            case "\0": continue
            default:
                run.append(character)
                continue
            }
            if !run.isEmpty { events.append(.text(run)); run = "" }
            events.append(.key(vk))
        }
        if !run.isEmpty { events.append(.text(run)) }
        return events
    }
}

#if os(iOS)
import SwiftUI
import UIKit

// The system owns the position of the accessory, including during candidate
// changes, rotation and interactive dismissal. Never inset the video stage.
@MainActor
struct StreamSystemInput<Bar: View>: UIViewRepresentable {
    let bar: Bar
    let height: CGFloat
    let send: (StreamIMEEvent) -> Void
    let blur: () -> Void

    func makeCoordinator() -> UIHostingController<Bar> { UIHostingController(rootView: bar) }

    func makeUIView(context: Context) -> StreamIMETextView {
        let input = StreamIMETextView(frame: .zero, textContainer: nil)
        input.delegate = input
        input.backgroundColor = AuroraPalette.uiClear
        input.textColor = AuroraPalette.uiClear
        input.tintColor = AuroraPalette.uiClear
        input.isAccessibilityElement = false
        input.isScrollEnabled = false
        input.autocorrectionType = .no
        input.autocapitalizationType = .none
        input.spellCheckingType = .no
        input.smartQuotesType = .no
        input.smartDashesType = .no
        input.smartInsertDeleteType = .no
        input.inputAssistantItem.leadingBarButtonGroups = []
        input.inputAssistantItem.trailingBarButtonGroups = []
        let accessory = UIInputView(frame: CGRect(x: 0, y: 0, width: 320, height: height), inputViewStyle: .keyboard)
        accessory.autoresizingMask = [.flexibleWidth]
        let host = context.coordinator
        host.view.backgroundColor = AuroraPalette.uiClear
        host.view.frame = accessory.bounds
        host.view.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        accessory.addSubview(host.view)
        input.inputAccessoryView = accessory
        return input
    }

    func updateUIView(_ view: StreamIMETextView, context: Context) {
        guard !view.finished else { return }
        context.coordinator.rootView = bar
        if let accessory = view.inputAccessoryView, accessory.frame.height != height {
            accessory.frame.size.height = height
            view.reloadInputViews()
        }
        view.send = send
        view.blur = blur
    }

    static func dismantleUIView(_ view: StreamIMETextView, coordinator: UIHostingController<Bar>) {
        view.finish(notify: false)
        view.delegate = nil
        view.inputAccessoryView = nil
        coordinator.view.removeFromSuperview()
    }
}

@MainActor
final class StreamIMETextView: UITextView, UITextViewDelegate {
    var send: ((StreamIMEEvent) -> Void)?
    var blur: (() -> Void)?
    private(set) var finished = false
    private var scheduled = false

    // A remote document can contain text even when the local buffer is empty.
    override var hasText: Bool { true }
    override func point(inside point: CGPoint, with event: UIEvent?) -> Bool { false }

    private var hasStreamFocus: Bool {
        !finished && window?.isKeyWindow == true &&
            window?.windowScene?.activationState == .foregroundActive &&
            UIApplication.shared.applicationState == .active
    }

    override func willMove(toWindow newWindow: UIWindow?) {
        // A pending focus request can outlive removal before first responder
        // acquisition. Invalidate it before UIKit can commit marked text.
        if let window, window !== newWindow { finish(notify: true) }
        super.willMove(toWindow: newWindow)
    }

    override func didMoveToWindow() {
        super.didMoveToWindow()
        guard let window, !finished else { return }
        let center = NotificationCenter.default
        center.addObserver(self, selector: #selector(lostFocus(_:)), name: UIWindow.didResignKeyNotification, object: window)
        center.addObserver(self, selector: #selector(lostFocus(_:)), name: UIScene.willDeactivateNotification, object: window.windowScene)
        DispatchQueue.main.async { [weak self] in
            guard let self, !self.finished else { return }
            if !self.hasStreamFocus || !self.becomeFirstResponder() { self.finish(notify: true) }
        }
    }

    @objc private func lostFocus(_ notification: Notification) { finish(notify: true) }

    func finish(notify: Bool) {
        guard !finished else { return }
        // Disarm before UIKit unmarks text while resigning. No preedit or
        // deferred callback may cross a window change or a playback epoch.
        finished = true
        send = nil
        let didBlur = blur
        blur = nil
        let center = NotificationCenter.default
        center.removeObserver(self, name: UIWindow.didResignKeyNotification, object: nil)
        center.removeObserver(self, name: UIScene.willDeactivateNotification, object: nil)
        if isFirstResponder { _ = super.resignFirstResponder() }
        text = ""
        if notify { didBlur?() }
    }

    override func resignFirstResponder() -> Bool {
        finish(notify: true)
        return !isFirstResponder
    }

    func textViewDidChange(_ textView: UITextView) { scheduleCommit() }

    func textViewDidEndEditing(_ textView: UITextView) { finish(notify: true) }

    override func unmarkText() {
        super.unmarkText()
        scheduleCommit()
    }

    override func insertText(_ text: String) {
        super.insertText(text)
        scheduleCommit()
    }

    override func deleteBackward() {
        guard hasStreamFocus, isFirstResponder else { return }
        if markedTextRange != nil {
            // Let the IME edit its own phonetic buffer, even on its last key.
            super.deleteBackward()
            return
        }
        commit()
        send?(.key(8))
    }

    private func scheduleCommit() {
        // UIKit can notify before it has installed the new marked range,
        // or unmark and replace the same candidate in one editing transaction.
        guard !finished, !scheduled else { return }
        scheduled = true
        DispatchQueue.main.async { [weak self] in
            guard let self else { return }
            self.scheduled = false
            self.commit()
        }
    }

    private func commit() {
        guard hasStreamFocus, isFirstResponder, let value = text, !value.isEmpty else { return }
        let events = StreamIMEEvent.committed(value, marked: markedTextRange != nil)
        guard markedTextRange == nil else { return }
        text = ""
        for event in events { send?(event) }
    }
}
#endif
