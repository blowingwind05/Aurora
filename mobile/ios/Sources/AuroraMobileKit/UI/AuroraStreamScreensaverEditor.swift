// SPDX-License-Identifier: GPL-3.0-only
import PhotosUI
import SwiftUI

private struct ScreensaverArtwork: View {
    let choice: WallpaperChoice
    let edge: Int
    @State private var image: CGImage?

    var body: some View {
        (choice.isCustom ? AuroraPalette.screensaverMatte : AuroraPalette.screensaverBackground)
            .overlay {
                if let image { Image(decorative: image, scale: 1).resizable().scaledToFill() }
            }
            .clipped()
            .task(id: choice.id) {
                let decoded = await ScreensaverLibrary.shared.image(choice, edge: edge)
                if !Task.isCancelled { image = decoded }
            }
    }
}

private struct PresetBounds: PreferenceKey {
    static var defaultValue = CGRect.zero
    static func reduce(value: inout CGRect, nextValue: () -> CGRect) { value = nextValue() }
}

@MainActor
struct StreamScreensaverEditor: View {
    @ObservedObject var store: AuroraMobileStore
    let session: ActiveStreamSession
    @State private var draft = WallpaperChoice.screensavers[0]
    @State private var pictures: [WallpaperChoice] = []
    @State private var pickerItems: [PhotosPickerItem] = []
    @State private var crops: [String: ScreensaverCrop] = [:]
    @State private var previewImage: CGImage?
    @State private var dragStart: ScreensaverCrop?
    @State private var managing = false
    @State private var loading = true
    @State private var failed = false
    @State private var gridBounds = CGRect.zero

    private var canSave: Bool {
        session.device.supportsPrivacy && session.privacyConfirmed && !session.privacyBusy && !session.watchOnly &&
        session.device.certSha256Hex != nil && !store.savingWallpaper && !loading &&
        draft != store.savedWallpaper && (!draft.isCustom || previewImage != nil)
    }

    var body: some View {
        GeometryReader { geo in
            HStack(alignment: .top, spacing: 14) {
                VStack(spacing: 6) {
                    ScrollView {
                        VStack(spacing: 0) {
                            preview
                            if draft.isCustom { cropControls }
                            pictureHeading
                            strip
                            if failed {
                                Text("部分图片无法读取或管理").foregroundColor(AuroraPalette.destructiveText)
                                    .font(.system(size: 12))
                            } else if session.watchOnly || session.device.certSha256Hex == nil {
                                Text(session.watchOnly ? "观看模式下不能保存样式。" : "配对后才可保存样式。")
                                    .foregroundColor(AuroraPalette.muted).font(.system(size: 12))
                            }
                        }
                    }
                    saveButton
                }
                .frame(width: max(0, geo.size.width - 40) / 2.18)
                presets
            }
            .padding(.horizontal, 13).padding(.top, 10).padding(.bottom, 12)
        }
        .font(.system(size: 13, weight: .semibold))
        .disabled(store.savingWallpaper || loading)
        .task {
            let library = await ScreensaverLibrary.shared.pictures()
            guard !Task.isCancelled else { return }
            pictures = library
            let saved = store.savedWallpaper
            draft = fallback(for: saved)
            loading = false
        }
        .task(id: pickerItems) {
            let items = pickerItems
            guard !items.isEmpty else { return }
            loading = true
            managing = false
            var first: WallpaperChoice?
            var skipped = false
            // Each add prepends. Reverse the picker order and release each source before loading the next.
            for item in items.reversed() {
                guard !Task.isCancelled else { return }
                guard let data = try? await item.loadTransferable(type: Data.self), !Task.isCancelled,
                      let photo = try? await ScreensaverLibrary.shared.add(data) else {
                    skipped = true
                    continue
                }
                first = photo
            }
            let library = await ScreensaverLibrary.shared.pictures()
            guard !Task.isCancelled else { return }
            pictures = library
            if let first { select(first) }
            failed = skipped
            loading = false
            pickerItems = []
        }
        .onChange(of: store.savedWallpaper) { saved in draft = fallback(for: saved) }
    }

    private var saveButton: some View {
        Button {
            guard canSave, store.activeSession?.displayEpoch == session.displayEpoch else { return }
            managing = false
            store.draftWallpaper = draft
            store.savePrivacyScreensaver()
        } label: {
            Text(store.wallpaperButtonTitle)
                .font(.system(size: 14, weight: .semibold))
                .foregroundColor(AuroraPalette.white)
                .frame(maxWidth: .infinity, minHeight: 42)
                .background(canSave || store.savingWallpaper || store.wallpaperFeedback != nil
                    ? AuroraPalette.primarySolid : AuroraPalette.primaryInactive, in: RoundedRectangle(cornerRadius: 9))
        }
        .disabled(!canSave)
        .accessibilityHint("仅保存样式，不会开启隐私屏保")
    }

