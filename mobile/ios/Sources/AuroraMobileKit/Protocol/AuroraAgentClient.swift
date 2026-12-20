// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import Security
import Foundation
import Network

public struct AuroraAgentDisplayInfo: Decodable, Sendable {
    public let id: String
    public let name: String
    public let width: Int
    public let height: Int
    public let refreshRate: Double
    public let virtual: Bool

    public init(id: String, name: String, width: Int, height: Int, refreshRate: Double, virtual: Bool) {
        self.id = id
        self.name = name
        self.width = width
        self.height = height
        self.refreshRate = refreshRate
        self.virtual = virtual
    }
}

public struct AuroraAgentCapabilities: Decodable, Sendable {
    public static let wireProtocol = AURORA_AGENT_PROTOCOL
    public let `protocol`: String
    public let hostname: String
    public let os: String
    public let arch: String
    public let agentVersion: String
    public let features: [String]
    public let displays: [AuroraAgentDisplayInfo]

    fileprivate var protocolState: aurora_agent_capabilities_t {
        let wire = self.`protocol`
        return wire.withCString { aurora_agent_capabilities($0, wire.utf8.count) }
    }

    var declaration: aurora_agent_capabilities_t {
        var caps = protocolState
        guard caps.verified else { return caps }
        for name in features {
            name.withCString { aurora_agent_feature(&caps, $0, name.utf8.count) }
        }
        return caps
    }

    public init(hostname: String, os: String, arch: String, agentVersion: String, features: [String], displays: [AuroraAgentDisplayInfo]) {
        self.`protocol` = Self.wireProtocol
        self.hostname = hostname
        self.os = os
        self.arch = arch
        self.agentVersion = agentVersion
        self.features = features
        self.displays = displays
    }
}

public struct AuroraAgentLockState: Decodable, Sendable, Equatable {
    /// nil means the host could not determine the session state.
    public let locked: Bool?
    public let rawLocked: Bool
    public let supported: Bool
    public let focusSupported: Bool
    public let passwordFocused: Bool
    public let sessionStateKnown: Bool

    private enum CodingKeys: CodingKey {
        case locked, supported, focusSupported, passwordFocused, sessionStateKnown
    }

    public init(from decoder: Decoder) throws {
        let values = try decoder.container(keyedBy: CodingKeys.self)
        let observed = try values.decode(Bool.self, forKey: .locked)
        let known = values.contains(.sessionStateKnown) ? try values.decode(Bool.self, forKey: .sessionStateKnown) : false
        self.init(rawLocked: observed,
                  supported: try values.decodeIfPresent(Bool.self, forKey: .supported) ?? false,
                  focusSupported: try values.decodeIfPresent(Bool.self, forKey: .focusSupported) ?? false,
                  passwordFocused: try values.decodeIfPresent(Bool.self, forKey: .passwordFocused) ?? false,
                  sessionStateKnown: known)
    }

    public init(rawLocked: Bool, supported: Bool = false, focusSupported: Bool = false,
                passwordFocused: Bool = false, sessionStateKnown: Bool = false) {
        self.rawLocked = rawLocked
        self.supported = supported
        self.focusSupported = focusSupported
        self.passwordFocused = passwordFocused
        self.sessionStateKnown = sessionStateKnown
        switch aurora_agent_lock_state(sessionStateKnown, rawLocked) {
        case Int32(AURORA_LOCK_LOCKED): locked = true
        case Int32(AURORA_LOCK_OPEN): locked = false
        default: locked = nil
        }
    }
}

public struct AuroraAgentTerminalSession: Decodable, Sendable {
    public let sessionId: String
    public let name: String
    public let shell: String
    public let cols: Int
    public let rows: Int
    public let alive: Bool

    public init(sessionId: String, name: String, shell: String, cols: Int = 100, rows: Int = 32, alive: Bool = true) {
        self.sessionId = sessionId
        self.name = name
        self.shell = shell
        self.cols = cols
        self.rows = rows
        self.alive = alive
    }

    private enum CodingKeys: String, CodingKey { case sessionId, name, shell, cols, rows, alive }

    public init(from decoder: Decoder) throws {
        let values = try decoder.container(keyedBy: CodingKeys.self)
        sessionId = try values.decode(String.self, forKey: .sessionId)
        name = try values.decode(String.self, forKey: .name)
        shell = try values.decode(String.self, forKey: .shell)
        cols = try values.decodeIfPresent(Int.self, forKey: .cols) ?? 100
        rows = try values.decodeIfPresent(Int.self, forKey: .rows) ?? 32
        alive = try values.decodeIfPresent(Bool.self, forKey: .alive) ?? true
    }
}

