// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import CoreFoundation
import Foundation

public enum AuroraUpdateChecker {

    public static let latestReleaseURL = "https://raw.githubusercontent.com/blowingwind05/Aurora/main/updates/latest.json"
    static let mirrorURL = "https://cnb.cool/Aurora_CNB/Aurora/-/git/raw/main/updates/latest.json"
    public static let fallbackAppVersion = "0.8.5"
    public static let responseLimit = 1024 * 1024
    public static let timeoutSeconds: TimeInterval = 8.0

    public static let networkError = "无法连接更新源，请检查网络后重试。"
    public static let timeoutError = "检查更新超时，请重试。"
    public static let unknownCurrentVersion = "无法读取当前版本。"
    public static let invalidJsonError = "无法读取版本信息。"
    public static let noStableRelease = "更新源未返回可用的正式版本。"
    public static let notFoundRelease = "更新源未返回可用的正式版本（HTTP 404）。"
    public static let unrecognizedVersion = "无法识别正式版本号。"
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

        fileprivate var parts: [Int32] { [major, minor, patch, revision] }

        public static func < (lhs: AppVersion, rhs: AppVersion) -> Bool {
            aurora_version_compare(lhs.parts, rhs.parts) < 0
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
        var values: [Int32] = [0, 0, 0, 0]
        let length = text.utf8.count
        let valid = text.withCString { aurora_version_parse($0, length, false, &values) }
        guard valid else { return nil }
        return AppVersion(major: values[0], minor: values[1], patch: values[2], revision: values[3])
    }

    public static func releaseMessage(body: Data, current: AppVersion) -> String {
        parse(body, current: current).message
    }

    enum FeedSource: Sendable { case github, cnb }

    struct Check: Sendable {
        var source: FeedSource?
        let message: String
        let valid: Bool
        init(_ message: String, valid: Bool = false) {
            self.message = message
            self.valid = valid
        }
    }

    static func parse(_ body: Data, current: AppVersion) -> Check {
        let parsed: Any
        do {
            parsed = try JSONSerialization.jsonObject(with: body, options: [.fragmentsAllowed])
        } catch {
            return Check(invalidJsonError)
        }

        let object = parsed as? [String: Any]
        let tag = object?["tag_name"] as? String
        var values: [Int32] = [0, 0, 0, 0]
        let result = (tag ?? "").withCString { bytes in
            aurora_update_release(current.parts, flag(object?["draft"]), flag(object?["prerelease"]),
                                  tag == nil ? nil : bytes, tag?.utf8.count ?? 0, &values)
        }
        let latest = AppVersion(major: values[0], minor: values[1], patch: values[2], revision: values[3])
        switch result {
        case Int32(AURORA_UPDATE_INVALID_TAG):
            return Check(unrecognizedVersion)
        case Int32(AURORA_UPDATE_AVAILABLE):
            return Check("发现新版本 \(latest.displayString)。", valid: true)
        case Int32(AURORA_UPDATE_CURRENT):
            return Check(upToDate, valid: true)
        case Int32(AURORA_UPDATE_AHEAD):
            return Check("当前版本高于已发布的正式版本 \(latest.displayString)。", valid: true)
        default:
            return Check(noStableRelease)
        }
    }

    public static func evaluateHttpResponse(status: Int, body: Data, currentVersion: String) -> String {
        if status == 0 { return networkError }
        if status == 404 { return notFoundRelease }
        if status < 200 || status >= 300 { return "无法检查更新。更新源返回 HTTP \(status)。" }
        guard let current = parseVersion(currentVersion) else { return unknownCurrentVersion }
        return releaseMessage(body: body, current: current)
    }

    public static func checkLatestRelease(
        currentVersion: String = currentAppVersion(),
        endpoint: String = latestReleaseURL,
        timeout: TimeInterval = timeoutSeconds
    ) async -> String {
        guard let current = parseVersion(currentVersion) else { return unknownCurrentVersion }
        if endpoint != latestReleaseURL { return await fetch(endpoint, current, timeout).message }
        return await checkFeeds(current, timeout: timeout).message
    }

    static func checkForUpdate() async -> Check {
        guard let current = parseVersion(currentAppVersion()) else { return Check(unknownCurrentVersion) }
        return await checkFeeds(current, timeout: timeoutSeconds)
    }

    private static func checkFeeds(_ current: AppVersion, timeout: TimeInterval) async -> Check {
        await preferred(timeout: timeout) { await fetch($0, current, timeout) }
    }

