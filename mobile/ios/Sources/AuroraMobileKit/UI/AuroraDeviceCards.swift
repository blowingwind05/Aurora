// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI

struct DevicesView: View {
    @ObservedObject var store: AuroraMobileStore
    let onPorts: (AuroraDevice) -> Void

    var body: some View {
        LazyVStack(alignment: .leading, spacing: 14) {
            HomeHeader(title: "我的设备", refreshLabel: "刷新设备列表",
                       refreshing: store.devicesRefreshing || store.accountRefreshing,
                       refresh: store.refreshDevices)

            if let message = store.home.phase.message {
                if store.home.phase == .discovering, store.confirmedHomeAccount != nil {
                    ForEach(store.devices.filter { store.home.liveLANKeys[$0.id] != nil }) { device in
                        DeviceCardView(store: store, device: device) { onPorts(device) }
                    }
                }
                ForEach(Array(store.home.remainingCards.enumerated()), id: \.offset) { _, card in
                    VStack(spacing: 0) {
                        DeviceCover(name: card.name, wallpaper: card.wallpaper, online: false,
                                    image: store.coverImage(card.coverKey), waiting: store.waitingForCover(card.coverKey))
                            .task(id: card.coverKey) { await store.loadStartupCover(card.coverKey) }
                        HStack(spacing: 2) {
                            placeholder("文件传输", .folderSync)
                            placeholder("终端", .terminal)
                            placeholder("端口映射", .panels)
                            placeholder("更多工具", .apps)
                        }.padding(3).accessibilityHidden(true)
                    }.padding(1).homeCard(radius: 14)
                }
                if !store.home.refreshingCards && store.home.liveLANKeys.isEmpty {
                    ProgressView(message).frame(maxWidth: .infinity).padding()
                }
            } else if store.home.phase == .signedOut {
                TailnetSignIn(store: store, devices: true)
            } else if store.devices.isEmpty {
                VStack(spacing: 12) {
                    HomeIcon.monitor.image(35).foregroundStyle(AuroraPalette.muted)
                    Text("还没有发现其他 Aurora 设备").font(.system(size: 17, weight: .bold))
                    Text("请在另一台设备上打开 Aurora，并登录同一个 Tailscale 账户。")
                        .font(.system(size: 13)).foregroundStyle(AuroraPalette.muted)
                }
                .multilineTextAlignment(.center).padding(12)
                .frame(maxWidth: .infinity, minHeight: 220).homeCard()
            } else {
                ForEach(store.devices) { device in
                    DeviceCardView(store: store, device: device) { onPorts(device) }
                }
            }
        }
    }

    private func placeholder(_ name: String, _ icon: HomeIcon) -> some View {
        DeviceToolLabel(name: name, icon: icon, enabled: false)
    }
}

private struct DeviceCardView: View {
    @ObservedObject var store: AuroraMobileStore
    let device: AuroraDevice
    let onPorts: () -> Void

    private var connectable: Bool { device.online && device.canStream }
    private var selected: Bool { store.selectedDeviceId == device.id }

    var body: some View {
        VStack(spacing: 0) {
            ZStack(alignment: .topTrailing) {
                if connectable {
                    Button { store.enterStream(device: device, watchOnly: false) } label: { cover }
                        .buttonStyle(.plain)
                        .accessibilityLabel("连接\(device.name)")
                        .accessibilityValue(device.certSha256Hex == nil ? "在线" : "在线，已配对")
                } else {
                    cover.accessibilityElement(children: .ignore)
                        .accessibilityLabel(device.name)
                        .accessibilityValue(device.online ? "在线，串流不可用" : "离线")
                }
            }

            HStack(spacing: 2) {
                tool("文件传输", .folderSync, enabled: MobileView.fileHub.isAvailable && device.online && device.supportsFiles) {
                    store.navigate(.fileHub, deviceId: device.id)
                }
                tool("终端", .terminal, enabled: MobileView.terminal.isAvailable && device.online && device.supportsTerminal) {
                    store.navigate(.terminal, deviceId: device.id)
                }
                tool("端口映射", .panels, enabled: MobileView.portForward.isAvailable && device.online, action: onPorts)
                tool("更多工具", .apps, enabled: true) {
                    store.openSheet(.deviceMore, deviceId: device.id)
                }
                .dialogTrigger(selected && (store.activeSheet == .deviceMore || store.activeSheet == .devicePower))
            }
            .padding(3)
        }
        .padding(1)
        .homeCard(radius: 14)
    }

    private var cover: some View {
        let key = store.coverKey(for: device)
        return DeviceCover(name: device.name, wallpaper: device.wallpaperId, online: device.online,
                           image: store.coverImage(key), waiting: store.waitingForCover(key))
            .task(id: key) {
                if store.home.liveLANKeys[device.id] == key { await store.loadStartupCover(key) }
            }
    }

    private func tool(_ name: String, _ icon: HomeIcon, enabled: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) { DeviceToolLabel(name: name, icon: icon, enabled: enabled) }
            .buttonStyle(.plain)
            .accessibilityLabel("\(device.name) \(name)")
            .disabled(!enabled)
    }
}

private struct DeviceCover: View {
    let name: String
    let wallpaper: String
    let online: Bool
    let image: CGImage?
    let waiting: Bool

    var body: some View {
        LinearGradient(colors: AuroraPalette.wallpaperFallback, startPoint: .topLeading, endPoint: .bottomTrailing)
            .aspectRatio(1.85, contentMode: .fit)
            .overlay {
                if let image {
                    Image(decorative: image, scale: 1).resizable().scaledToFill()
                } else if !waiting {
                    WallpaperBackdropView(wallpaperId: wallpaper)
                }
            }
            .clipped()
            .overlay { if !online { AuroraPalette.wallpaperOffline } }
            .overlay {
                LinearGradient(stops: [
                    .init(color: AuroraPalette.wallpaperGradientStart, location: 0.34),
                    .init(color: AuroraPalette.wallpaperGradientEnd, location: 1)
                ], startPoint: .top, endPoint: .bottom)
            }
            .overlay(alignment: .topLeading) {
                HStack(spacing: 5) {
                    if online { Circle().frame(width: 6, height: 6) }
                    else { Circle().strokeBorder(lineWidth: 1).frame(width: 6, height: 6) }
                    Text(online ? "在线" : "离线").font(.system(size: 12, weight: .semibold))
                }
                .foregroundStyle(online ? AuroraPalette.statusOnline : AuroraPalette.muted)
                .padding(.horizontal, 7).padding(.vertical, 3)
                .background(AuroraPalette.onlineBadgeBg, in: RoundedRectangle(cornerRadius: 6))
                .padding(10)
            }
            .overlay(alignment: .bottomLeading) {
                Text(name)
                    .font(.system(size: 17, weight: .semibold)).foregroundStyle(AuroraPalette.white)
                    .lineLimit(2).multilineTextAlignment(.leading)
                    .padding(.horizontal, 13).padding(.bottom, 10)
            }
            .contentShape(Rectangle())
    }

}

private struct DeviceToolLabel: View {
    let name: String
    let icon: HomeIcon
    let enabled: Bool

    var body: some View {
        VStack(spacing: 3) {
            icon.image(17)
            Text(name).font(.system(size: 11)).lineLimit(1).minimumScaleFactor(0.85)
        }
        .foregroundStyle(enabled ? AuroraPalette.ink : AuroraPalette.disabledText)
        .frame(maxWidth: .infinity, minHeight: 48)
        .contentShape(Rectangle())
    }
}
