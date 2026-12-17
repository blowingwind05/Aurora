// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import ImageIO
import UniformTypeIdentifiers

extension AuroraProtocolService {
    static func updateBitrate(for device: AuroraDevice, target: Int) async -> Int? {
        guard let host = device.lanAddress ?? device.tailscaleAddress, let certificate = device.certSha256Hex else { return nil }
        func request(_ query: String) async -> [String]? {
            guard let data = await sendPinnedControl(host: host, certSha256Hex: certificate,
                                                     path: "aurora-video-bitrate-v2", query: query),
                  data.count <= 96, let text = String(data: data, encoding: .utf8) else { return nil }
            let parts = text.trimmingCharacters(in: .newlines).components(separatedBy: " ")
            return parts.count == 6 ? parts : nil
        }
        guard let status = await request("action=status"), status[0] == "status",
              status[1].utf8.count == 32, status[1].utf8.allSatisfy({ (48...57).contains($0) || (97...102).contains($0) }),
              let revision = UInt32(status[5]), revision < UInt32.max,
              let maximum = Int(status[4]), (500...150_000).contains(maximum), !Task.isCancelled else { return nil }
        let kbps = min(maximum, max(500, target))
        let query = "action=set&session=\(status[1])&revision=\(revision)&kbps=\(kbps)"
        guard let reply = await request(query), reply[0] == "applied", reply[1] == status[1],
              reply[2] == String(kbps), reply[5] == String(revision + 1) else { return nil }
        return kbps
    }

    static func saveAppearance(_ choice: WallpaperChoice, for device: AuroraDevice) async -> Bool {
        guard let host = device.lanAddress ?? device.tailscaleAddress, let certificate = device.certSha256Hex else { return false }
        let reset = choice == .auroraDefault
        let png = reset ? nil : choice.privacyPNG()
        guard reset || png != nil else { return false }
        let reply = await sendPinnedControl(host: host, certSha256Hex: certificate,
            path: "aurora-privacy-appearance", query: reset ? "action=reset" : "action=save",
            body: png, contentType: reset ? nil : "image/png", timeoutSeconds: 10)
        return reply != nil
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
