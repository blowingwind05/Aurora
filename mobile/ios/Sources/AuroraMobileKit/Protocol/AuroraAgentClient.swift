// SPDX-License-Identifier: GPL-3.0-only
import Darwin
import Security
import Foundation
import Network

public struct AuroraAgentDisplayInfo: Decodable, Sendable {
    public let id: String
    public let name: String
    public let width: Int
    public let height: Int
    public let refreshRate: Int
    public let virtual: Bool

    public init(id: String, name: String, width: Int, height: Int, refreshRate: Int, virtual: Bool) {
        self.id = id
        self.name = name
        self.width = width
        self.height = height
        self.refreshRate = refreshRate
        self.virtual = virtual
    }
}

public struct AuroraAgentCapabilities: Decodable, Sendable {
    public static let wireProtocol = "AURORA/AGENT/1"
    public let `protocol`: String
    public let hostname: String
    public let os: String
    public let arch: String
    public let agentVersion: String
    public let features: [String]
    public let displays: [AuroraAgentDisplayInfo]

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

    private enum CodingKeys: CodingKey { case locked, supported, sessionStateKnown, lockCurtain }

    public init(from decoder: Decoder) throws {
        let values = try decoder.container(keyedBy: CodingKeys.self)
        let observed = try values.decode(Bool.self, forKey: .locked)
        let supported = try values.decode(Bool.self, forKey: .supported)
        if values.contains(.sessionStateKnown) {
            locked = try values.decode(Bool.self, forKey: .sessionStateKnown) ? observed : nil
        } else {
            let curtain = try values.decodeIfPresent(Bool.self, forKey: .lockCurtain) ?? false
            locked = supported ? (observed || curtain) : nil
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
        guard result?.`protocol` == AuroraAgentCapabilities.wireProtocol else { return nil }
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
        text.utf8.count <= 256 * 1024 && !text.utf8.contains(0)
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
        let clean = macAddress.replacingOccurrences(of: ":", with: "").replacingOccurrences(of: "-", with: "").replacingOccurrences(of: " ", with: "")
        guard clean.utf8.count == 12, clean.allSatisfy({ $0.isASCII && $0.isHexDigit }), port > 0 else { return false }
        var mac = [UInt8]()
        var index = clean.startIndex
        for _ in 0..<6 {
            let end = clean.index(index, offsetBy: 2)
            guard let byte = UInt8(clean[index..<end], radix: 16) else { return false }
            mac.append(byte)
            index = end
        }
        guard mac.contains(where: { $0 != 0 }) else { return false }
        let descriptor = Darwin.socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)
        guard descriptor >= 0 else { return false }
        defer { Darwin.close(descriptor) }
        var broadcast: Int32 = 1
        guard setsockopt(descriptor, SOL_SOCKET, SO_BROADCAST, &broadcast, socklen_t(MemoryLayout<Int32>.size)) == 0 else { return false }
        var hints = addrinfo()
        hints.ai_family = AF_INET
        hints.ai_socktype = SOCK_DGRAM
        hints.ai_protocol = IPPROTO_UDP
        var addresses: UnsafeMutablePointer<addrinfo>?
        guard getaddrinfo(host, nil, &hints, &addresses) == 0, let addresses else { return false }
        defer { freeaddrinfo(addresses) }
        guard let rawAddress = addresses.pointee.ai_addr else { return false }
        var address = rawAddress.withMemoryRebound(to: sockaddr_in.self, capacity: 1) { $0.pointee }
        var packet = Data(repeating: 0xff, count: 6)
        for _ in 0..<16 { packet.append(contentsOf: mac) }
        var sent = false
        for destination in Set([port, 9, 7]) {
            address.sin_port = destination.bigEndian
            let count = withUnsafePointer(to: &address) { pointer in
                pointer.withMemoryRebound(to: sockaddr.self, capacity: 1) { socketAddress in
                    packet.withUnsafeBytes { buffer in
                        Darwin.sendto(descriptor, buffer.baseAddress, buffer.count, 0, socketAddress, socklen_t(MemoryLayout<sockaddr_in>.size))
                    }
                }
            }
            sent = sent || count == packet.count
        }
        return sent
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
        let envelope: [String: Any] = ["jsonrpc": "2.0", "id": id, "method": method, "params": params]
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
        let decoded = try JSONDecoder().decode(RPCResponse<Value>.self, from: response)
        guard decoded.jsonrpc == "2.0", decoded.id == requestId, decoded.error == nil, let result = decoded.result else {
            throw AuroraAgentTransportError.invalidResponse
        }
        return result
    }

    private struct RPCResponse<Value: Decodable>: Decodable {
        let jsonrpc: String
        let id: Int64
        let result: Value?
        let error: RPCError?
    }
    private struct RPCError: Decodable { let code: Int; let message: String }
    private struct PowerResult: Decodable { let accepted: Bool; let action: String }
    private struct ClipboardResult: Decodable { let text: String }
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
                self.sent = true
                self.connection.send(content: self.request, completion: .contentProcessed { [weak self] error in
                    guard let self, !self.finished else { return }
                    if let error { self.finish(.failure(error)) } else { self.receive() }
                })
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
