// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import XCTest
@testable import AuroraMobileKit

final class ClipboardV3Tests: XCTestCase {
    private let id = "128355fe-868a-4605-803f-7f341d5df328"
    private let png = Data(base64Encoded: "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=")!

    private func notice(_ fields: [String: Any]) throws -> Data {
        var params = fields
        params["ok"] = true
        return try JSONSerialization.data(withJSONObject: [
            "jsonrpc": "2.0", "method": "clipboard.changed", "params": params
        ] as [String: Any])
    }

    func testSubscriptionAndNotification() throws {
        XCTAssertEqual(try ClipboardSubscription(ok: true, session: id).validated(), id)
        XCTAssertThrowsError(try ClipboardSubscription(ok: false, session: id).validated())
        XCTAssertThrowsError(try ClipboardSubscription(ok: true, session: "bad").validated())
        let changed = try ClipboardReply.notification(notice(["cancel": true, "pull": id]))
        try changed.validate()
        XCTAssertEqual(changed.pull, id)
        XCTAssertThrowsError(try ClipboardReply.notification(notice(["pull": "../"])).validate())
        for params in [#"{"ok":false}"#, "{}"] {
            let json = #"{"jsonrpc":"2.0","method":"clipboard.changed","params":\#(params)}"#
            XCTAssertThrowsError(try ClipboardReply.notification(Data(json.utf8)).validate())
        }
    }

    func testOffersUseUTF8SizesAndRejectFilesAndMalformedData() throws {
        let text = "新\n🌐"
        let item = ClipboardItem(kind: Int32(ACB_TEXT), data: Data(text.utf8))
        let offer = try XCTUnwrap(item.offer(id: id))
        XCTAssertEqual(offer["text"] as? String, text)
        XCTAssertEqual(offer["size"] as? Int, 8)
        XCTAssertEqual(try ClipboardReply.notification(notice(["offer": offer])).offer?.payload, .text(text))
        let image = try XCTUnwrap(ClipboardItem(kind: Int32(ACB_PNG), data: png).offer(id: id))
        XCTAssertEqual(Set(image.keys), ["id", "kind", "size"])
        XCTAssertEqual(try ClipboardReply.notification(notice(["offer": image])).offer?.payload, .png(png.count))
        let invalid: [[String: Any]] = [
            ["kind": "files", "size": 1, "entries": []],
            ["kind": "png", "size": 1, "text": ""],
            ["kind": "png", "size": Int(ACB_PNG_BYTES) + 1],
            ["kind": "text", "size": 1, "text": "🌐"],
            ["kind": "text", "size": 1, "text": "\0"],
            ["kind": "text", "size": 1]
        ]
        for var fields in invalid {
            fields["id"] = id
            XCTAssertEqual(try ClipboardReply.notification(notice(["offer": fields])).offer?.payload, .reject)
        }
    }

    func testRawTransferRequests() throws {
        let url = try XCTUnwrap(URL(string: "https://[::1]:43827/clipboard/\(id)"))
        let get = try ClipboardTransfer.request(url: url, session: id, upload: nil)
        XCTAssertEqual(get.httpMethod, "GET")
        XCTAssertNil(get.httpBody)
        XCTAssertEqual(get.value(forHTTPHeaderField: "X-Aurora-Session"), id)
        XCTAssertEqual(get.value(forHTTPHeaderField: "Connection"), "close")
        let put = try ClipboardTransfer.request(url: url, session: id, upload: png)
        XCTAssertEqual(put.httpMethod, "PUT")
        XCTAssertEqual(put.httpBody, png)
        XCTAssertEqual(put.value(forHTTPHeaderField: "Content-Length"), String(png.count))
        XCTAssertEqual(put.value(forHTTPHeaderField: "Content-Type"), "application/octet-stream")
        XCTAssertThrowsError(try ClipboardTransfer.request(url: url, session: "bad", upload: png))
    }

    func testReceiptRequiresMatchingAppliedID() throws {
        let success = #"{"ok":true,"applied":"\#(id)"}"#
        try ClipboardTransfer.validateReceipt(Data(success.utf8), id: id)
        XCTAssertThrowsError(try ClipboardTransfer.validateReceipt(Data(success.utf8), id: UUID().uuidString))
        for json in [#"{"ok":false}"#, #"{"ok":true}"#] {
            XCTAssertThrowsError(try ClipboardTransfer.validateReceipt(Data(json.utf8), id: id))
        }
    }