public struct AuroraAgentTerminalChunk: Decodable, Sendable {
    public let data: String
    public let nextOffset: Int64
    public let eof: Bool

    public init(data: String, nextOffset: Int64, eof: Bool) {
        self.data = data
        self.nextOffset = nextOffset
        self.eof = eof
    }
}

public struct AuroraAgentFileEntry: Decodable, Sendable {
    public let name: String
    public let path: String
    public let isDir: Bool
    public let size: Int64
    public let modTime: Int64

    public init(name: String, path: String, isDir: Bool, size: Int64, modTime: Int64) {
        self.name = name
        self.path = path
        self.isDir = isDir
        self.size = size
        self.modTime = modTime
    }
}

public struct AuroraSunshineApp: Sendable {
    public let id: Int
    public let title: String
    public let isHdrSupported: Bool
    public let isDesktop: Bool

    public init(id: Int, title: String, isHdrSupported: Bool, isDesktop: Bool) {
        self.id = id
        self.title = title
        self.isHdrSupported = isHdrSupported
        self.isDesktop = isDesktop
    }
}

public actor AuroraAgentClient {
    public static let DEFAULT_PORT: UInt16 = 43827
    private static let chunkSize = 48 * 1024
    private var nextId: Int64 = 0

    public init() {}

    public func queryCapabilities(host: String, port: UInt16 = DEFAULT_PORT, certSha256Hex: String) async -> AuroraAgentCapabilities? {
        let result: AuroraAgentCapabilities? = try? await rpc(host: host, port: port, certSha256Hex: certSha256Hex, method: "system.capabilities")
        guard result?.protocolState.verified == true else { return nil }
        return result
    }

    public func queryLockState(host: String, port: UInt16 = DEFAULT_PORT, certSha256Hex: String) async -> AuroraAgentLockState? {
        try? await rpc(host: host, port: port, certSha256Hex: certSha256Hex, method: "system.lockState")
    }

    public func sendPowerAction(host: String, port: UInt16 = DEFAULT_PORT, action: String, dryRun: Bool = false, certSha256Hex: String) async -> Bool {
        guard ["lock", "sleep", "restart", "shutdown"].contains(action) else { return false }
        let result: PowerResult? = try? await rpc(host: host, port: port, certSha256Hex: certSha256Hex, method: "system.power", params: ["action": action, "dryRun": dryRun])
        return result?.accepted == true && result?.action == action
    }

    public func getClipboard(host: String, port: UInt16 = DEFAULT_PORT, certSha256Hex: String) async -> String? {
        let result: ClipboardResult? = try? await rpc(host: host, port: port, certSha256Hex: certSha256Hex, method: "clipboard.get")
        guard let text = result?.text, Self.validClipboard(text) else { return nil }
        return text
    }

    static func validClipboard(_ text: String) -> Bool {
        let count = text.utf8.count
        guard count <= Int(ACB_MAX_BYTES) else { return false }
        return text.withCString { aurora_clipboard_valid_text($0, count) }
    }

    public func setClipboard(host: String, port: UInt16 = DEFAULT_PORT, text: String, certSha256Hex: String) async -> Bool {
        guard Self.validClipboard(text) else { return false }
        let result: OKResult? = try? await rpc(host: host, port: port, certSha256Hex: certSha256Hex, method: "clipboard.set", params: ["text": text])
        return result?.ok == true
    }

    public func createTerminal(host: String, port: UInt16 = DEFAULT_PORT, name: String = "main", cols: Int = 100, rows: Int = 32, certSha256Hex: String) async -> AuroraAgentTerminalSession? {
        guard cols > 0, rows > 0 else { return nil }
        return try? await rpc(host: host, port: port, certSha256Hex: certSha256Hex, method: "terminal.create", params: ["name": name, "cols": cols, "rows": rows, "shell": ""])
    }

    public func listTerminals(host: String, port: UInt16 = DEFAULT_PORT, certSha256Hex: String) async -> [AuroraAgentTerminalSession] {
        let result: SessionsResult? = try? await rpc(host: host, port: port, certSha256Hex: certSha256Hex, method: "terminal.list")
        return result?.sessions ?? []
    }

    public func writeTerminal(host: String, port: UInt16 = DEFAULT_PORT, sessionId: String, data: String, certSha256Hex: String) async -> Bool {
        let result: WrittenResult? = try? await rpc(host: host, port: port, certSha256Hex: certSha256Hex, method: "terminal.write", params: ["sessionId": sessionId, "data": data])
        return result?.written == data.utf8.count
    }

    public func readTerminal(host: String, port: UInt16 = DEFAULT_PORT, sessionId: String, offset: Int64, maxBytes: Int = 16384, certSha256Hex: String) async -> AuroraAgentTerminalChunk? {
        guard offset >= 0, maxBytes > 0 else { return nil }
        return try? await rpc(host: host, port: port, certSha256Hex: certSha256Hex, method: "terminal.read", params: ["sessionId": sessionId, "offset": offset, "maxBytes": maxBytes])
    }

    public func resizeTerminal(host: String, port: UInt16 = DEFAULT_PORT, sessionId: String, cols: Int, rows: Int, certSha256Hex: String) async -> Bool {
        guard cols > 0, rows > 0 else { return false }
        let result: OKResult? = try? await rpc(host: host, port: port, certSha256Hex: certSha256Hex, method: "terminal.resize", params: ["sessionId": sessionId, "cols": cols, "rows": rows])
        return result?.ok == true
    }

    public func closeTerminal(host: String, port: UInt16 = DEFAULT_PORT, sessionId: String, certSha256Hex: String) async -> Bool {
        let result: ClosedResult? = try? await rpc(host: host, port: port, certSha256Hex: certSha256Hex, method: "terminal.close", params: ["sessionId": sessionId])
        return result?.closed == true
    }

    public func listFiles(host: String, port: UInt16 = DEFAULT_PORT, remotePath: String = ".", certSha256Hex: String) async -> [AuroraAgentFileEntry]? {
        let result: FilesResult? = try? await rpc(host: host, port: port, certSha256Hex: certSha256Hex, method: "fs.list", params: ["path": remotePath])
        guard let result else { return nil }
        return result.entries ?? []
    }

    public func uploadFile(host: String, port: UInt16 = DEFAULT_PORT, remotePath: String, bytes: Data, certSha256Hex: String) async -> Bool {
        var offset = 0
        repeat {
            guard !Task.isCancelled else { return false }
            let end = offset + min(Self.chunkSize, bytes.count - offset)
            let startIndex = bytes.index(bytes.startIndex, offsetBy: offset)
            let endIndex = bytes.index(bytes.startIndex, offsetBy: end)
            let result: WrittenResult? = try? await rpc(host: host, port: port, certSha256Hex: certSha256Hex, method: "fs.upload", params: [
                "path": remotePath, "offset": offset, "dataBase64": bytes[startIndex..<endIndex].base64EncodedString(), "truncate": offset == 0
            ])
            guard result?.written == end - offset else { return false }
            offset = end
        } while offset < bytes.count
        return true
    }

    public func downloadFile(host: String, port: UInt16 = DEFAULT_PORT, remotePath: String, certSha256Hex: String) async -> Data? {
        var output = Data()
        var expectedSize: Int64?
        while !Task.isCancelled {
            let offset = Int64(output.count)
            let result: DownloadResult? = try? await rpc(host: host, port: port, certSha256Hex: certSha256Hex, method: "fs.download", params: ["path": remotePath, "offset": offset, "maxBytes": Self.chunkSize])
            guard let result, result.offset == offset, result.totalSize >= offset,
                  result.totalSize <= Int64(Int.max), expectedSize == nil || expectedSize == result.totalSize,
                  let chunk = Data(base64Encoded: result.dataBase64), chunk.count == result.size,
                  chunk.count <= Self.chunkSize, Int64(chunk.count) <= result.totalSize - offset else { return nil }
            expectedSize = result.totalSize
            output.append(chunk)
            if result.eof { return Int64(output.count) == result.totalSize ? output : nil }
            guard !chunk.isEmpty else { return nil }
        }
        return nil
    }

    @discardableResult
    public static func sendWakeOnLan(macAddress: String, host: String = "255.255.255.255", port: UInt16 = 9) -> Bool {
        // WOL remains disabled for callers of the public API too.
        return false
    }

    public static func querySunshineAppList(host: String, httpsPort: Int = 48984, expectedCertSha256Hex: String) async -> [AuroraSunshineApp]? {
        guard let data = await AuroraProtocolService.sendPinnedControl(host: host, httpsPort: httpsPort, certSha256Hex: expectedCertSha256Hex, path: "applist", query: "", method: "GET"),
              let xml = String(data: data, encoding: .utf8), !xml.contains("<!DOCTYPE") else { return nil }
        let delegate = AuroraAgentAppListParser()
        let parser = XMLParser(data: data)
        parser.shouldResolveExternalEntities = false
        parser.delegate = delegate
        guard parser.parse(), delegate.valid else { return nil }
        return delegate.apps
    }

    static func frame(id: Int64, method: String, params: [String: Any]) throws -> Data {
        let envelope: [String: Any] = ["jsonrpc": AURORA_AGENT_JSONRPC, "id": id, "method": method, "params": params]
        var data = try JSONSerialization.data(withJSONObject: envelope)
        guard data.count <= AuroraAgentExchange.maxFrameBytes else { throw AuroraAgentTransportError.frameTooLarge }
        data.append(10)
        return data
    }

    private func rpc<Value: Decodable>(host: String, port: UInt16, certSha256Hex: String, method: String, params: [String: Any] = [:]) async throws -> Value {
        try Task.checkCancellation()
        guard !host.isEmpty, port > 0 else { throw AuroraAgentTransportError.invalidResponse }
        nextId = nextId == Int64.max ? 1 : nextId + 1
        let requestId = nextId
        let request = try Self.frame(id: requestId, method: method, params: params)
        guard let pin = AuroraHostPin(certSha256Hex),
              let identity = try? AuroraClientIdentity.loadOrCreate().identity,
              let route = AuroraTLSRoute.open(host: host, port: port) else {
            throw AuroraAgentTransportError.unauthenticated
        }
        defer { route.close() }
        try Task.checkCancellation()
        let exchange = try AuroraAgentExchange(route: route, pin: pin, identity: identity, request: request)
        let response = try await exchange.run()
        try Task.checkCancellation()
        return try Self.decodeResult(response, requestId: requestId)
    }

    static func decodeResult<Value: Decodable>(_ response: Data, requestId: Int64) throws -> Value {
        let decoded = try JSONDecoder().decode(RPCResponse<Value>.self, from: response)
        let kind = decoded.version.withCString {
            aurora_agent_response($0, decoded.version.utf8.count, decoded.id == requestId,
                                  decoded.hasResult, decoded.result != nil, decoded.hasError, decoded.errorObject)
        }
        guard kind == Int32(AURORA_RPC_RESULT), let result = decoded.result else {
            throw AuroraAgentTransportError.invalidResponse
        }
        return result
    }

    private struct RPCResponse<Value: Decodable>: Decodable {
        enum Key: String, CodingKey { case jsonrpc, id, result, error }
        let version: String
        let id: Int64
        let hasResult, hasError, errorObject: Bool
        let result: Value?

        init(from decoder: Decoder) throws {
            let fields = try decoder.container(keyedBy: Key.self)
            version = try fields.decode(String.self, forKey: .jsonrpc)
            id = try fields.decode(Int64.self, forKey: .id)
            hasResult = fields.contains(.result)
            hasError = fields.contains(.error)
            errorObject = (try? fields.nestedContainer(keyedBy: Key.self, forKey: .error)) != nil
            if (try? fields.nestedContainer(keyedBy: Key.self, forKey: .result)) != nil {
                result = try fields.decode(Value.self, forKey: .result)
            } else {
                result = nil
            }
        }
    }
    private struct PowerResult: Decodable { let accepted: Bool; let action: String }
    struct ClipboardResult: Decodable { let text: String }
    private struct OKResult: Decodable { let ok: Bool }
    private struct WrittenResult: Decodable { let written: Int }
    private struct ClosedResult: Decodable { let closed: Bool }
    private struct SessionsResult: Decodable { let sessions: [AuroraAgentTerminalSession]? }
    private struct FilesResult: Decodable { let entries: [AuroraAgentFileEntry]? }
    private struct DownloadResult: Decodable {
        let dataBase64: String
        let offset: Int64
        let size: Int
        let totalSize: Int64
        let eof: Bool
        let sha256: String?
    }
}