    private func fallback(for saved: WallpaperChoice) -> WallpaperChoice {
        if saved.isCustom && !pictures.contains(where: { $0.id == saved.id }) {
            return WallpaperChoice.screensavers[0]
        }
        return saved
    }

    private func select(_ choice: WallpaperChoice) {
        store.clearWallpaperFeedback()
        failed = false
        dragStart = nil
        guard choice.id != draft.id else { return }
        if draft.isCustom { crops[draft.id] = draft.framing }
        previewImage = nil
        var next = choice
        if next.isCustom {
            let prefs = ScreensaverPreferences(host: store.profile(for: session.device).hostKey)
            next.framing = crops[next.id] ?? prefs.framing(for: next.id)
        }
        draft = next
    }

    private var pictureHeading: some View {
        HStack {
            Text("我的图片").accessibilityAddTraits(.isHeader)
            Spacer()
            if !pictures.isEmpty {
                Button(managing ? "完成" : "管理") { managing.toggle() }
                    .foregroundColor(AuroraPalette.blue).frame(minWidth: 44, alignment: .trailing)
            }
        }
        .frame(height: 36)
    }

    private var strip: some View {
        ScrollViewReader { proxy in
            ScrollView(.horizontal, showsIndicators: false) {
                LazyHStack(spacing: 6) {
                    PhotosPicker(selection: $pickerItems, maxSelectionCount: nil, selectionBehavior: .ordered,
                                 matching: .images, preferredItemEncoding: .current) {
                        Group {
                            if loading { ProgressView().controlSize(.small) }
                            else { StreamIcon(.plus, size: 20).foregroundColor(AuroraPalette.blue) }
                        }
                            .frame(width: 66, height: 46)
                            .background(AuroraPalette.paper, in: RoundedRectangle(cornerRadius: 7))
                            .overlay(RoundedRectangle(cornerRadius: 7)
                                .strokeBorder(AuroraPalette.keyOutline, style: StrokeStyle(lineWidth: 1.5, dash: [4])))
                    }
                    .accessibilityLabel("导入图片")
                    ForEach(pictures) { photo in
                        picture(photo).id(photo.id)
                    }
                }
                .padding(.top, 9).padding(.trailing, 9)
            }
            .frame(height: 55).padding(.top, -9)
            .onChange(of: draft.id) { id in
                if draft.isCustom { proxy.scrollTo(id) }
            }
        }
    }

    private func picture(_ photo: WallpaperChoice) -> some View {
        let selected = photo.id == draft.id
        return Button { select(photo) } label: {
            ScreensaverArtwork(choice: photo, edge: 240)
                .clipShape(RoundedRectangle(cornerRadius: 5))
                .padding(selected ? 4 : 0).frame(width: 66, height: 46)
                .overlay(RoundedRectangle(cornerRadius: 7)
                    .strokeBorder(selected ? AuroraPalette.blue : AuroraPalette.clear, lineWidth: 2))
        }
        .accessibilityLabel(photo.title)
        .accessibilityAddTraits(selected ? .isSelected : [])
        .overlay(alignment: .topTrailing) {
            if managing {
                Button { remove(photo) } label: {
                    StreamIcon(.close, size: 16).foregroundColor(AuroraPalette.white)
                        .frame(width: 20, height: 20).background(AuroraPalette.removeImage, in: Circle())
                        .frame(width: 30, height: 30).contentShape(Rectangle())
                }
                .offset(x: 9, y: -9)
                .accessibilityLabel("移除图片")
            }
        }
    }

    private func remove(_ photo: WallpaperChoice) {
        guard managing, !loading, !store.savingWallpaper, let id = photo.libraryID,
              let index = pictures.firstIndex(where: { $0.id == photo.id }) else { return }
        loading = true
        Task {
            do {
                try await ScreensaverLibrary.shared.remove(id)
                pictures.removeAll { $0.id == photo.id }
                if draft.id == photo.id {
                    select(pictures.indices.contains(index) ? pictures[index] :
                        (pictures.last ?? fallback(for: store.savedWallpaper)))
                }
                crops[photo.id] = nil
                if pictures.isEmpty { managing = false }
            } catch { failed = true }
            loading = false
        }
    }

