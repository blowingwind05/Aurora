// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import Darwin

/// One writer per process. The export runs on the same queue so it includes all
/// previously submitted events and cannot read a file halfway through rotation.
final class AuroraMobileLog: @unchecked Sendable {
    static let shared = AuroraMobileLog()
    static let fileLimit = 2 * 1024 * 1024

    struct Export: Sendable {
        let filename: String
        let data: Data
    }

    enum Outcome: Sendable {
        case started, pending, ok, ignored
        case failed(StaticString)
    }

    // No overload for String, Error or arbitrary descriptions. Callers must
    // map external data to known literals or use a numeric measurement/code.
    struct Field: Sendable {
        fileprivate let text: String

        init(_ key: StaticString, _ value: StaticString) { text = "\(key)=\(value)" }
        init(_ key: StaticString, _ value: some BinaryInteger) { text = "\(key)=\(value)" }
    }

    enum Poll: String, Sendable {
        case account, devices, discovery, grant, lanHint, path, displays, adaptive, privacy, safety, gain, metrics
    }

    private let queue = DispatchQueue(label: "Aurora.MobileLog", qos: .utility)
    private let directory: URL
    private let limit: Int
    private let version = AuroraUpdateChecker.currentAppVersion().prefix { $0.isNumber || $0 == "." }
    private let timestamp: DateFormatter
    private let filenameStamp: DateFormatter
    // All mutable state and formatter access are confined to queue.
    private var failures = [Poll: Int64]()
    private struct Run {
        let signature: String
        let first: Int64
        var repeats = 0
        var measured = 0
        var total: Int64 = 0
        var maximum: Int64 = 0
        var last = ""
    }
    private var runs = [Poll: Run]()
    private var recent = [(Int64, String)]()
    private func flush(_ kind: Poll, at date: Date) {
        guard let run = runs.removeValue(forKey: kind), run.repeats > 0 else { return }
        let times = run.measured > 0 ? " avgMs=\(run.total / Int64(run.measured)) maxMs=\(run.maximum)" : ""
        let latest = kind == .metrics ? " latest=" + run.last : ""
        append("poll.summary \(run.signature) repeats=\(run.repeats)" + times + latest, at: date)
    }

    private func reset(_ clear: (Poll) -> Bool) {
        for key in Array(runs.keys) where clear(key) { flush(key, at: Date()) }
        failures = failures.filter { !clear($0.key) }
        recent.removeAll(keepingCapacity: true)
    }
    private var startup = Data()
    private var writeError: Error?

