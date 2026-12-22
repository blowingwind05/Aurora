// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import Foundation

func clipboardUUID(_ value: String) -> Bool {
    value.utf8.count == 36 && UUID(uuidString: value) != nil
}

struct ClipboardSubscription: Decodable {
    let ok: Bool
    let session: String

    func validated() throws -> String {
        guard ok, clipboardUUID(session) else { throw URLError(.badServerResponse) }
        return session
    }
}

struct ClipboardReply: Decodable {
    struct Offer: Decodable {
        let id, kind: String
        let size: Int
        let text: String?
        private let inline: String?

        enum Payload: Equatable {
            case text(String), png(Int), reject
        }

        var payload: Payload {
            let code = kind == "text" ? Int32(ACB_TEXT) : kind == "png" ? Int32(ACB_PNG) : 0
            guard inline == nil, acb_valid_offer(code, Int64(size), Int64(text?.utf8.count ?? -1))
            else { return .reject }
            switch kind {
            case "text":
                guard let text, AuroraAgentClient.validClipboard(text) else { return .reject }
                return .text(text)
            case "png":
                return .png(size)
            default: return .reject
            }
        }
    }

    let ok: Bool
    let cancel: Bool?
    let offer: Offer?
    let reject, pull, applied: String?

    func validate() throws {
        guard ok, [offer?.id, reject, pull, applied].compactMap({ $0 }).allSatisfy(clipboardUUID)
        else { throw URLError(.badServerResponse) }
    }

    static func notification(_ data: Data) throws -> Self {
        struct Change: Decodable {
            let jsonrpc, method: String
            let params: ClipboardReply
            enum Key: String, CodingKey { case id, result, error }
            init(from decoder: Decoder) throws {
                let fields = try decoder.container(keyedBy: Key.self)
                guard !fields.contains(.id), !fields.contains(.result), !fields.contains(.error)
                else { throw URLError(.badServerResponse) }
                enum Body: String, CodingKey { case jsonrpc, method, params }
                let body = try decoder.container(keyedBy: Body.self)
                jsonrpc = try body.decode(String.self, forKey: .jsonrpc)
                method = try body.decode(String.self, forKey: .method)
                params = try body.decode(ClipboardReply.self, forKey: .params)
            }
        }
        let notice = try JSONDecoder().decode(Change.self, from: data)
        guard notice.jsonrpc == "2.0", notice.method == "clipboard.changed"
        else { throw URLError(.badServerResponse) }
        return notice.params
    }
}

struct ClipboardItem: Sendable {
    let kind: Int32
    let data: Data

    func offer(id: String) -> [String: Any]? {
        let text = kind == Int32(ACB_TEXT) ? String(data: data, encoding: .utf8) : nil
        guard clipboardUUID(id), acb_valid_offer(kind, Int64(data.count), Int64(text?.utf8.count ?? -1))
        else { return nil }
        if let text {
            guard AuroraAgentClient.validClipboard(text) else { return nil }
            return ["id": id, "kind": "text", "size": data.count, "text": text]
        }
        return ["id": id, "kind": "png", "size": data.count]
    }
}
