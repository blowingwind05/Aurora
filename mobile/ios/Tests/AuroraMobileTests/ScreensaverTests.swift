// SPDX-License-Identifier: GPL-3.0-only
import XCTest
import AuroraCoreC
import CryptoKit
import ImageIO
import UniformTypeIdentifiers
@testable import AuroraMobileKit

final class ScreensaverTests: XCTestCase {
    func testPresetsNeverSendArtwork() async {
        for (offset, choice) in WallpaperChoice.screensavers.enumerated() {
            var calls = 0
            let result = await AuroraProtocolService.saveAppearance(choice, lastDigest: "unused") { request in
                calls += 1
                XCTAssertEqual(request.query, "action=preset&id=\(offset + 1)")
                XCTAssertNil(request.png)
                XCTAssertNil(request.digest)
                return (204, Data(), "live-update")
            }
            XCTAssertEqual(calls, 1)
            XCTAssertEqual(result.receipt, Int32(AURORA_PRIVACY_SAVED_LIVE))
            XCTAssertNil(result.uploaded)
        }
        let invalid = await AuroraProtocolService.saveAppearance(WallpaperChoice.builtInPresets[0], lastDigest: nil) { _ in
            XCTFail("A device wallpaper is not a privacy preset")
            return nil
        }
        XCTAssertEqual(invalid.receipt, Int32(AURORA_PRIVACY_IMAGE_FAILED))
    }

    func testCrop() {
        XCTAssertEqual(ScreensaverCrop().rect(width: 1600, height: 1200),
                       CGRect(x: 0, y: 150, width: 1600, height: 900))
        let crop = ScreensaverCrop(scale: 2, x: 2, y: -2).clamped(aspect: 16.0 / 9)
        XCTAssertEqual(crop.rect(width: 1600, height: 900), CGRect(x: 0, y: 450, width: 800, height: 450))
        XCTAssertNil(ScreensaverCrop(scale: 4).rect(width: 1600, height: 900))
    }

    func testPersistenceRequiresSuccessAndScopesDigestToHostAndCertificate() throws {
        let suite = UUID().uuidString
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        let a = ScreensaverPreferences(host: "a", defaults: defaults)
        let b = ScreensaverPreferences(host: "b", defaults: defaults)
        var choice = WallpaperChoice(id: UUID().uuidString, title: "自定义图片")
        choice.framing = ScreensaverCrop(scale: 2, x: 0.3, y: -0.1)
        XCTAssertFalse(a.commit(choice, receipt: Int32(AURORA_PRIVACY_IMAGE_FAILED), certificate: "AB", uploaded: "bad"))
        XCTAssertNil(a.lastDigest("ab"))
        XCTAssertEqual(a.selection, WallpaperChoice.screensavers[0])
        XCTAssertTrue(a.commit(choice, receipt: Int32(AURORA_PRIVACY_SAVED), certificate: "AB", uploaded: "ok"))
        XCTAssertEqual(a.selection, choice)
        XCTAssertEqual(b.selection, WallpaperChoice.screensavers[0])
        XCTAssertNil(b.lastDigest("ab"))
        XCTAssertNil(a.lastDigest("cd"))
        XCTAssertTrue(a.commit(WallpaperChoice.screensavers[1], receipt: Int32(AURORA_PRIVACY_SAVED_LIVE),
                               certificate: "ab", uploaded: nil))
        XCTAssertEqual(a.lastDigest("ab"), "ok")
        XCTAssertEqual(a.framing(for: choice.id), choice.framing)
    }

    private func transparentPhoto() throws -> Data {
        let context = try XCTUnwrap(CGContext(data: nil, width: 2400, height: 1350, bitsPerComponent: 8,
            bytesPerRow: 0, space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue))
        context.clear(CGRect(x: 0, y: 0, width: 2400, height: 1350))
        let png = NSMutableData()
        let writer = try XCTUnwrap(CGImageDestinationCreateWithData(png, UTType.png.identifier as CFString, 1, nil))
        CGImageDestinationAddImage(writer, try XCTUnwrap(context.makeImage()), nil)
        XCTAssertTrue(CGImageDestinationFinalize(writer))
        return png as Data
    }

    func testLibraryAndCacheMissReplayExactUpload() async throws {
        let base = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: base) }
        func open() -> ScreensaverLibrary {
            ScreensaverLibrary(root: base.appendingPathComponent("originals"), cache: base.appendingPathComponent("cache"))
        }
        let library = open()
        let photo = try await library.add(transparentPhoto())
        let restored = await open().pictures()
        XCTAssertEqual(restored, [photo])
        var requests: [AppearanceRequest] = []
        let saved = await AuroraProtocolService.saveAppearance(photo, lastDigest: nil, library: library) {
            requests.append($0)
            return (204, Data(), nil)
        }
        let upload = try XCTUnwrap(requests.first)
        XCTAssertEqual(upload.query, "action=save")
        let bytes = try XCTUnwrap(upload.png)
        XCTAssertLessThanOrEqual(bytes.count, 8 * 1024 * 1024)
        XCTAssertEqual(bytes[24], 8)
        XCTAssertEqual(bytes[25], 2)
        let source = try XCTUnwrap(CGImageSourceCreateWithData(bytes as CFData, nil))
        let image = try XCTUnwrap(CGImageSourceCreateImageAtIndex(source, 0, nil))
        XCTAssertEqual(image.width, 2048)
        XCTAssertEqual(image.height, 1152)
        let hash = SHA256.hash(data: bytes).map { String(format: "%02x", $0) }.joined()
        XCTAssertEqual(upload.digest, hash)
        XCTAssertEqual(saved.uploaded, hash)

        for status in [204, 409, 500] {
            requests = []
            let result = await AuroraProtocolService.saveAppearance(photo, lastDigest: hash, library: open()) {
                requests.append($0)
                return (requests.count == 1 ? status : 204, Data(), nil)
            }
            let cached = try XCTUnwrap(requests.first)
            XCTAssertEqual(cached.query, "action=cached&sha256=\(hash)")
            XCTAssertNil(cached.png)
            XCTAssertNil(cached.digest)
            XCTAssertEqual(requests.count, status == 409 ? 2 : 1)
            XCTAssertEqual(result.receipt, status == 500 ? Int32(AURORA_PRIVACY_IMAGE_FAILED) : Int32(AURORA_PRIVACY_SAVED))
            if status == 409 {
                XCTAssertEqual(requests.last?.query, "action=save")
                XCTAssertEqual(requests.last?.png, bytes)
                XCTAssertEqual(requests.last?.digest, hash)
            }
        }
        var zoomed = photo
        zoomed.framing.scale = 2
        let changed = await library.upload(zoomed)
        XCTAssertNotEqual(changed?.digest, hash)
        let id = try XCTUnwrap(photo.libraryID)
        try await library.remove(id)
        let remaining = await open().pictures()
        XCTAssertTrue(remaining.isEmpty)
        let removed = await library.upload(photo)
        XCTAssertNil(removed)
    }
}