    private var preview: some View {
        (draft.isCustom ? AuroraPalette.screensaverMatte : AuroraPalette.screensaverBackground)
            .aspectRatio(16.0 / 9, contentMode: .fit)
            .overlay {
                if draft.isCustom {
                    if let previewImage {
                        GeometryReader { geo in
                            composition(previewImage, size: geo.size)
                        }
                    }
                } else {
                    ScreensaverArtwork(choice: draft, edge: 960).id(draft.id)
                }
            }
            .clipShape(RoundedRectangle(cornerRadius: 8))
            .contentShape(Rectangle())
            .accessibilityElement(children: .ignore)
            .accessibilityLabel("隐私屏保本地预览")
            .task(id: draft.id) {
                guard draft.isCustom else { return }
                let choice = draft
                let decoded = await ScreensaverLibrary.shared.image(choice, edge: 1024)
                guard !Task.isCancelled, choice.id == draft.id else { return }
                previewImage = decoded
                if decoded == nil { failed = true }
            }
    }

    private func composition(_ image: CGImage, size: CGSize) -> some View {
        let aspect = Double(image.width) / Double(image.height)
        let crop = draft.framing
        let ratio = CGFloat(aspect / (16.0 / 9))
        let zoom = CGFloat(crop.scale)
        return Image(decorative: image, scale: 1).resizable()
            .frame(width: size.width * max(1, ratio) * zoom,
                   height: size.height * max(1, 1 / ratio) * zoom)
            .position(x: CGFloat(0.5 + crop.x) * size.width, y: CGFloat(0.5 + crop.y) * size.height)
            .frame(width: size.width, height: size.height)
            .contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 0)
                .onChanged { value in
                    if dragStart == nil { dragStart = crop }
                    guard var next = dragStart else { return }
                    next.x += Double(value.translation.width / max(1, size.width))
                    next.y += Double(value.translation.height / max(1, size.height))
                    setCrop(next)
                }
                .onEnded { _ in dragStart = nil })
    }

    private func setCrop(_ next: ScreensaverCrop) {
        guard let previewImage else { return }
        if store.wallpaperFeedback != nil { store.clearWallpaperFeedback() }
        draft.framing = next.clamped(aspect: Double(previewImage.width) / Double(previewImage.height))
    }

    private var cropControls: some View {
        HStack(spacing: 8) {
            Text("缩放").foregroundColor(AuroraPalette.muted)
            Slider(value: Binding(get: { draft.framing.scale }, set: { scale in
                var crop = draft.framing
                crop.scale = scale
                setCrop(crop)
            }), in: 1...3, step: 0.01).accessibilityLabel("取景缩放")
            Button { setCrop(ScreensaverCrop()) } label: {
                HStack(spacing: 4) {
                    HomeIcon.refresh.image(14)
                    Text("还原取景")
                }
                .foregroundColor(AuroraPalette.primarySolid)
            }
        }
        .font(.system(size: 12)).frame(height: 36)
        .disabled(previewImage == nil)
    }

    private var presets: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text("预设样式").accessibilityAddTraits(.isHeader)
            GeometryReader { viewport in
                ScrollView(showsIndicators: false) {
                    LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 6), count: 2), spacing: 6) {
                        ForEach(WallpaperChoice.screensavers) { choice in
                            thumbnail(choice)
                        }
                    }
                    .padding(.trailing, 2)
                    .background(GeometryReader { content in
                        AuroraPalette.clear.preference(key: PresetBounds.self, value: content.frame(in: .named("presets")))
                    })
                }
                .coordinateSpace(name: "presets")
                .onPreferenceChange(PresetBounds.self) { gridBounds = $0 }
                .overlay(alignment: .topTrailing) {
                    let height = viewport.size.height
                    let range = gridBounds.height - height
                    if range > 0 {
                        let thumb = max(20, height * height / gridBounds.height)
                        let progress = min(1, max(0, -gridBounds.minY / range))
                        Capsule().fill(AuroraPalette.presetScrollThumb).frame(width: 3, height: thumb)
                            .offset(x: 5, y: (height - thumb) * progress).allowsHitTesting(false)
                    }
                }
            }
        }
    }

    private func thumbnail(_ choice: WallpaperChoice) -> some View {
        let selected = draft.id == choice.id
        return Button { select(choice) } label: {
            VStack(spacing: 3) {
                ScreensaverArtwork(choice: choice, edge: 480)
                    .aspectRatio(16.0 / 9, contentMode: .fit)
                    .clipShape(RoundedRectangle(cornerRadius: 4))
                Text(choice.title).lineLimit(1).minimumScaleFactor(0.75)
                    .font(.system(size: 11, weight: selected ? .semibold : .regular))
                    .foregroundColor(selected ? AuroraPalette.strongBlue : AuroraPalette.ink)
            }
            .padding(3).frame(minHeight: 44)
            .background(selected ? AuroraPalette.presetFill : AuroraPalette.paper, in: RoundedRectangle(cornerRadius: 6))
            .overlay(RoundedRectangle(cornerRadius: 6).strokeBorder(selected ? AuroraPalette.blue : AuroraPalette.clear, lineWidth: 1.5))
        }
        .accessibilityAddTraits(selected ? .isSelected : [])
    }
}
