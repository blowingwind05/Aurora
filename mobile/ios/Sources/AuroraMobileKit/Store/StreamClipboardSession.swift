// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import Foundation

@MainActor
protocol ImagePasteboard: StreamPasteboard {
    func readItem() -> ClipboardItem?
    func writePNG(_ data: Data)
}

#if os(iOS)
extension PhonePasteboard: ImagePasteboard {}
#endif

// Own exactly one foreground interval. Reconnects never reopen a consumed
// pasteboard revision, even if UIKit denied a read or a transfer failed.
@MainActor
final class StreamClipboardSession {
    private let board: ImagePasteboard
    private let current: () -> Bool
    private var task: Task<Void, Never>?
    private var observed: Int
    private var channel: ClipboardChannel?

    init(board: ImagePasteboard, current: @escaping () -> Bool) {
        self.board = board
        self.current = current
        observed = board.revision
    }

    func start(_ target: StreamClipboardTarget) {
        guard task == nil, current() else { return }
        task = Task { [weak self] in
            var delay = 1
            while !Task.isCancelled, let self, self.current() {
                do { try await self.connect(target) } catch {}
                guard !Task.isCancelled, self.current() else { return }
                do { try await Task.sleep(for: .seconds(delay)) } catch { return }
                delay = min(8, delay * 2)
            }
        }
    }

    func stop() {
        task?.cancel()
        task = nil
        channel?.close()
        channel = nil
    }

    func attach(_ channel: ClipboardChannel) {
        self.channel = channel
        changed()
    }

    func changed() {
        guard let channel, current(), board.revision != observed else { return }
        observed = board.revision
        let value = board.readItem()
        guard current(), observed == board.revision, self.channel === channel else { return }
        channel.publish(value, revision: observed)
    }

    private nonisolated static func open(_ target: StreamClipboardTarget) async throws -> AgentSocket {
        try Task.checkCancellation()
        return try AgentSocket(host: target.host, port: AuroraAgentClient.DEFAULT_PORT, fingerprint: target.pin)
    }

    private func connect(_ target: StreamClipboardTarget) async throws {
        let socket = try await Self.open(target)
        defer { socket.cancel() }
        guard !Task.isCancelled, current() else { return }
        socket.start(try AuroraAgentClient.frame(id: 1, method: "system.capabilities", params: [:]), id: 1)
        var messages = socket.messages.makeAsyncIterator()
        guard let first = try await messages.next(), !Task.isCancelled, current() else { return }
        let caps: AuroraAgentCapabilities = try AuroraAgentClient.decodeResult(first, requestId: 1)
        guard caps.declaration.verified, caps.declaration.clipboard, caps.features.contains("clipboardV3")
        else { throw URLError(.unsupportedURL) }
        socket.send(try AuroraAgentClient.frame(id: 2, method: "clipboard.subscribe", params: [:]), id: 2)
        guard let second = try await messages.next(), !Task.isCancelled, current() else { return }
        let result: ClipboardSubscription = try AuroraAgentClient.decodeResult(second, requestId: 2)
        let session = try result.validated()
        let active = ClipboardChannel(current: current, revision: { [board] in board.revision },
            apply: { [weak self] item, revision in self?.apply(item, at: revision) == true },
            send: socket.send, cancel: socket.cancel, transfer: { id, size, upload in
                try await ClipboardTransfer.run(target, session: session, id: id, size: size, upload: upload)
            })
        attach(active)
        defer {
            active.close()
            if channel === active { channel = nil }
        }
        while let message = try await messages.next() {
            guard !Task.isCancelled, current() else { return }
            // If the notification raced a new local copy, consume the response
            // ID but never overwrite the new local value with a stale offer.
            let copied = board.revision != observed
            changed()
            try active.receive(message, revision: observed, localCopyPending: copied)
        }
    }

    private func apply(_ item: ClipboardItem, at revision: Int) -> Bool {
        guard !Task.isCancelled, current(), board.revision == revision else { return false }
        if item.kind == Int32(ACB_TEXT) {
            guard let text = String(data: item.data, encoding: .utf8),
                  AuroraAgentClient.validClipboard(text) else { return false }
            board.write(text)
        } else {
            board.writePNG(item.data)
        }
        observed = board.revision
        return observed != revision
    }
}

// The control stream never waits for ImageIO, an HTTPS transfer or a ping reply.
@MainActor
final class ClipboardChannel {
    typealias Transfer = @Sendable (String, Int, Data?) async throws -> Data
    private let current: () -> Bool
    private let revision: () -> Int
    private let apply: (ClipboardItem, Int) -> Bool
    private let send: (Data, Int64) -> Void
    private let cancel: () -> Void
    private let idleInterval: Duration
    private let transfer: Transfer
    private var keepalive, image: Task<Void, Never>?
    private var outgoing: (id: String, bytes: Data)?
    private var activeID: String?
    private var closed = false
    private var nextID: Int64 = 2
    private var pending = [Int64: Int]()
    private var ping: Int64?

