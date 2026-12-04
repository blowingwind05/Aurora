// SPDX-License-Identifier: GPL-3.0-only
import CoreFoundation
import Foundation

/// GitHub Releases update checker aligned with desktop's `AuroraMore.cpp`:
/// - Queries `https://api.github.com/repos/blowingwind05/Aurora/releases/latest`
/// - Enforces 1 MiB response ceiling, 8 s total deadline, no automatic redirects, no cookies
/// - Validates strict JSON schema (`draft == false`, `prerelease == false`, string `tag_name`)
public enum AuroraUpdateChecker {

    public static let latestReleaseURL = "https://api.github.com/repos/blowingwind05/Aurora/releases/latest"
    public static let fallbackAppVersion = "0.8.0"
    public static let responseLimit = 1024 * 1024
    public static let timeoutSeconds: TimeInterval = 8.0

    public static let networkError = "无法连接 GitHub，请检查网络后重试。"
    public static let timeoutError = "检查更新超时，请重试。"
    public static let unknownCurrentVersion = "无法读取当前版本。"
    public static let invalidJsonError = "无法读取 GitHub 的版本信息。"
    public static let noStableRelease = "GitHub 未返回可用的正式版本。"
    public static let notFoundRelease = "GitHub 未返回可用的正式版本（HTTP 404）。"
    public static let unrecognizedVersion = "无法识别 GitHub 的正式版本号。"
    public static let upToDate = "当前已是最新版本"

    public struct AppVersion: Comparable, Equatable, Sendable {
        public let major: Int32
        public let minor: Int32
        public let patch: Int32
        public let revision: Int32

        public init(major: Int32, minor: Int32, patch: Int32, revision: Int32 = 0) {
            self.major = major
            self.minor = minor
            self.patch = patch
            self.revision = revision
        }

        public static func < (lhs: AppVersion, rhs: AppVersion) -> Bool {
            if lhs.major != rhs.major { return lhs.major < rhs.major }
            if lhs.minor != rhs.minor { return lhs.minor < rhs.minor }
            if lhs.patch != rhs.patch { return lhs.patch < rhs.patch }
            return lhs.revision < rhs.revision
        }

        public var displayString: String {
            revision > 0 ? "\(major).\(minor).\(patch).\(revision)" : "\(major).\(minor).\(patch)"
        }

        public var userAgent: String {
            "Aurora/\(major).\(minor).\(patch).\(revision)"
        }
    }

    public static func currentAppVersion(bundle: Bundle = .main) -> String {
        if let raw = bundle.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String {
            let trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
            if !trimmed.isEmpty {
                return trimmed
            }
        }
        return fallbackAppVersion
    }

    public static func parseVersion(_ text: String) -> AppVersion? {
        let parts = text.split(separator: ".", omittingEmptySubsequences: false)
        guard parts.count >= 2 && parts.count <= 4 else { return nil }
        var values: [Int32] = [0, 0, 0, 0]
        for (index, part) in parts.enumerated() {
            guard let parsed = parseComponent(part) else { return nil }
            values[index] = parsed
        }
        return AppVersion(major: values[0], minor: values[1], patch: values[2], revision: values[3])
    }

    public static func releaseMessage(body: Data, current: AppVersion) -> String {
        let parsed: Any
        do {
            parsed = try JSONSerialization.jsonObject(with: body, options: [.fragmentsAllowed])
        } catch {
            return invalidJsonError
        }

        guard let object = parsed as? [String: Any],
              isStrictFalse(object["draft"]),
              isStrictFalse(object["prerelease"]),
              let rawTag = object["tag_name"] as? String else {
            return noStableRelease
        }

        var tag = rawTag.trimmingCharacters(in: .whitespacesAndNewlines)
        if tag.first == "v" || tag.first == "V" {
            tag.removeFirst()
        }
        guard let latest = parseVersion(tag) else {
            return unrecognizedVersion
        }
        if latest > current {
            return "发现新版本 \(latest.displayString)。"
        }
        if latest == current {
            return upToDate
        }
        return "当前版本高于已发布的正式版本 \(latest.displayString)。"
    }

    public static func evaluateHttpResponse(status: Int, body: Data, currentVersion: String) -> String {
        if status == 0 { return networkError }
        if status == 404 { return notFoundRelease }
        if status < 200 || status >= 300 { return "无法检查更新。GitHub 返回 HTTP \(status)。" }
        guard let current = parseVersion(currentVersion) else { return unknownCurrentVersion }
        return releaseMessage(body: body, current: current)
    }

