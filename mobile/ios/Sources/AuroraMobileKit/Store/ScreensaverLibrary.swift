// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import CoreGraphics
import CryptoKit
import Foundation
import ImageIO
import UniformTypeIdentifiers

struct ScreensaverCrop: Codable, Equatable, Sendable {
    var scale = 1.0
    var x = 0.0
    var y = 0.0

    func rect(width: Int, height: Int) -> CGRect? {
        var r = [Int32](repeating: 0, count: 4)
        guard aurora_privacy_crop(Int32(width), Int32(height), scale, x, y, &r) else { return nil }
        return CGRect(x: Int(r[0]), y: Int(r[1]), width: Int(r[2]), height: Int(r[3]))
    }

    func clamped(aspect: Double) -> Self {
        let ratio = aspect / (16.0 / 9)
        let dx = (max(1, ratio) * scale - 1) / 2
        let dy = (max(1, 1 / ratio) * scale - 1) / 2
        return Self(scale: scale, x: min(dx, max(-dx, x)), y: min(dy, max(-dy, y)))
    }
}

struct ScreensaverPNG: Sendable {
    let bytes: Data
    let digest: String

    init?(_ data: Data) {
        guard (33...8 * 1024 * 1024).contains(data.count),
              data.starts(with: [137, 80, 78, 71, 13, 10, 26, 10]),
              data[24] == 8, data[25] == 2 else { return nil }
        bytes = data
        digest = SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
    }
}

// Immutable, app-owned originals. Only UUIDs from this directory reach file operations.
// Serialize decoding so the grid and multi-select picker cannot decode a batch of UHD images at once.
actor ScreensaverLibrary {
    static let shared = ScreensaverLibrary(
        root: URL.applicationSupportDirectory.appendingPathComponent("AuroraScreensavers"),
        cache: URL.cachesDirectory.appendingPathComponent("AuroraScreensavers"))
    private let root: URL
    private let cache: URL
    private let thumbnails = NSCache<NSString, CGImage>()

    init(root: URL, cache: URL) {
        self.root = root
        self.cache = cache
        thumbnails.totalCostLimit = 12 * 1024 * 1024
    }

    private var index: URL { root.appendingPathComponent("library.json") }

    private func identifiers() -> [UUID] {
        guard let data = try? Data(contentsOf: index),
              let ids = try? JSONDecoder().decode([UUID].self, from: data) else { return [] }
        return ids
    }

    private func original(_ id: UUID) -> URL { root.appendingPathComponent(id.uuidString) }

    func pictures() -> [WallpaperChoice] {
        identifiers().compactMap { id in
            guard FileManager.default.fileExists(atPath: original(id).path) else { return nil }
            return WallpaperChoice(id: id.uuidString, title: "自定义图片")
        }
    }

    func add(_ data: Data) throws -> WallpaperChoice {
        let id = UUID()
        guard let source = CGImageSourceCreateWithData(data as CFData, nil),
              let photo = decode(source, edge: 240) else { throw CocoaError(.fileReadCorruptFile) }
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        try data.write(to: original(id), options: .atomic)
        do {
            try JSONEncoder().encode([id] + identifiers()).write(to: index, options: .atomic)
        } catch {
            try? FileManager.default.removeItem(at: original(id))
            throw error
        }
        remember(photo, key: "\(id.uuidString)-240")
        return WallpaperChoice(id: id.uuidString, title: "自定义图片")
    }

    func remove(_ id: UUID) throws {
        let remaining = identifiers().filter { $0 != id }
        try FileManager.default.removeItem(at: original(id))
        try? FileManager.default.removeItem(at: cache.appendingPathComponent(id.uuidString))
        thumbnails.removeAllObjects()
        try JSONEncoder().encode(remaining).write(to: index, options: .atomic)
    }

    private func remember(_ image: CGImage, key: String) {
        thumbnails.setObject(image, forKey: key as NSString, cost: image.bytesPerRow * image.height)
    }

    private func decode(_ source: CGImageSource, edge: Int) -> CGImage? {
        let options: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceShouldCacheImmediately: true,
            kCGImageSourceThumbnailMaxPixelSize: edge
        ]
        return CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary)
    }

    func image(_ choice: WallpaperChoice, edge: Int) -> CGImage? {
        guard !Task.isCancelled else { return nil }
        let key = "\(choice.id)-\(edge)"
        if let data = choice.customImageData {
            guard let source = CGImageSourceCreateWithData(data as CFData, nil) else { return nil }
            return decode(source, edge: edge)
        }
        if let hit = thumbnails.object(forKey: key as NSString) { return hit }
        let url = choice.libraryID.map { original($0) } ?? Bundle.module.url(forResource: choice.id, withExtension: "webp")
        guard let url, let source = CGImageSourceCreateWithURL(url as CFURL, nil),
              let image = decode(source, edge: edge) else { return nil }
        if edge <= 1024 { remember(image, key: key) }
        return image
    }

    private struct CachedCrop: Codable {
        let framing: ScreensaverCrop
        let digest: String
        let png: Data
    }

    func upload(_ choice: WallpaperChoice) -> ScreensaverPNG? {
        guard choice.isCustom, !Task.isCancelled else { return nil }
        let file = choice.libraryID.flatMap { id -> URL? in
            guard choice.customImageData == nil, FileManager.default.fileExists(atPath: original(id).path) else { return nil }
            return cache.appendingPathComponent(id.uuidString)
        }
        if let file, let data = try? Data(contentsOf: file, options: .mappedIfSafe),
           let hit = try? PropertyListDecoder().decode(CachedCrop.self, from: data),
           hit.framing == choice.framing, let png = ScreensaverPNG(hit.png), png.digest == hit.digest {
            return png
        }
        guard let source = image(choice, edge: 4096),
              let rect = choice.framing.rect(width: source.width, height: source.height),
              let crop = source.cropping(to: rect), !Task.isCancelled else { return nil }
        // 2048 x 1152 RGB fits the 8 MiB limit even with noisy photographs.
        let units = max(1, min(128, crop.width / 16, crop.height / 9))
        let w = units * 16, h = units * 9
        let output = NSMutableData()
        guard let space = CGColorSpace(name: CGColorSpace.sRGB),
              let context = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: 0,
                                      space: space, bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue),
              let destination = CGImageDestinationCreateWithData(output, UTType.png.identifier as CFString, 1, nil)
        else { return nil }
        let bounds = CGRect(x: 0, y: 0, width: w, height: h)
        context.fill(bounds)
        context.interpolationQuality = .high
        context.draw(crop, in: bounds)
        guard let rgb = context.makeImage() else { return nil }
        CGImageDestinationAddImage(destination, rgb, nil)
        guard CGImageDestinationFinalize(destination), let png = ScreensaverPNG(output as Data) else { return nil }
        if let file {
            let entry = CachedCrop(framing: choice.framing, digest: png.digest, png: png.bytes)
            try? FileManager.default.createDirectory(at: cache, withIntermediateDirectories: true)
            try? PropertyListEncoder().encode(entry).write(to: file, options: .atomic)
        }
        return png
    }
}