    static func preferred(
        timeout: TimeInterval = timeoutSeconds,
        _ load: @escaping @Sendable (String) async -> Check
    ) async -> Check {
        guard timeout.isFinite, timeout > 0, !Task.isCancelled else { return Check(networkError) }
        let deadline = ContinuousClock.now + .seconds(timeout)
        return await withTaskGroup(of: Check?.self) { group in
            defer { group.cancelAll() }
            for endpoint in [latestReleaseURL, mirrorURL] {
                group.addTask {
                    var response = await load(endpoint)
                    if response.valid {
                        response.source = endpoint == mirrorURL ? .cnb : .github
                    }
                    return response
                }
            }
            // One deadline covers both requests, including body validation.
            group.addTask {
                try? await Task.sleep(until: deadline, clock: .continuous)
                return nil
            }
            var failures = 0
            for await response in group {
                guard let response, !Task.isCancelled, ContinuousClock.now < deadline else { break }
                if response.valid { return response }
                failures += 1
                if failures == 2 { break }
            }
            return Check(networkError)
        }
    }

    private static func session(mirror: Bool, timeout: TimeInterval) -> URLSession {
        let config = URLSessionConfiguration.ephemeral
        config.requestCachePolicy = .reloadIgnoringLocalCacheData
        config.urlCache = nil
        config.httpCookieStorage = nil
        config.httpShouldSetCookies = false
        config.timeoutIntervalForRequest = timeout
        config.timeoutIntervalForResource = timeout

        config.urlCredentialStorage = nil
        let delegate = RedirectDelegate(mirror: mirror)
        return URLSession(configuration: config, delegate: delegate, delegateQueue: nil)
    }

    private static func fetch(_ endpoint: String, _ current: AppVersion, _ timeout: TimeInterval) async -> Check {
        guard let url = URL(string: endpoint) else { return Check(networkError) }
        let mirror = endpoint == mirrorURL
        let session = session(mirror: mirror, timeout: timeout)
        defer { session.invalidateAndCancel() }

        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: timeout)
        request.httpMethod = "GET"
        request.httpShouldHandleCookies = false
        request.setValue(current.userAgent, forHTTPHeaderField: "User-Agent")
        request.setValue("application/json", forHTTPHeaderField: "Accept")
        request.setValue("identity", forHTTPHeaderField: "Accept-Encoding")

        return await withTaskCancellationHandler {
            guard !Task.isCancelled else { return Check(networkError) }
            do {
                let (asyncBytes, response) = try await session.bytes(for: request)
                guard let httpResponse = response as? HTTPURLResponse else {
                    return Check(networkError)
                }
                if httpResponse.expectedContentLength > Int64(responseLimit) {
                    return Check(networkError)
                }
                let status = httpResponse.statusCode
                if status == 404 { return Check(notFoundRelease) }
                if status < 200 || status >= 300 {
                    return Check("无法检查更新。更新源返回 HTTP \(status)。")
                }

                var body = Data()
                if httpResponse.expectedContentLength > 0 && httpResponse.expectedContentLength <= Int64(responseLimit) {
                    body.reserveCapacity(Int(httpResponse.expectedContentLength))
                }
                for try await byte in asyncBytes {
                    if Task.isCancelled || body.count >= responseLimit {
                        return Check(networkError)
                    }
                    body.append(byte)
                }
                return parse(body, current: current)
            } catch let error as URLError where error.code == .timedOut {
                return Check(timeoutError)
            } catch {
                return Check(networkError)
            }
        } onCancel: {
            session.invalidateAndCancel()
        }
    }

    private static func flag(_ value: Any?) -> Int32 {
        guard let number = value as? NSNumber,
              CFGetTypeID(number as CFTypeRef) == CFBooleanGetTypeID() else { return -1 }
        return number.boolValue ? 1 : 0
    }

    static func allowed(_ url: URL, mirror: Bool) -> Bool {
        guard url.scheme == "https", url.port == nil || url.port == 443,
              url.user == nil, url.password == nil, url.fragment == nil else { return false }
        return mirror && (url.host == "asset.cnb.cool" ||
            (url.host == "cnb.cool" && url.standardized.path.hasPrefix("/Aurora_CNB/Aurora/-/")))
    }

    // One session per request, with a serial delegate queue.
    private final class RedirectDelegate: NSObject, URLSessionTaskDelegate, @unchecked Sendable {
        let mirror: Bool
        var hops = 0
        init(mirror: Bool) {
            self.mirror = mirror
        }

        func urlSession(
            _ session: URLSession,
            task: URLSessionTask,
            willPerformHTTPRedirection response: HTTPURLResponse,
            newRequest request: URLRequest,
            completionHandler: @escaping (URLRequest?) -> Void
        ) {
            hops += 1
            guard hops <= 3, let url = request.url, AuroraUpdateChecker.allowed(url, mirror: mirror)
            else { completionHandler(nil); return }
            completionHandler(request)
        }
    }
}