    init(idleInterval: Duration = .seconds(20), current: @escaping () -> Bool, revision: @escaping () -> Int,
         apply: @escaping (ClipboardItem, Int) -> Bool, send: @escaping (Data, Int64) -> Void,
         cancel: @escaping () -> Void, transfer: @escaping Transfer) {
        self.current = current
        self.revision = revision
        self.apply = apply
        self.send = send
        self.cancel = cancel
        self.idleInterval = idleInterval
        self.transfer = transfer
        resetIdle()
    }

    private func resetIdle() {
        keepalive?.cancel()
        keepalive = Task { [weak self, idleInterval] in
            do { try await Task.sleep(for: idleInterval) } catch { return }
            guard let self, !Task.isCancelled, !self.closed, self.ping == nil else { return }
            self.request("ping", [:])
            self.ping = self.nextID
        }
    }

    private func request(_ method: String, _ params: [String: Any]) {
        guard !closed, current() else { close(); return }
        nextID += 1
        guard let frame = try? AuroraAgentClient.frame(id: nextID, method: method, params: params)
        else { close(); return }
        pending[nextID] = revision()
        send(frame, nextID)
        resetIdle()
    }

    private func sync(_ params: [String: Any]) { request("clipboard.sync", params) }

    private func clear() {
        image?.cancel()
        image = nil
        outgoing = nil
        activeID = nil
    }

    func close() {
        guard !closed else { return }
        closed = true
        keepalive?.cancel()
        clear()
        cancel()
    }

    func publish(_ item: ClipboardItem?, revision: Int) {
        guard !closed, current(), self.revision() == revision else { return }
        let superseded = activeID != nil
        clear()
        if superseded || item == nil { sync(["cancel": true]) }
        guard let item else { return }
        let id = UUID().uuidString.lowercased()
        if item.kind == Int32(ACB_TEXT) {
            if let offer = item.offer(id: id) { sync(["offer": offer]) }
            return
        }
        activeID = id
        image = Task { [weak self] in
            let bytes = await Self.png(item.data, incoming: false)
            guard let self, self.valid(id, revision) else { return }
            guard let bytes, let offer = ClipboardItem(kind: Int32(ACB_PNG), data: bytes).offer(id: id)
            else { self.clear(); self.sync(["cancel": true]); return }
            self.outgoing = (id, bytes)
            self.sync(["offer": offer])
        }
    }

    private nonisolated static func png(_ data: Data, incoming: Bool) async -> Data? {
        guard !Task.isCancelled else { return nil }
        return ClipboardImages.png(data, incoming: incoming)
    }

    private func valid(_ id: String, _ at: Int) -> Bool {
        !Task.isCancelled && !closed && activeID == id && current() && revision() == at
    }

    func receive(_ message: Data, revision: Int, localCopyPending: Bool = false) throws {
        guard !closed, current() else { close(); return }
        resetIdle()
        let header = try JSONDecoder().decode(AgentSocket.Header.self, from: message)
        let reply: ClipboardReply
        if let id = header.id {
            guard let at = pending.removeValue(forKey: id) else { throw URLError(.badServerResponse) }
            if id == ping {
                struct Pong: Decodable {}
                let _: Pong = try AuroraAgentClient.decodeResult(message, requestId: id)
                ping = nil
                return
            }
            reply = try AuroraAgentClient.decodeResult(message, requestId: id)
            try reply.validate()
            guard at == revision else { return }
        } else {
            reply = try ClipboardReply.notification(message)
            try reply.validate()
        }
        if localCopyPending, let offer = reply.offer {
            sync(["reject": offer.id])
            return
        }
        if reply.cancel == true { clear() }
        if let offer = reply.offer {
            clear()
            switch offer.payload {
            case .reject: sync(["reject": offer.id])
            case .text(let text):
                let item = ClipboardItem(kind: Int32(ACB_TEXT), data: Data(text.utf8))
                sync([apply(item, revision) ? "applied" : "reject": offer.id])
            case .png(let size):
                startImage(offer.id, size: size, upload: nil, at: revision)
            }
        }
        if let id = activeID, reply.reject == id || reply.applied == id { clear() }
        if let pull = reply.pull, let outgoing, outgoing.id == pull {
            self.outgoing = nil
            startImage(pull, size: outgoing.bytes.count, upload: outgoing.bytes, at: revision)
        }
    }

    private func startImage(_ id: String, size: Int, upload: Data?, at revision: Int) {
        activeID = id
        image = Task { [weak self, transfer] in
            guard self?.valid(id, revision) == true else { return }
            do {
                let data = try await transfer(id, size, upload)
                guard self?.valid(id, revision) == true else { return }
                if upload != nil { self?.clear(); return }
                guard data.count == size, let bytes = await Self.png(data, incoming: true)
                else { throw URLError(.cannotDecodeContentData) }
                guard let self, self.valid(id, revision) else { return }
                let item = ClipboardItem(kind: Int32(ACB_PNG), data: bytes)
                let applied = self.apply(item, revision)
                self.clear()
                self.sync([applied ? "applied" : "reject": id])
            } catch {
                guard let self, self.valid(id, revision) else { return }
                self.clear()
                self.sync(upload == nil ? ["reject": id] : ["cancel": true])
            }
        }
    }
}
