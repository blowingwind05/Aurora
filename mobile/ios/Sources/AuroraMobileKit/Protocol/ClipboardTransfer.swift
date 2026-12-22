// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import Foundation

// Each transfer gets a new mTLS connection and (on tsnet) an independent lease.
// Keep image bytes in memory and bound them before and during delivery.
final class ClipboardTransfer: NSObject, URLSessionDataDelegate, @unchecked Sendable {
    private let auth: AuroraProtocolService
    private let expected: Int?
    private let url: URL
    private var body = Data()
    private let result = AsyncThrowingStream<Data, Error>.makeStream()

    private init(auth: AuroraProtocolService, expected: Int?, url: URL) {
        self.auth = auth
        self.expected = expected
        self.url = url
    }

    static func request(url: URL, session: String, upload: Data?) throws -> URLRequest {
        guard clipboardUUID(session), clipboardUUID(url.lastPathComponent), url.scheme == "https",
              url.path == "/clipboard/" + url.lastPathComponent else { throw URLError(.badURL) }
        var request = URLRequest(url: url, timeoutInterval: 8)
        request.httpMethod = upload == nil ? "GET" : "PUT"
        request.setValue(session, forHTTPHeaderField: "X-Aurora-Session")
        request.setValue("close", forHTTPHeaderField: "Connection")
        request.setValue("identity", forHTTPHeaderField: "Accept-Encoding")
        if let upload {
            request.setValue("application/octet-stream", forHTTPHeaderField: "Content-Type")
            request.setValue(String(upload.count), forHTTPHeaderField: "Content-Length")
            request.httpBody = upload
        }
        return request
    }

    static func run(_ target: StreamClipboardTarget, session: String, id: String,
                    size: Int, upload: Data? = nil) async throws -> Data {
        try Task.checkCancellation()
        guard clipboardUUID(id), clipboardUUID(session), (1...Int(ACB_PNG_BYTES)).contains(size),
              upload == nil || upload?.count == size,
              let pin = AuroraHostPin(target.pin),
              let identity = try? AuroraClientIdentity.loadOrCreate().identity,
              let route = AuroraTLSRoute.open(host: target.host, port: AuroraAgentClient.DEFAULT_PORT)
        else { throw URLError(.badURL) }
        defer { route.close() }
        let host = route.host.contains(":") ? "[\(route.host)]" : route.host
        guard let url = URL(string: "https://\(host):\(route.port)/clipboard/\(id)") else {
            throw URLError(.badURL)
        }
        let request = try Self.request(url: url, session: session, upload: upload)
        let auth = AuroraProtocolService(pin: pin, identity: identity, endpoint: route)
        let delegate = ClipboardTransfer(auth: auth, expected: upload == nil ? size : nil, url: url)
        let client = URLSession(configuration: AuroraProtocolService.pinnedConfiguration(120),
                                delegate: delegate, delegateQueue: nil)
        defer { client.invalidateAndCancel() }
        try Task.checkCancellation()
        let task = client.dataTask(with: request)
        let result: Data = try await withTaskCancellationHandler {
            try Task.checkCancellation()
            task.resume()
            for try await data in delegate.result.stream { return data }
            throw URLError(.networkConnectionLost)
        } onCancel: { task.cancel() }
        try Task.checkCancellation()
        if upload != nil { try validateReceipt(result, id: id) }
        return result
    }

    static func validateReceipt(_ data: Data, id: String) throws {
        struct Receipt: Decodable { let ok: Bool; let applied: String? }
        let receipt = try JSONDecoder().decode(Receipt.self, from: data)
        guard receipt.ok, receipt.applied == id else { throw URLError(.badServerResponse) }
    }

    func urlSession(_ session: URLSession, didReceive challenge: URLAuthenticationChallenge,
                    completionHandler: @escaping (URLSession.AuthChallengeDisposition, URLCredential?) -> Void) {
        auth.urlSession(session, didReceive: challenge, completionHandler: completionHandler)
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                    newRequest request: URLRequest, completionHandler: @escaping (URLRequest?) -> Void) {
        completionHandler(nil)
    }

    func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive response: URLResponse,
                    completionHandler: @escaping (URLSession.ResponseDisposition) -> Void) {
        guard auth.authenticated, response.url == url, let http = response as? HTTPURLResponse,
              http.statusCode == 200, http.mimeType == (expected == nil ? "application/json" : "application/octet-stream"),
              (http.value(forHTTPHeaderField: "Content-Encoding") ?? "identity").lowercased() == "identity",
              http.expectedContentLength <= Int64(expected ?? 65536),
              expected == nil || (http.value(forHTTPHeaderField: "Content-Length").flatMap(Int.init) == expected
                && http.expectedContentLength == Int64(expected ?? 0)) else {
            completionHandler(.cancel)
            return
        }
        completionHandler(.allow)
    }

    func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive data: Data) {
        guard data.count <= (expected ?? 65536) - body.count else { dataTask.cancel(); return }
        body.append(data)
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
        if let error { result.continuation.finish(throwing: error) }
        else if body.isEmpty || (expected != nil && body.count != expected) {
            result.continuation.finish(throwing: URLError(.badServerResponse))
        } else {
            result.continuation.yield(body)
            result.continuation.finish()
        }
    }
}