private enum AuroraAgentTransportError: Error {
    case unauthenticated, invalidResponse, frameTooLarge, disconnected, timedOut
}

private final class AuroraAgentExchange: @unchecked Sendable {
    static let maxFrameBytes = 4 * 1024 * 1024
    private let sendLock = NSLock()
    private var cancelled = false
    private let handshake = CompanionHandshake()
    private var sent = false
    private let queue = DispatchQueue(label: "io.github.blowingwind05.aurora.agent.rpc")
    private let connection: NWConnection
    private let request: Data
    private var buffer = Data()
    private var continuation: CheckedContinuation<Data, Error>?
    private var finished = false
    private var timeout: DispatchWorkItem?

    init(route: AuroraTLSRoute, pin: AuroraHostPin, identity: SecIdentity, request: Data) throws {
        guard let parameters = handshake.parameters(pin: pin, identity: identity, queue: queue),
              let port = NWEndpoint.Port(rawValue: route.port) else { throw AuroraAgentTransportError.unauthenticated }
        connection = NWConnection(host: NWEndpoint.Host(route.host), port: port, using: parameters)
        self.request = request
    }

    func run() async throws -> Data {
        try await withTaskCancellationHandler {
            try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<Data, Error>) in
                queue.async { self.start(continuation) }
            }
        } onCancel: {
            // A ready callback may already be queued. Retire its permission
            // synchronously before dispatching cleanup to the network queue.
            self.sendLock.withLock { self.cancelled = true }
            self.queue.async { self.finish(.failure(CancellationError())) }
        }
    }

    private func start(_ continuation: CheckedContinuation<Data, Error>) {
        guard !finished else {
            continuation.resume(throwing: CancellationError())
            return
        }
        self.continuation = continuation
        let timeout = DispatchWorkItem { [weak self] in self?.finish(.failure(AuroraAgentTransportError.timedOut)) }
        self.timeout = timeout
        queue.asyncAfter(deadline: .now() + 8, execute: timeout)
        connection.stateUpdateHandler = { [weak self] state in
            guard let self, !self.finished else { return }
            switch state {
            case .ready:
                guard self.handshake.authenticated, !self.sent else {
                    self.finish(.failure(AuroraAgentTransportError.unauthenticated))
                    return
                }
                self.sendLock.withLock {
                    guard !self.cancelled else { return }
                    self.sent = true
                    self.connection.send(content: self.request, completion: .contentProcessed { [weak self] error in
                        guard let self, !self.finished else { return }
                        if let error { self.finish(.failure(error)) } else { self.receive() }
                    })
                }
            case .failed(let error): self.finish(.failure(error))
            case .cancelled: self.finish(.failure(AuroraAgentTransportError.disconnected))
            default: break
            }
        }
        connection.start(queue: queue)
    }

    private func receive() {
        connection.receive(minimumIncompleteLength: 1, maximumLength: 65536) { [weak self] data, _, complete, error in
            guard let self, !self.finished else { return }
            if let data { self.buffer.append(data) }
            if let newline = self.buffer.firstIndex(of: 10) {
                guard newline <= Self.maxFrameBytes else {
                    self.finish(.failure(AuroraAgentTransportError.frameTooLarge))
                    return
                }
                self.finish(.success(Data(self.buffer[..<newline])))
            } else if self.buffer.count > Self.maxFrameBytes {
                self.finish(.failure(AuroraAgentTransportError.frameTooLarge))
            } else if let error {
                self.finish(.failure(error))
            } else if complete {
                self.finish(.failure(AuroraAgentTransportError.disconnected))
            } else {
                self.receive()
            }
        }
    }

    private func finish(_ result: Result<Data, Error>) {
        guard !finished else { return }
        finished = true
        timeout?.cancel()
        timeout = nil
        connection.stateUpdateHandler = nil
        connection.cancel()
        continuation?.resume(with: result)
        continuation = nil
    }
}

