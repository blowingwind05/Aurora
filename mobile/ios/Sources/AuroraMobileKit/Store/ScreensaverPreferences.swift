// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import Foundation

struct ScreensaverPreferences {
    let host: String
    var defaults = UserDefaults.standard

    private var key: String { "aurora.wallpaper.\(host)" }
    private func digestKey(_ certificate: String) -> String {
        "aurora.privacy.upload.\(host).\(certificate.lowercased())"
    }

    func lastDigest(_ certificate: String) -> String? {
        defaults.string(forKey: digestKey(certificate))
    }

    var selection: WallpaperChoice {
        let fallback = WallpaperChoice.screensavers[0]
        guard let id = defaults.string(forKey: key) else { return fallback }
        if let preset = WallpaperChoice.screensavers.first(where: { $0.id == id }) { return preset }
        guard UUID(uuidString: id) != nil else { return fallback }
        var choice = WallpaperChoice(id: id, title: "自定义图片")
        choice.framing = framing(for: id)
        return choice
    }

    func framing(for id: String) -> ScreensaverCrop {
        guard let bytes = defaults.data(forKey: "aurora.privacy.crop.\(host).\(id)"),
              let crop = try? JSONDecoder().decode(ScreensaverCrop.self, from: bytes),
              crop.rect(width: 16, height: 9) != nil else { return ScreensaverCrop() }
        return crop
    }

    func commit(_ choice: WallpaperChoice, receipt: Int32, certificate: String, uploaded: String?) -> Bool {
        guard receipt == Int32(AURORA_PRIVACY_SAVED) || receipt == Int32(AURORA_PRIVACY_SAVED_LIVE) else {
            return false
        }
        if let uploaded { defaults.set(uploaded, forKey: digestKey(certificate)) }
        if choice.libraryID != nil {
            defaults.set(try? JSONEncoder().encode(choice.framing), forKey: "aurora.privacy.crop.\(host).\(choice.id)")
        }
        defaults.set(choice.id, forKey: key)
        return true
    }
}
