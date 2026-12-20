// SPDX-License-Identifier: GPL-3.0-only
// Compile the same full-color mark used by About into an opaque, unmasked iOS icon.
import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

let source = URL(fileURLWithPath: CommandLine.arguments[1])
let catalog = URL(fileURLWithPath: CommandLine.arguments[2], isDirectory: true)
let icons = catalog.appendingPathComponent("AppIcon.appiconset", isDirectory: true)
try FileManager.default.createDirectory(at: icons, withIntermediateDirectories: true)
let output = icons.appendingPathComponent("Aurora.png")
let size = 1024
guard let input = CGImageSourceCreateWithURL(source as CFURL, nil),
      let logo = CGImageSourceCreateImageAtIndex(input, 0, nil),
      let space = CGColorSpace(name: CGColorSpace.sRGB),
      let canvas = CGContext(data: nil, width: size, height: size, bitsPerComponent: 8, bytesPerRow: 0,
                             space: space, bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue) else {
    fatalError("Cannot load the Aurora app icon source")
}
let bounds = CGRect(x: 0, y: 0, width: CGFloat(size), height: CGFloat(size))
canvas.setFillColor(CGColor(gray: 1, alpha: 1))
canvas.fill(bounds)
canvas.interpolationQuality = .high
canvas.draw(logo, in: bounds)
guard let icon = canvas.makeImage(),
      let destination = CGImageDestinationCreateWithURL(output as CFURL, UTType.png.identifier as CFString, 1, nil) else {
    fatalError("Cannot create Aurora AppIcon")
}
CGImageDestinationAddImage(destination, icon, nil)
guard CGImageDestinationFinalize(destination) else { fatalError("Cannot write Aurora AppIcon") }

let info = ["author": "xcode", "version": 1] as [String: Any]
let image = ["idiom": "universal", "platform": "ios", "size": "1024x1024", "filename": output.lastPathComponent]
try JSONSerialization.data(withJSONObject: ["info": info]).write(to: catalog.appendingPathComponent("Contents.json"))
try JSONSerialization.data(withJSONObject: ["images": [image], "info": info] as [String: Any])
    .write(to: icons.appendingPathComponent("Contents.json"))