    public static func checkLatestRelease(
        currentVersion: String = currentAppVersion(),
        endpoint: String = latestReleaseURL,
        timeout: TimeInterval = timeoutSeconds
    ) async -> String {
        guard let current = parseVersion(currentVersion) else {
            return unknownCurrentVersion
        }
        guard let url = URL(string: endpoint) else {
            return networkError
        }

        let config = URLSessionConfiguration.ephemeral
        config.requestCachePolicy = .reloadIgnoringLocalCacheData
        config.urlCache = nil
        config.httpCookieStorage = nil
        config.httpShouldSetCookies = false
        config.timeoutIntervalForRequest = timeout
        config.timeoutIntervalForResource = timeout

        let delegate = NoRedirectDelegate()
        let session = URLSession(configuration: config, delegate: delegate, delegateQueue: nil)
        defer { session.invalidateAndCancel() }

        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: timeout)
        request.httpMethod = "GET"
        request.httpShouldHandleCookies = false
        request.setValue(current.userAgent, forHTTPHeaderField: "User-Agent")
        request.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        request.setValue("2022-11-28", forHTTPHeaderField: "X-GitHub-Api-Version")
        request.setValue("identity", forHTTPHeaderField: "Accept-Encoding")

        do {
            let (asyncBytes, response) = try await session.bytes(for: request)
            guard let httpResponse = response as? HTTPURLResponse else {
                return networkError
            }
            if httpResponse.expectedContentLength > Int64(responseLimit) {
                return networkError
            }
            let status = httpResponse.statusCode
            if status == 404 { return notFoundRelease }
            if status < 200 || status >= 300 {
                return "无法检查更新。GitHub 返回 HTTP \(status)。"
            }

            var body = Data()
            if httpResponse.expectedContentLength > 0 && httpResponse.expectedContentLength <= Int64(responseLimit) {
                body.reserveCapacity(Int(httpResponse.expectedContentLength))
            }
            for try await byte in asyncBytes {
                if body.count >= responseLimit {
                    return networkError
                }
                body.append(byte)
            }
            return releaseMessage(body: body, current: current)
        } catch let error as URLError where error.code == .timedOut {
            return timeoutError
        } catch {
            return networkError
        }
    }

    private static func isAsciiSpace(_ scalar: UnicodeScalar) -> Bool {
        let v = scalar.value
        return (v >= 0x09 && v <= 0x0d) || v == 0x20
    }

    private static func parseComponent(_ part: Substring) -> Int32? {
        let scalars = Array(part.unicodeScalars)
        var i = 0
        while i < scalars.count && isAsciiSpace(scalars[i]) { i += 1 }
        guard i < scalars.count else { return nil }

        var sign: Int64 = 1
        if scalars[i] == "+" {
            i += 1
        } else if scalars[i] == "-" {
            sign = -1
            i += 1
        }

        let digitStart = i
        var acc: Int64 = 0
        while i < scalars.count {
            let v = scalars[i].value
            if v >= 0x30 && v <= 0x39 {
                acc = acc * 10 + Int64(v - 0x30)
                if acc > Int64(Int32.max) + 1 { return nil }
                i += 1
            } else {
                break
            }
        }
        guard i > digitStart else { return nil }

        while i < scalars.count && isAsciiSpace(scalars[i]) { i += 1 }
        while i < scalars.count && scalars[i].value == 0 { i += 1 }
        guard i == scalars.count else { return nil }

        let signed = sign * acc
        guard signed >= 0 && signed <= Int64(Int32.max) else { return nil }
        return Int32(signed)
    }

    private static func isStrictFalse(_ value: Any?) -> Bool {
        guard let number = value as? NSNumber else { return false }
        guard CFGetTypeID(number as CFTypeRef) == CFBooleanGetTypeID() else { return false }
        return !number.boolValue
    }

    private final class NoRedirectDelegate: NSObject, URLSessionTaskDelegate, @unchecked Sendable {
        func urlSession(
            _ session: URLSession,
            task: URLSessionTask,
            willPerformHTTPRedirection response: HTTPURLResponse,
            newRequest request: URLRequest,
            completionHandler: @escaping (URLRequest?) -> Void
        ) {
            completionHandler(nil)
        }
    }
}