    init(directory: URL = (FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask).first
                            ?? FileManager.default.temporaryDirectory).appendingPathComponent("AuroraLogs", isDirectory: true),
         limit: Int = AuroraMobileLog.fileLimit, now: Date = Date(), timeZone: TimeZone = .autoupdatingCurrent) {
        self.directory = directory
        self.limit = limit
        func formatter(_ format: String) -> DateFormatter {
            let formatter = DateFormatter()
            formatter.locale = Locale(identifier: "en_US_POSIX")
            formatter.calendar = Calendar(identifier: .gregorian)
            formatter.timeZone = timeZone
            formatter.dateFormat = format
            return formatter
        }
        timestamp = formatter("yyyy-MM-dd'T'HH:mm:ss.SSSXXXXX")
        filenameStamp = formatter("yyyyMMdd-HHmmss")
        queue.async { self.append("app.start version=\(self.version)", at: now) }
    }

    func record(_ name: StaticString, _ outcome: Outcome, _ fields: Field...) {
        submit(name.description, outcome, fields, poll: nil)
    }

    func poll(_ kind: Poll, _ outcome: Outcome, _ fields: Field...) {
        submit(kind.rawValue + ".poll", outcome, fields, poll: kind)
    }

    func resetStreamPolls() {
        queue.async { self.reset { ![Poll.account, .devices, .discovery].contains($0) } }
    }

    func resetDevicePolls() {
        queue.async { self.reset { [Poll.account, .devices, .discovery].contains($0) } }
    }

    private func submit(_ name: String, _ outcome: Outcome, _ fields: [Field], poll: Poll?) {
        let now = Date()
        let tick = MobileMediaRoute.uptimeMs
        queue.async {
            var line = name + " result="
            var compressible = false
            var failed = false
            var outage: Int64?
            switch outcome {
            case .started: line += "started"
            case .pending: line += "pending"
            case .ignored: line += "ignored"
            case .ok:
                if let poll, let since = self.failures.removeValue(forKey: poll) {
                    line += "recovered"
                    outage = tick - since
                } else {
                    line += "ok"
                    compressible = true
                }
            case .failed(let reason):
                if let poll, self.failures[poll] == nil { self.failures[poll] = tick }
                line += "failed reason=\(reason)"
                failed = true
            }
            var signature = line
            var elapsed: Int64?
            for field in fields {
                line += " " + field.text
                if field.text.hasPrefix("elapsed_ms=") { elapsed = Int64(field.text.dropFirst(11)) }
                else if poll != .metrics { signature += " " + field.text }
            }
            if let outage { line += " outageMs=\(outage)" }
            let slow = (elapsed ?? 0) >= 2000
            if let poll {
                if compressible && !slow, var run = self.runs[poll], run.signature == signature {
                    run.repeats += 1
                    run.last = line
                    if let elapsed, elapsed >= 0 {
                        run.measured += 1
                        run.total += elapsed
                        run.maximum = max(run.maximum, elapsed)
                    }
                    self.runs[poll] = run
                    if self.recent.count >= 256 { self.recent.removeFirst() }
                    self.recent.append((tick, line))
                    if tick - run.first >= 30_000 { self.flush(poll, at: now) }
                    return
                }
                self.flush(poll, at: now)
                if compressible && !slow { self.runs[poll] = Run(signature: signature, first: tick) }
            }
            if failed || slow {
                for (time, detail) in self.recent where tick - time <= 60_000 {
                    self.append("context ageMs=\(tick-time) " + detail, at: now)
                }
                self.recent.removeAll(keepingCapacity: true)
            }
            self.append(line + (slow ? " slow=1" : ""), at: now)
        }
    }

    // Only these three private files can be included, oldest first on export.
    private func file(_ index: Int) -> URL { directory.appendingPathComponent("events-\(index).log") }

    private func verifyDirectory() throws {
        let values = try directory.resourceValues(forKeys: [.isDirectoryKey, .isSymbolicLinkKey])
        guard values.isDirectory == true, values.isSymbolicLink != true else { throw CocoaError(.fileReadCorruptFile) }
    }

    private func size(_ url: URL) throws -> Int? {
        guard FileManager.default.fileExists(atPath: url.path) else { return nil }
        let values = try url.resourceValues(forKeys: [.isRegularFileKey, .isSymbolicLinkKey, .fileSizeKey])
        guard values.isRegularFile == true, values.isSymbolicLink != true,
              let bytes = values.fileSize, bytes <= limit else { throw CocoaError(.fileReadCorruptFile) }
        return bytes
    }

    private func append(_ message: String, at date: Date) {
        do {
            let line = Data("\(timestamp.string(from: date)) \(message)\n".utf8)
            if startup.isEmpty { startup = line }
            guard line.count <= limit else { throw CocoaError(.fileWriteOutOfSpace) }
            let manager = FileManager.default
            if !manager.fileExists(atPath: directory.path) {
                try manager.createDirectory(at: directory, withIntermediateDirectories: true,
                                            attributes: [.posixPermissions: 0o700])
            }
            try verifyDirectory()
            let current = file(0)
            let bytes = try size(current)
            if let bytes, bytes + line.count <= limit {
                let handle = try FileHandle(forWritingTo: current)
                defer { try? handle.close() }
                try handle.seekToEnd()
                try handle.write(contentsOf: line)
            } else {
                if bytes != nil {
                    if try size(file(2)) != nil { try manager.removeItem(at: file(2)) }
                    if try size(file(1)) != nil { try manager.moveItem(at: file(1), to: file(2)) }
                    try manager.moveItem(at: current, to: file(1))
                }
                var options: Data.WritingOptions = .atomic
                #if os(iOS)
                options.insert(.completeFileProtection)
                #endif
                try line.write(to: current, options: options)
            }
            writeError = nil
        } catch {
            writeError = error
        }
    }

    func export(at date: Date = Date()) async throws -> Export {
        try await withCheckedThrowingContinuation { continuation in
            queue.async {
                do {
                    for kind in Array(self.runs.keys) { self.flush(kind, at: date) }
                    if let error = self.writeError { throw error }
                    try self.verifyDirectory()
                    var data = Data(self.header(at: date).utf8)
                    let headerLength = data.count
                    for index in (0...2).reversed() {
                        let url = self.file(index)
                        guard try self.size(url) != nil else { continue }
                        data.append(try Data(contentsOf: url))
                    }
                    guard data.count > headerLength else { throw CocoaError(.fileReadNoSuchFile) }
                    // A single session may outlast the entire rolling window.
                    if data.range(of: self.startup) == nil {
                        data.insert(contentsOf: self.startup, at: headerLength)
                    }
                    let name = "Aurora-\(self.filenameStamp.string(from: date)).txt"
                    continuation.resume(returning: Export(filename: name, data: data))
                } catch {
                    continuation.resume(throwing: error)
                }
            }
        }
    }

    private func header(at date: Date) -> String {
        // Read only the hardware model identifier from utsname.
        var info = utsname()
        uname(&info)
        let machine = withUnsafeBytes(of: info.machine) {
            String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self)
        }
        #if targetEnvironment(simulator)
        let model = "Simulator"
        #else
        let model = machine.isEmpty ? "unknown" : machine
        #endif
        #if os(iOS)
        let platform = model.hasPrefix("iPad") ? "iPadOS" : "iOS"
        #else
        let platform = "macOS"
        #endif
        #if arch(arm64)
        let architecture = "arm64"
        #elseif arch(x86_64)
        let architecture = "x86_64"
        #else
        let architecture = "unknown"
        #endif
        let os = ProcessInfo.processInfo.operatingSystemVersion
        return """
        导出时间：\(timestamp.string(from: date))
        Aurora 版本：\(version)
        设备型号：\(model)
        系统版本：\(platform) \(os.majorVersion).\(os.minorVersion).\(os.patchVersion)
        架构：\(architecture)


        """
    }
}
