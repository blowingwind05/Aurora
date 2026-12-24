// SPDX-License-Identifier: GPL-3.0-only
import XCTest
@testable import AuroraMobileKit
#if os(iOS)
import UIKit
#endif

final class StreamSystemInputTests: XCTestCase {
    func testMarkedAndCommittedText() {
        for preedit in ["n", "ni", "ni hao", "你好", " ", "\n", ""] {
            XCTAssertEqual(StreamIMEEvent.committed(preedit, marked: true), [])
        }
        let phrase = " 你好 👨‍👩‍👦 e\u{301} "
        XCTAssertEqual(StreamIMEEvent.committed(phrase, marked: false), [.text(phrase)])
        XCTAssertEqual(StreamIMEEvent.committed("", marked: false), [])
        XCTAssertEqual(StreamIMEEvent.committed(" ", marked: false), [.key(32)])
        XCTAssertEqual(StreamIMEEvent.committed("中\r\n文\n\t\u{8}", marked: false),
                       [.text("中"), .key(13), .text("文"), .key(13), .key(9), .key(8)])
    }

    #if os(iOS)
    @MainActor func testDetachBeforeDeferredFocusCannotRearmInput() async {
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 640, height: 320))
        let input = StreamIMETextView(frame: .zero, textContainer: nil)
        var blurs = 0
        input.blur = { blurs += 1 }
        input.send = { _ in XCTFail("Detached input forwarded text") }
        window.addSubview(input)
        input.removeFromSuperview()
        XCTAssertTrue(input.finished)
        XCTAssertNil(input.send)
        XCTAssertEqual(blurs, 1)
        window.addSubview(input)
        await Task.yield()
        XCTAssertFalse(input.isFirstResponder)
        XCTAssertEqual(blurs, 1)
    }

    @MainActor func testCandidateDeletionCommitAndFocusLoss() async throws {
        guard let scene = UIApplication.shared.connectedScenes.compactMap({ $0 as? UIWindowScene })
            .first(where: { $0.activationState == .foregroundActive }) else {
            throw XCTSkip("Requires a foreground iOS test host")
        }
        let previous = scene.windows.first(where: \.isKeyWindow)
        let window = UIWindow(windowScene: scene)
        let controller = UIViewController()
        window.rootViewController = controller
        window.makeKeyAndVisible()
        let input = StreamIMETextView(frame: CGRect(x: 0, y: 0, width: 1, height: 1), textContainer: nil)
        var events: [StreamIMEEvent] = []
        var blurs = 0
        input.delegate = input
        input.send = { events.append($0) }
        input.blur = { blurs += 1 }
        controller.view.addSubview(input)
        defer {
            input.finish(notify: false)
            window.isHidden = true
            previous?.makeKey()
        }
        try await Task.sleep(for: .milliseconds(50))
        XCTAssertTrue(input.isFirstResponder)
        input.setMarkedText("ni", selectedRange: NSRange(location: 2, length: 0))
        try await Task.sleep(for: .milliseconds(20))
        input.deleteBackward()
        try await Task.sleep(for: .milliseconds(20))
        XCTAssertTrue(events.isEmpty)
        input.setMarkedText("你", selectedRange: NSRange(location: 1, length: 0))
        input.unmarkText()
        try await Task.sleep(for: .milliseconds(20))
        XCTAssertEqual(events, [.text("你")])
        XCTAssertEqual(input.text, "")
        input.insertText(" ")
        try await Task.sleep(for: .milliseconds(20))
        input.insertText("\n")
        input.deleteBackward()
        XCTAssertEqual(events, [.text("你"), .key(32), .key(13), .key(8)])
        input.setMarkedText("hao", selectedRange: NSRange(location: 3, length: 0))
        _ = input.resignFirstResponder()
        input.unmarkText()
        input.deleteBackward()
        try await Task.sleep(for: .milliseconds(20))
        XCTAssertEqual(events.count, 4)
        XCTAssertEqual(blurs, 1)
        XCTAssertEqual(input.text, "")
    }
    #endif
}
