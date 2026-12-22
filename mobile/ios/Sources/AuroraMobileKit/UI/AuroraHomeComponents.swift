// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI
import ImageIO
#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

struct WallpaperBackdropView: View {
    let wallpaperId: String

    var body: some View {
        LinearGradient(colors: AuroraPalette.wallpaperFallback,
                       startPoint: .topLeading, endPoint: .bottomTrailing)
            .overlay {
                if let image = bundledImage(wallpaperId, extension: "webp") {
                    image.resizable().scaledToFill()
                }
            }
            .clipped()
            .accessibilityHidden(true)
    }
}

#if canImport(UIKit)
private typealias BundleArtwork = UIImage
#elseif canImport(AppKit)
private typealias BundleArtwork = NSImage
#endif

// Device cards and the stream editor share the same images across Store updates.
@MainActor private let artworkCache: NSCache<NSURL, BundleArtwork> = {
    let cache = NSCache<NSURL, BundleArtwork>()
    cache.countLimit = 10
    return cache
}()

@MainActor func bundledImage(_ name: String, extension ext: String) -> Image? {
    guard let url = Bundle.module.url(forResource: name, withExtension: ext) else { return nil }
    let key = url as NSURL
    guard let artwork = artworkCache.object(forKey: key) ?? BundleArtwork(contentsOfFile: url.path) else {
        return nil
    }
    artworkCache.setObject(artwork, forKey: key)
    #if canImport(UIKit)
    return Image(uiImage: artwork)
    #elseif canImport(AppKit)
    return Image(nsImage: artwork)
    #endif
}

private final class AvatarRedirectPolicy: NSObject, URLSessionTaskDelegate {
    func urlSession(_ session: URLSession, task: URLSessionTask,
                    willPerformHTTPRedirection response: HTTPURLResponse,
                    newRequest request: URLRequest,
                    completionHandler: @escaping (URLRequest?) -> Void) {
        completionHandler(nil)
    }
}

enum AccountAvatar {
    // The embedded node also vets URLs before writing account metadata.
    static func source(_ raw: String?) -> URL? {
        guard let raw, raw.utf8.count <= 2048, let url = URL(string: raw),
              url.scheme == "https", url.port == nil, url.user == nil, url.password == nil,
              url.fragment == nil else { return nil }
        switch url.host {
        case "avatars.githubusercontent.com":
            guard url.path.hasPrefix("/u/"), !url.path.dropFirst(3).isEmpty,
                  url.path.dropFirst(3).utf8.allSatisfy({ (48...57).contains($0) }),
                  url.query == nil || url.query == "v=4" else { return nil }
        case "lh3.googleusercontent.com", "lh4.googleusercontent.com":
            guard url.path.count > 1, url.query == nil else { return nil }
        default: return nil
        }
        return url
    }

    private static let session: URLSession = {
        let config = URLSessionConfiguration.ephemeral
        config.httpShouldSetCookies = false
        config.httpCookieStorage = nil
        config.urlCredentialStorage = nil
        config.urlCache = URLCache(memoryCapacity: 8 * 1024 * 1024, diskCapacity: 0, diskPath: nil)
        config.timeoutIntervalForRequest = 5
        config.timeoutIntervalForResource = 10
        return URLSession(configuration: config, delegate: AvatarRedirectPolicy(), delegateQueue: nil)
    }()

    static func load(_ url: URL) async throws -> CGImage? {
        let (bytes, response) = try await session.bytes(from: url)
        let limit = 2 * 1024 * 1024
        guard (response as? HTTPURLResponse)?.statusCode == 200,
              response.expectedContentLength <= Int64(limit) else { return nil }
        var data = Data()
        for try await byte in bytes {
            guard data.count < limit else { return nil }
            data.append(byte)
        }
        guard let source = CGImageSourceCreateWithData(data as CFData, nil) else { return nil }
        let options: [CFString: Any] = [kCGImageSourceCreateThumbnailFromImageAlways: true,
                                        kCGImageSourceThumbnailMaxPixelSize: 256,
                                        kCGImageSourceCreateThumbnailWithTransform: true]
        return CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary)
    }
}

struct HomeAvatar: View {
    @State private var loaded: (scope: String, url: URL, image: CGImage)?
    let account: AccountProfile?
    let size: CGFloat
    let fontSize: CGFloat
    var cached: CGImage? = nil
    var onLoad: ((CGImage, URL, AccountProfile) -> Void)? = nil

    var body: some View {
        Group {
            if let account {
                let url = AccountAvatar.source(account.avatarUrl)
                let scope = CompanionInventory.key(account)
                Group {
                    if let loaded, loaded.scope == scope, loaded.url == url {
                        Image(decorative: loaded.image, scale: 1).resizable().scaledToFill()
                    } else if let cached {
                        Image(decorative: cached, scale: 1).resizable().scaledToFill()
                    } else {
                        Text(account.initial)
                            .font(.system(size: fontSize, weight: size == 26 ? .semibold : .regular))
                            .foregroundStyle(AuroraPalette.strongBlue)
                    }
                }
                .frame(width: size, height: size)
                .background(AuroraPalette.avatarBg)
                .clipShape(Circle())
                .task(id: [scope, url?.absoluteString ?? ""]) {
                    guard let url else { loaded = nil; return }
                    guard let image = try? await AccountAvatar.load(url), !Task.isCancelled else { return }
                    loaded = (scope, url, image)
                    onLoad?(image, url, account)
                }
            } else {
                VStack(spacing: size / 8) {
                    ForEach(0..<3, id: \.self) { row in
                        HStack(spacing: size / 8) {
                            ForEach(0..<3, id: \.self) { column in
                                Circle()
                                    .frame(width: size / 4, height: size / 4)
                                    .opacity(row == 1 || (row == 2 && column == 1) ? 1 : AuroraPalette.inactiveDotOpacity)
                            }
                        }
                    }
                }
            }
        }
        .accessibilityHidden(true)
    }
}

