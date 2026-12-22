// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import AuroraCoreC
import ImageIO
import UniformTypeIdentifiers

extension AuroraProtocolService {
    static func bitrateRequest(for device: AuroraDevice, query: String) async -> Data? {
        guard !Task.isCancelled, let host = device.lanAddress ?? device.tailscaleAddress,
              let certificate = device.certSha256Hex else { return nil }
        return await sendPinnedControl(host: host, certSha256Hex: certificate,
                                       path: "aurora-video-bitrate-v2", query: query)
    }

    static func updateBitrate(for device: AuroraDevice, target: Int) async -> Int? {
        guard let status = await bitrateRequest(for: device, query: "action=status") else { return nil }
        return await writeBitrate(status: status, target: target) {
            await bitrateRequest(for: device, query: $0)
        }
    }

    // Even an already matching status must be fenced by a confirmed write:
    // an earlier adaptive request may still be in flight at the host.
    static func restoreCeiling(_ ceiling: Int, request: (String) async -> Data?) async -> Bool {
        guard !Task.isCancelled, let status = await request("action=status"), !Task.isCancelled else { return false }
        let confirmed = await writeBitrate(status: status, target: ceiling, exact: true, request: request)
        return !Task.isCancelled && confirmed == ceiling
    }

    static func adaptiveTarget(status: Data?, ceiling: Int) -> Int32 {
        let limit = Int32(clamping: ceiling)
        guard let status else { return aurora_ml_adaptive_target(nil, 0, limit) }
        return status.withUnsafeBytes { (bytes: UnsafeRawBufferPointer) in
            aurora_ml_adaptive_target(bytes.bindMemory(to: CChar.self).baseAddress, bytes.count, limit)
        }
    }

    // Only the raw status survives a tick. A write consumes its revision even on timeout.
    static func adaptiveTick(status: Data?, target: Int32, request: (String) async -> Data?) async -> Data? {
        guard !Task.isCancelled else { return nil }
        if target == -1 {
            let reply = await request("action=status")
            return Task.isCancelled ? nil : reply
        }
        guard target > 0, let status else { return status }
        _ = await writeBitrate(status: status, target: Int(target), request: request)
        return nil
    }

    private static func writeBitrate(status: Data, target: Int, exact: Bool = false, request: (String) async -> Data?) async -> Int? {
        guard !Task.isCancelled else { return nil }
        var query = [CChar](repeating: 0, count: Int(AURORA_BITRATE_QUERY_BYTES))
        let capacity = query.count
        let rate = Int32(clamping: target)
        let planned = status.withUnsafeBytes { (before: UnsafeRawBufferPointer) in
            aurora_bitrate_plan(before.bindMemory(to: CChar.self).baseAddress, before.count, rate, &query, capacity)
        }
        guard planned > 0, !exact || Int(planned) == target else { return nil }
        var attempt: Int32 = 0
        while !Task.isCancelled {
            let reply = await request(attempt == 0 ? String(cString: query) : "action=status")
            guard !Task.isCancelled else { return nil }
            let result = status.withUnsafeBytes { (before: UnsafeRawBufferPointer) -> Int32 in
                let first = before.bindMemory(to: CChar.self).baseAddress
                guard let reply else {
                    return aurora_bitrate_reconcile(first, before.count, rate, nil, 0, attempt)
                }
                return reply.withUnsafeBytes { (after: UnsafeRawBufferPointer) in
                    aurora_bitrate_reconcile(first, before.count, rate,
                        after.bindMemory(to: CChar.self).baseAddress, after.count, attempt)
                }
            }
            if result >= 0 { return result > 0 ? Int(result) : nil }
            do { try await Task.sleep(nanoseconds: UInt64(-result) * 1_000_000) } catch { return nil }
            attempt += 1
        }
        return nil
    }

    static func saveAppearance(_ choice: WallpaperChoice, for device: AuroraDevice) async -> Int32 {
        guard let host = device.lanAddress ?? device.tailscaleAddress, let certificate = device.certSha256Hex else {
            return Int32(AURORA_PRIVACY_UNCONFIRMED)
        }
        let reset = choice == .auroraDefault
        let png = reset ? nil : choice.privacyPNG()
        guard reset || png != nil else { return Int32(AURORA_PRIVACY_IMAGE_FAILED) }
        return await privacyRequest(host: host, certificate: certificate,
                                    action: Int32(AURORA_PRIVACY_WRITE_IMAGE), png: png)
    }
}

extension WallpaperChoice {
    func privacyPNG() -> Data? {
        let source: CGImageSource?
        if let data = customImageData {
            source = CGImageSourceCreateWithData(data as CFData, nil)
        } else if let url = Bundle.module.url(forResource: id, withExtension: "webp") {
            source = CGImageSourceCreateWithURL(url as CFURL, nil)
        } else { return nil }
        guard let source else { return nil }
        let options: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceThumbnailMaxPixelSize: 2048
        ]
        let data = NSMutableData()
        guard let image = CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary),
              let destination = CGImageDestinationCreateWithData(data, UTType.png.identifier as CFString, 1, nil)
              else { return nil }
        CGImageDestinationAddImage(destination, image, nil)
        guard CGImageDestinationFinalize(destination), data.length <= 8 * 1024 * 1024 else { return nil }
        return data as Data
    }
}