    @MainActor
    func testIdleSendsPingWithoutEmptySync() async throws {
        var frames = [Data]()
        let channel = ClipboardChannel(idleInterval: .milliseconds(20), current: { true }, revision: { 1 },
            apply: { _, _ in false }, send: { data, _ in frames.append(data) }, cancel: {},
            transfer: { _, _, _ in throw URLError(.unsupportedURL) })
        defer { channel.close() }
        XCTAssertTrue(frames.isEmpty)
        for _ in 0..<100 where frames.isEmpty { try await Task.sleep(for: .milliseconds(10)) }
        XCTAssertEqual(frames.count, 1)
        let object = try XCTUnwrap(JSONSerialization.jsonObject(with: XCTUnwrap(frames.first)) as? [String: Any])
        XCTAssertEqual(object["method"] as? String, "ping")
        let reply = #"{"jsonrpc":"2.0","id":3,"result":{"protocol":"AURORA/AGENT/1"}}"#
        try channel.receive(Data(reply.utf8), revision: 1)
        XCTAssertEqual(frames.count, 1)
    }

    func testImageBoundsPrivacyAndDecode() {
        XCTAssertTrue(acb_image_size(16384, 2048))
        XCTAssertFalse(acb_image_size(16384, 2049))
        XCTAssertFalse(acb_image_size(16385, 1))
        XCTAssertEqual(ClipboardImages.representation(["public.jpeg", "public.png"]), "public.png")
        for marker in ["public.file-url", "public.text", "org.nspasteboard.ConcealedType",
                       "org.nspasteboard.TransientType", "org.nspasteboard.AutoGeneratedType"] {
            XCTAssertNil(ClipboardImages.representation(["public.png", marker]))
        }
        XCTAssertEqual(ClipboardImages.png(png, incoming: true), png)
        XCTAssertNil(ClipboardImages.png(png.prefix(24), incoming: true))
    }

    @MainActor
    func testDownloadBeforeAppliedAndFilesRejected() async throws {
        var frames = [Data]()
        var pasted: Data?
        let bytes = png
        let channel = ClipboardChannel(current: { true }, revision: { 1 }, apply: { item, _ in
            pasted = item.data
            return true
        }, send: { data, _ in frames.append(data) }, cancel: {}, transfer: { _, size, upload in
            XCTAssertNil(upload)
            XCTAssertEqual(size, bytes.count)
            return bytes
        })
        defer { channel.close() }
        let image: [String: Any] = ["id": id, "kind": "png", "size": png.count]
        try channel.receive(notice(["offer": image]), revision: 1)
        XCTAssertTrue(frames.isEmpty)
        for _ in 0..<100 where frames.isEmpty { try await Task.sleep(for: .milliseconds(10)) }
        XCTAssertEqual(pasted, png)
        XCTAssertEqual(frames.count, 1)
        XCTAssertEqual(try params(frames.first)["applied"] as? String, id)
        let files: [String: Any] = ["id": id, "kind": "files", "size": 5]
        try channel.receive(notice(["offer": files]), revision: 1)
        XCTAssertEqual(try params(frames.last)["reject"] as? String, id)
    }

    private func params(_ frame: Data?) throws -> [String: Any] {
        let object = try XCTUnwrap(JSONSerialization.jsonObject(with: XCTUnwrap(frame)) as? [String: Any])
        XCTAssertEqual(object["method"] as? String, "clipboard.sync")
        return try XCTUnwrap(object["params"] as? [String: Any])
    }

    @MainActor
    func testUploadWaitsForPullAndDoesNotBlockNewCopy() async throws {
        var frames = [Data]()
        let started = expectation(description: "PUT")
        let cancelled = expectation(description: "PUT cancelled")
        let bytes = png
        let channel = ClipboardChannel(current: { true }, revision: { 1 }, apply: { _, _ in false },
            send: { data, _ in frames.append(data) }, cancel: {}, transfer: { _, _, upload in
                XCTAssertEqual(upload, bytes)
                started.fulfill()
                defer { cancelled.fulfill() }
                try await Task.sleep(for: .seconds(30))
                return Data()
            })
        defer { channel.close() }
        channel.publish(ClipboardItem(kind: Int32(ACB_PNG), data: png), revision: 1)
        for _ in 0..<100 where frames.isEmpty { try await Task.sleep(for: .milliseconds(10)) }
        let offer = try XCTUnwrap(params(frames.first)["offer"] as? [String: Any])
        XCTAssertEqual(Set(offer.keys), ["id", "kind", "size"])
        let copy = try XCTUnwrap(offer["id"] as? String)
        try channel.receive(notice(["pull": copy]), revision: 1)
        await fulfillment(of: [started], timeout: 2)
        channel.publish(ClipboardItem(kind: Int32(ACB_TEXT), data: Data("new".utf8)), revision: 1)
        let next = try XCTUnwrap(params(frames.last)["offer"] as? [String: Any])
        XCTAssertEqual(next["text"] as? String, "new")
        await fulfillment(of: [cancelled], timeout: 2)
    }
}
