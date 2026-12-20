// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import CryptoKit
import Foundation

struct StreamClipboardTarget: Equatable {
    let epoch: UUID
    let accountEpoch: UUID
    let preference: String
    let host: String
    let pin: String

    static func key(account: AccountProfile, device: String) -> String {
        CompanionInventory.key(account) + ".clipboard." + Data(device.utf8).base64EncodedString()
    }
}

@MainActor
protocol StreamPasteboard: AnyObject {
    var revision: Int { get }
    func readPlainText() -> String?
    func write(_ text: String)
}

// One state machine per uninterrupted foreground interval. A transport callback
// owns no reference to a subsequent interval, even on the same device.
@MainActor
final class StreamClipboard {
    private let state = aurora_clipboard_create()
    private let board: StreamPasteboard
    private let current: () -> Bool
    private let get: @MainActor () async -> String?
    private let set: @MainActor (String) async -> Bool
    private var observed: Int
    private var consumed: Int
    private var applying = false
    private var poller, retry, reader, writer: Task<Void, Never>?
    // Only a failed, previously authorized write may reuse its payload.
    private var retryText: String?
    var enabled: Bool { aurora_clipboard_enabled(state) }

    init(board: StreamPasteboard, current: @escaping () -> Bool,
         get: @escaping @MainActor () async -> String?, set: @escaping @MainActor (String) async -> Bool) {
        self.board = board
        self.current = current
        self.get = get
        self.set = set
        observed = board.revision
        consumed = observed
    }

    deinit {
        poller?.cancel()
        retry?.cancel()
        reader?.cancel()
        writer?.cancel()
        aurora_clipboard_destroy(state)
    }

    func start() {
        guard current(), poller == nil else { return }
        poller = Task { [weak self] in
            while !Task.isCancelled {
                do { try await Task.sleep(for: .milliseconds(Int(ACB_POLL_MS))) } catch { return }
                self?.poll()
            }
        }
        step(ACB_ENABLE_FRESH)
    }

    func stop() {
        poller?.cancel()
        retry?.cancel()
        reader?.cancel()
        writer?.cancel()
        retryText = nil
        _ = aurora_clipboard_step(state, ACB_DISABLE, .init())
    }

    private func valid() -> Bool {
        guard enabled else { return false }
        guard current() else { stop(); return false }
        return true
    }

    func poll() {
        changed()
        if valid() { step(ACB_POLL) }
    }

    func changed() {
        guard !applying, valid(), board.revision != observed else { return }
        observed = board.revision
        retryText = nil
        step(ACB_LOCAL_CHANGED)
    }

    static func sample(_ text: String?, failed: Bool = false) -> aurora_clipboard_sample_t {
        var value = aurora_clipboard_sample_t()
        value.failed = failed
        guard let text, !failed else { return value }
        value.bytes = text.utf16.count
        guard aurora_clipboard_needs_digest(value) else { return value }
        value.bytes = text.utf8.count
        guard aurora_clipboard_needs_digest(value), AuroraAgentClient.validClipboard(text) else {
            value.concealed = true
            return value
        }
        let digest = SHA256.hash(data: Data(text.utf8))
        withUnsafeMutableBytes(of: &value.sha256) { destination in
            digest.withUnsafeBytes { destination.copyMemory(from: $0) }
        }
        return value
    }

    private func step(_ event: aurora_clipboard_event_t, text: String? = nil, failed: Bool = false) {
        let result = aurora_clipboard_step(state, event, Self.sample(text, failed: failed))
        if result.retry_ms > 0 {
            retry?.cancel()
            retry = Task { [weak self] in
                do { try await Task.sleep(for: .milliseconds(Int(result.retry_ms))) } catch { return }
                guard let self, self.valid() else { return }
                self.changed()
                self.step(ACB_RETRY)
            }
        }
        switch result.action {
        case ACB_READ_LOCAL:
            var local = retryText
            retryText = nil
            let revision = observed
            if consumed != revision {
                consumed = revision // Mark before UIKit may present a permission dialog.
                local = board.readPlainText()
            }
            guard valid() else { return }
            step(ACB_LOCAL_READ, text: board.revision == revision ? local : nil)
            changed()
        case ACB_READ_REMOTE:
            reader = Task { [weak self, get] in
                guard self?.valid() == true else { return }
                let value = await get()
                guard let self, self.valid() else { return }
                self.changed() // A local copy can precede its notification.
                self.step(ACB_REMOTE_READ, text: value, failed: value == nil)
            }
        case ACB_WRITE_LOCAL:
            guard let text, valid() else { return }
            let previous = observed
            applying = true
            board.write(text)
            observed = board.revision
            consumed = observed
            applying = false
            step(ACB_LOCAL_WRITTEN, failed: previous == observed)
        case ACB_WRITE_REMOTE:
            guard let text else { return }
            writer = Task { [weak self, set, revision = observed] in
                guard self?.valid() == true else { return }
                let accepted = await set(text)
                guard let self, self.valid() else { return }
                self.changed()
                if !accepted && self.observed == revision { self.retryText = text }
                self.step(ACB_REMOTE_WRITTEN, failed: !accepted)
            }
        default:
            break
        }
    }
}

#if os(iOS)
import UIKit

@MainActor
final class PhonePasteboard: StreamPasteboard {
    private let board = UIPasteboard.general
    var revision: Int { board.changeCount }

    func readPlainText() -> String? {
        // Reject mixed, rich, transient and concealed representations before
        // asking UIKit for any payload. No fallback read on denied access.
        let before = revision
        guard board.numberOfItems == 1, StreamClipboard.plainTypes(board.types), before == revision else { return nil }
        return board.string
    }

    func write(_ text: String) {
        board.setItems([["public.utf8-plain-text": text]], options: [.localOnly: true])
    }
}
#endif

extension StreamClipboard {
    static func plainTypes(_ types: [String]) -> Bool {
        let allowed = ["public.plain-text", "public.utf8-plain-text", "public.utf16-plain-text",
                       "public.utf16-external-plain-text", "public.text"]
        return !types.isEmpty && types.allSatisfy { allowed.contains($0) }
    }
}
