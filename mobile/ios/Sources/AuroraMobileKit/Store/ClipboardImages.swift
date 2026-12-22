// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

enum ClipboardImages {
    static func representation(_ types: [String]) -> String? {
        // Never fall through to an image preview of a file, rich text or a
        // concealed/transient item. Prefer a representation already in PNG.
        let allowed = ["public.png", "public.jpeg", "public.heic", "public.heif", "public.tiff"]
        guard types.allSatisfy(allowed.contains) else { return nil }
        return allowed.first(where: types.contains)
    }

    // Called off the main actor. Inspect metadata before asking ImageIO to
    // decode pixels. Incoming data must already be a single, complete PNG.
    static func png(_ data: Data, incoming: Bool) -> Data? {
        autoreleasepool {
            let options = [kCGImageSourceShouldCache: false] as CFDictionary
            guard !data.isEmpty, data.count <= Int(ACB_PNG_BYTES),
                  let source = CGImageSourceCreateWithData(data as CFData, options),
                  CGImageSourceGetCount(source) == 1,
                  let type = CGImageSourceGetType(source) as String?,
                  representation([type]) != nil,
                  let props = CGImageSourceCopyPropertiesAtIndex(source, 0, options) as? [CFString: Any],
                  let width = props[kCGImagePropertyPixelWidth] as? Int32,
                  let height = props[kCGImagePropertyPixelHeight] as? Int32,
                  acb_image_size(width, height),
                  CGImageSourceGetStatus(source) == .statusComplete else { return nil }
            if type == UTType.png.identifier {
                guard CGImageSourceCreateImageAtIndex(source, 0, options) != nil,
                      CGImageSourceGetStatusAtIndex(source, 0) == .statusComplete else { return nil }
                return data
            }
            guard !incoming else { return nil }
            let thumbnail: [CFString: Any] = [
                kCGImageSourceCreateThumbnailFromImageAlways: true,
                kCGImageSourceCreateThumbnailWithTransform: true,
                kCGImageSourceThumbnailMaxPixelSize: max(width, height)
            ]
            guard let image = CGImageSourceCreateThumbnailAtIndex(source, 0, thumbnail as CFDictionary),
                  image.width <= 16384, image.height <= 16384,
                  acb_image_size(Int32(image.width), Int32(image.height)) else { return nil }
            return encode(image)
        }
    }

    // Stop ImageIO at the wire limit even for incompressible 32 MP photos.
    private static func encode(_ image: CGImage) -> Data? {
        let output = NSMutableData()
        var callbacks = CGDataConsumerCallbacks(putBytes: { info, bytes, count in
            guard let info else { return 0 }
            let buffer = Unmanaged<NSMutableData>.fromOpaque(info).takeUnretainedValue()
            guard count <= Int(ACB_PNG_BYTES) - buffer.length else { return 0 }
            buffer.append(bytes, length: count)
            return count
        }, releaseConsumer: nil)
        return withExtendedLifetime(output) {
            guard let consumer = CGDataConsumer(info: Unmanaged.passUnretained(output).toOpaque(), callbacks: &callbacks),
                  let destination = CGImageDestinationCreateWithDataConsumer(consumer, UTType.png.identifier as CFString, 1, nil)
            else { return nil }
            CGImageDestinationAddImage(destination, image, nil)
            guard CGImageDestinationFinalize(destination) else { return nil }
            return output as Data
        }
    }
}

#if os(iOS)
import UIKit

extension PhonePasteboard {
    func readItem() -> ClipboardItem? {
        let board = UIPasteboard.general
        let before = revision
        guard board.numberOfItems == 1 else { return nil }
        let types = board.types
        guard revision == before else { return nil }
        if StreamClipboard.plainTypes(types) {
            guard let text = board.string, !text.isEmpty, text.utf16.count <= Int(ACB_MAX_BYTES),
                  AuroraAgentClient.validClipboard(text) else { return nil }
            return ClipboardItem(kind: Int32(ACB_TEXT), data: Data(text.utf8))
        }
        guard let type = ClipboardImages.representation(types), let data = board.data(forPasteboardType: type),
              data.count <= Int(ACB_PNG_BYTES) else { return nil }
        return ClipboardItem(kind: Int32(ACB_PNG), data: data)
    }

    func writePNG(_ data: Data) {
        UIPasteboard.general.setItems([["public.png": data]], options: [.localOnly: true])
    }
}
#endif
