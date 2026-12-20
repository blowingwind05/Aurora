// SPDX-License-Identifier: GPL-3.0-only
import ImageIO
import PhotosUI
import SwiftUI

@MainActor
struct StreamScreensaverEditor: View {
    @ObservedObject var store: AuroraMobileStore
    let session: ActiveStreamSession
    @State private var draft = WallpaperChoice.auroraDefault
    @State private var pickerItem: PhotosPickerItem?
    @State private var imported: CGImage?
    @State private var importing = false
    @State private var failed = false

    private var canSave: Bool {
        session.privacyConfirmed && !session.privacyBusy && !session.watchOnly && session.device.certSha256Hex != nil && !store.savingWallpaper
            && !importing && draft != store.savedWallpaper
    }

    var body: some View {
        GeometryReader { geo in
            let width = max(0, geo.size.width - 38) / 2.18
            let height = max(0, geo.size.height - 22)
            HStack(alignment: .top, spacing: 12) {
                ScrollView {
                    VStack(alignment: .leading, spacing: 5) {
                        preview
                        Text("\(session.device.name) · \(draft.title)")
                            .font(.system(size: 12)).foregroundColor(AuroraPalette.muted)
                        if failed {
                            Text("图片读取失败，请重新选择。").foregroundColor(AuroraPalette.destructiveText)
                                .font(.system(size: 12))
                        } else if session.watchOnly || session.device.certSha256Hex == nil {
                            Text(session.watchOnly ? "观看模式下不能保存样式。" : "配对后才可保存样式。")
                                .foregroundColor(AuroraPalette.muted).font(.system(size: 12))
                        }
                        Spacer(minLength: 0)
                        HStack(spacing: 6) {
                            Button("恢复默认") { select(.auroraDefault) }
                                .foregroundColor(AuroraPalette.strongBlue).frame(minHeight: 44)
                            Spacer(minLength: 0)
                            Button {
                                guard canSave, store.activeSession?.device.id == session.device.id else { return }
                                store.draftWallpaper = draft
                                store.savePrivacyScreensaver()
                            } label: {
                                HStack(spacing: 5) {
                                    if store.savingWallpaper { ProgressView().controlSize(.small).tint(AuroraPalette.white) }
                                    Text(store.savingWallpaper ? "保存中" : "保存样式")
                                }
                                .foregroundColor(AuroraPalette.white).padding(.horizontal, 10).frame(minHeight: 44)
                                .background(canSave ? AuroraPalette.primarySolid : AuroraPalette.primaryInactive, in: RoundedRectangle(cornerRadius: 8))
                            }
                            .disabled(!canSave)
                            .accessibilityHint("仅保存样式，不会开启隐私屏保")
                        }
                        .font(.system(size: 13, weight: .semibold))
                    }
                    .frame(minHeight: height, alignment: .top)
                }
                .frame(width: width)
                VStack(spacing: 5) {
                    HStack {
                        Text("预设样式").accessibilityAddTraits(.isHeader)
                        Spacer(minLength: 0)
                        PhotosPicker(selection: $pickerItem, matching: .images) {
                            HStack(spacing: 4) {
                                if importing { ProgressView().controlSize(.small) }
                                else { StreamIcon(.plus, size: 14) }
                                Text("导入图片")
                            }
                            .foregroundColor(AuroraPalette.strongBlue)
                            .frame(minHeight: 44)
                        }
                        .disabled(importing)
                    }
                    .font(.system(size: 12, weight: .semibold))
                    ScrollView {
                        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 4), count: 3), spacing: 4) {
                            ForEach([WallpaperChoice.auroraDefault] + WallpaperChoice.builtInPresets) { choice in
                                thumbnail(choice)
                            }
                        }
                    }
                }
            }
            .padding(.horizontal, 13).padding(.top, 10).padding(.bottom, 12)
        }
        .disabled(store.savingWallpaper)
        .task {
            let saved = store.savedWallpaper
            draft = saved
            guard let data = saved.customImageData else { return }
            let image = await Self.thumbnailImage(data)
            guard !Task.isCancelled, draft.id == saved.id else { return }
            imported = image
            failed = image == nil
        }
        .task(id: pickerItem) {
            guard let item = pickerItem else { return }
            importing = true
            let data = try? await item.loadTransferable(type: Data.self)
            guard !Task.isCancelled else { return }
            let image = await Self.thumbnailImage(data)
            guard !Task.isCancelled else { return }
            importing = false
            pickerItem = nil
            failed = image == nil
            if let image, let data {
                imported = image
                draft = WallpaperChoice(id: UUID().uuidString, title: "自定义图片", customImageData: data)
            }
        }
    }

    nonisolated private static func thumbnailImage(_ data: Data?) async -> CGImage? {
        guard let data, let source = CGImageSourceCreateWithData(data as CFData, nil) else { return nil }
        let options: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceThumbnailMaxPixelSize: 1024
        ]
        return CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary)
    }

    private func select(_ choice: WallpaperChoice) {
        pickerItem = nil
        importing = false
        failed = false
        imported = nil
        draft = choice
    }

    private var preview: some View {
        AuroraPalette.clear.aspectRatio(16.0 / 9, contentMode: .fit)
            .overlay {
                if let imported {
                    Image(decorative: imported, scale: 1).resizable().scaledToFill()
                } else {
                    WallpaperBackdropView(wallpaperId: draft.id)
                    if draft.id == WallpaperChoice.auroraDefault.id {
                        VStack(spacing: 5) {
                            bundledImage("aurora_logo", extension: "png")?
                                .resizable().scaledToFit().frame(width: 24, height: 24)
                            Text("Aurora 隐私保护").font(.system(size: 11, weight: .semibold)).foregroundColor(AuroraPalette.white)
                        }
                    }
                }
            }
            .clipShape(RoundedRectangle(cornerRadius: 8))
            .overlay(RoundedRectangle(cornerRadius: 8).strokeBorder(AuroraPalette.line))
            .accessibilityElement(children: .ignore)
            .accessibilityLabel("隐私屏保本地预览，\(draft.title)")
    }

    private func thumbnail(_ choice: WallpaperChoice) -> some View {
        let selected = draft.id == choice.id
        return Button { select(choice) } label: {
            VStack(spacing: 2) {
                WallpaperBackdropView(wallpaperId: choice.id)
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