struct HomeHeader: View {
    let title: String
    var refreshLabel: String = ""
    var refreshing: Bool = false
    var refresh: (() -> Void)?
    @State private var requested = false

    var body: some View {
        HStack {
            Text(title).font(.system(size: 24, weight: .bold)).tracking(-0.48)
                .accessibilityAddTraits(.isHeader)
            Spacer()
            if let refresh {
                Button {
                    guard !refreshing else { return }
                    requested = true
                    refresh()
                } label: {
                    Group {
                        if requested && refreshing { ProgressView().controlSize(.small) }
                        else { HomeIcon.refresh.image(20) }
                    }
                    .foregroundStyle(AuroraPalette.muted)
                    .frame(width: 44, height: 44).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel(requested && refreshing ? "正在刷新" : refreshLabel)
                .disabled(requested && refreshing)
                .onChange(of: refreshing) { active in if !active { requested = false } }
            }
        }
        .frame(minHeight: 44)
    }
}

struct SubpageHeader: View {
    let title: String
    let onBack: () -> Void

    var body: some View {
        Text(title)
            .font(.system(size: 24, weight: .bold)).tracking(-0.48)
            .multilineTextAlignment(.center)
            .padding(.horizontal, 44)
            .frame(maxWidth: .infinity, minHeight: 44)
            .accessibilityAddTraits(.isHeader)
            .overlay(alignment: .leading) {
                Button(action: onBack) {
                    HomeIcon.next.image(20).rotationEffect(.degrees(180))
                        .frame(width: 44, height: 44).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel("返回")
                .keyboardShortcut(.cancelAction)
                .padding(.leading, -8)
            }
    }
}

struct HomeHeading: View {
    let title: String

    var body: some View {
        Text(title).font(.system(size: 14, weight: .semibold))
            .padding(.top, 16).padding(.bottom, 6)
            .accessibilityAddTraits(.isHeader)
    }
}

struct HomeRow: View {
    let title: String
    var icon: HomeIcon? = nil
    var value: String = ""
    var next: Bool = false
    var busy: Bool = false
    var enabled: Bool = true
    var large: Bool = false
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            HStack(spacing: large ? 12 : 9) {
                if busy {
                    ProgressView().controlSize(.small).frame(width: 18)
                } else if let icon {
                    icon.image().foregroundStyle(enabled ? AuroraPalette.muted : AuroraPalette.disabledText)
                }
                Text(title).font(.system(size: 14))
                Spacer(minLength: 0)
                if !value.isEmpty {
                    Text(value).font(.system(size: 13)).foregroundStyle(AuroraPalette.muted)
                }
                if next { HomeIcon.next.image(15).foregroundStyle(AuroraPalette.muted) }
            }
            .foregroundStyle(enabled ? AuroraPalette.ink : AuroraPalette.disabledText)
            .multilineTextAlignment(.leading)
            .padding(.horizontal, large ? 11 : 8)
            .padding(.vertical, 6)
            .frame(minHeight: large ? 51 : 44)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .disabled(!enabled || busy)
    }
}

extension View {
    func homeCard(radius: CGFloat = 11) -> some View {
        let shape = RoundedRectangle(cornerRadius: radius, style: .circular)
        return background(AuroraPalette.white, in: shape)
            .clipShape(shape)
            .overlay(shape.strokeBorder(AuroraPalette.line, lineWidth: 1).allowsHitTesting(false))
    }

    func dialogTrigger(_ presented: Bool) -> some View {
        modifier(DialogTrigger(presented: presented))
    }
}

private struct DialogTrigger: ViewModifier {
    let presented: Bool
    @FocusState private var focused: Bool
    @AccessibilityFocusState private var reading: Bool

    func body(content: Content) -> some View {
        content
            .focused($focused)
            .accessibilityFocused($reading)
            .onChange(of: presented) { open in
                guard !open else { return }
                focused = true
                reading = true
            }
    }
}

struct HomeTabs: View {
    @ObservedObject var store: AuroraMobileStore
    let portFromDevice: Bool
    let navigate: (MobileView) -> Void

    private var active: BottomTab {
        BottomTab.active(for: store.currentView, portFromDevice: portFromDevice)
    }

    var body: some View {
        HStack(spacing: 4) {
            ForEach(BottomTab.allCases, id: \.rawValue) { tab in
                let selected = active == tab
                Button {
                    switch tab {
                    case .devices: navigate(.devices)
                    case .account: navigate(.account)
                    case .more: navigate(.more)
                    }
                } label: {
                    VStack(spacing: 1) {
                        switch tab {
                        case .devices: HomeIcon.monitor.image(26)
                        case .account:
                            HomeAvatar(account: store.confirmedHomeAccount ?? store.home.preview,
                                       size: 26, fontSize: 13, cached: store.home.avatar,
                                       onLoad: { store.home.remember($0, url: $1, for: $2) })
                        case .more: HomeIcon.menu.image(26)
                        }
                        Text(tab.rawValue).font(.system(size: 11, weight: selected ? .semibold : .regular))
                            .frame(height: 14)
                    }
                    .foregroundStyle(selected ? AuroraPalette.blue : AuroraPalette.muted)
                    .frame(maxWidth: .infinity, minHeight: 48)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(selected ? .isSelected : [])
            }
        }
        .padding(.horizontal, 12).padding(.vertical, 5)
        .background(AuroraPalette.white.ignoresSafeArea(edges: .bottom))
        .overlay(alignment: .top) { AuroraPalette.line.frame(height: 1) }
    }
}
