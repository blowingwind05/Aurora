// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import Network

// Network.framework owns the HTTP upgrade, masking, fragmentation and control frames.
// One serial queue owns the transport and all request deadlines, including setup.
final class AgentSocket: @unchecked Sendable {
    static let maxFrameBytes = 4 * 1024 * 1024
    typealias Messages = AsyncThrowingStream<Data, Error>
    let messages: Messages
    private let sink: Messages.Continuation
    private let queue = DispatchQueue(label: "io.github.blowingwind05.aurora.rpc")
    private let handshake = CompanionHandshake()
    private let route: AuroraTLSRoute
    private let connection: NWConnection
    private var deadlines = [Int64: DispatchWorkItem]()
    private var closed = false
    private var ready = false
    private let lock = NSLock()
    private var cancelled = false

    init(host: String, port: UInt16, fingerprint: String) throws {
        guard let pin = AuroraHostPin(fingerprint),
              let identity = try? AuroraClientIdentity.loadOrCreate().identity,
              let parameters = handshake.parameters(pin: pin, identity: identity, queue: queue),
              let route = AuroraTLSRoute.open(host: host, port: port) else {
            throw URLError(.userAuthenticationRequired)
        }
        self.route = route
        let options = NWProtocolWebSocket.Options(.version13)
        options.autoReplyPing = true
        options.maximumMessageSize = Self.maxFrameBytes
        parameters.defaultProtocolStack.applicationProtocols.insert(options, at: 0)
        let address = route.host.contains(":") ? "[\(route.host)]" : route.host
        guard let url = URL(string: "wss://\(address):\(route.port)/rpc") else {
            route.close()
            throw URLError(.badURL)
        }
        connection = NWConnection(to: .url(url), using: parameters)
        let stream = Messages.makeStream(bufferingPolicy: .bufferingOldest(16))
        messages = stream.stream
        sink = stream.continuation
    }

    func start(_ frame: Data, id: Int64) {
        queue.async {
            guard self.expect(id) else { return }
            self.connection.stateUpdateHandler = { [weak self] state in
                guard let self, !self.closed else { return }
                switch state {
                case .ready:
                    guard !self.ready, self.handshake.authenticated else {
                        self.finish(URLError(.userAuthenticationRequired))
                        return
                    }
                    self.ready = true
                    self.write(frame)
                    self.receive()
                case .failed(let error): self.finish(error)
                case .cancelled: self.finish(CancellationError())
                default: break
                }
            }
            self.connection.start(queue: self.queue)
        }
    }

    func send(_ frame: Data, id: Int64) {
        queue.async {
            guard self.ready, self.expect(id) else { return }
            self.write(frame)
        }
    }

    private func expect(_ id: Int64) -> Bool {
        guard !closed, deadlines.count < 32, deadlines[id] == nil else {
            finish(URLError(.badServerResponse))
            return false
        }
        let timeout = DispatchWorkItem { [weak self] in self?.finish(URLError(.timedOut)) }
        deadlines[id] = timeout
        queue.asyncAfter(deadline: .now() + 8, execute: timeout)
        return true
    }

    private func write(_ frame: Data) {
        lock.withLock {
            guard !cancelled else { return }
            let metadata = NWProtocolWebSocket.Metadata(opcode: .text)
            let context = NWConnection.ContentContext(identifier: "rpc", metadata: [metadata])
            connection.send(content: frame, contentContext: context, isComplete: true,
                            completion: .contentProcessed { [weak self] error in
                if let error { self?.finish(error) }
            })
        }
    }

    struct Header: Decodable {
        let jsonrpc: String
        let id: Int64?
        let method: String?
    }

    private func receive() {
        connection.receiveMessage { [weak self] data, context, complete, error in
            guard let self, !self.closed else { return }
            if let error { self.finish(error); return }
            let metadata = context?.protocolMetadata(definition: NWProtocolWebSocket.definition)
                as? NWProtocolWebSocket.Metadata
            if metadata?.opcode == .pong { self.receive(); return }
            guard complete, metadata?.opcode == .text, let data, data.count <= Self.maxFrameBytes,
                  let header = try? JSONDecoder().decode(Header.self, from: data),
                  header.jsonrpc == "2.0" else {
                self.finish(URLError(.badServerResponse))
                return
            }
            if let id = header.id {
                guard header.method == nil, let timer = self.deadlines.removeValue(forKey: id) else {
                    self.finish(URLError(.badServerResponse))
                    return
                }
                timer.cancel()
            } else if header.method != "clipboard.changed" {
                self.finish(URLError(.badServerResponse))
                return
            }
            guard case .enqueued = self.sink.yield(data) else {
                self.finish(URLError(.dataLengthExceedsMaximum))
                return
            }
            self.receive()
        }
    }

    func cancel() {
        lock.withLock { cancelled = true }
        queue.async { self.finish(CancellationError()) }
    }

    private func finish(_ error: Error) {
        guard !closed else { return }
        closed = true
        for timer in deadlines.values { timer.cancel() }
        deadlines.removeAll()
        connection.stateUpdateHandler = nil
        connection.cancel()
        sink.finish(throwing: error)
        route.close()
    }
}