private final class AuroraAgentAppListParser: NSObject, XMLParserDelegate {
    var apps = [AuroraSunshineApp]()
    var valid = true
    private var fields: [String: String]?
    private var text = ""

    func parser(_ parser: XMLParser, didStartElement elementName: String, namespaceURI: String?, qualifiedName: String?, attributes attributeDict: [String: String]) {
        text = ""
        if elementName == "root", let status = attributeDict["status_code"], status != "200" { valid = false }
        if elementName == "App" { fields = [:] }
    }

    func parser(_ parser: XMLParser, foundCharacters string: String) { text += string }

    func parser(_ parser: XMLParser, foundCDATA CDATABlock: Data) {
        guard let string = String(data: CDATABlock, encoding: .utf8) else { valid = false; return }
        text += string
    }

    func parser(_ parser: XMLParser, didEndElement elementName: String, namespaceURI: String?, qualifiedName: String?) {
        if elementName == "App" {
            guard let fields, let idText = fields["ID"], let id = Int(idText), let title = fields["AppTitle"] else { valid = false; return }
            apps.append(AuroraSunshineApp(id: id, title: title, isHdrSupported: ["1", "true"].contains(fields["IsHdrSupported"] ?? ""), isDesktop: title.caseInsensitiveCompare("Desktop") == .orderedSame))
            self.fields = nil
        } else if fields != nil {
            fields?[elementName] = text.trimmingCharacters(in: .whitespacesAndNewlines)
        }
        text = ""
    }
}
