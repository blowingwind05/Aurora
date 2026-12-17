// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI

struct DevicesView: View {
    @ObservedObject var store: AuroraMobileStore
    let onPorts: (AuroraDevice) -> Void

    var body: some View {
        LazyVStack(alignment: .leading, spacing: 14) {
            HomeHeader(title: "我的设备", refreshLabel: "刷新设备列表",
                       refreshing: store.devicesRefreshing, refresh: store.refreshDevices)

            if store.devices.isEmpty {
                if !store.signedIn {
                    TailnetSignIn(store: store, devices: true)
                } else {
                    VStack(spacing: 12) {
                        HomeIcon.monitor.image(35).foregroundStyle(AuroraPalette.muted)
                        Text("还没有发现其他 Aurora 设备").font(.system(size: 17, weight: .bold))
                        Text("请在另一台设备上打开 Aurora，并登录同一个 Tailscale 账户。")
                            .font(.system(size: 13)).foregroundStyle(AuroraPalette.muted)
                    }
                    .multilineTextAlignment(.center).padding(12)
                    .frame(maxWidth: .infinity, minHeight: 220).homeCard()
                }
            }

            ForEach(store.devices) { device in
                DeviceCardView(store: store, device: device) { onPorts(device) }
            }

            Button { store.openSheet(.addHost) } label: {
                HStack(spacing: 4) {
                    HomeIcon.plus.image(16)
                    Text("手动添加局域网电脑").font(.system(size: 13, weight: .medium))
                }
                .foregroundStyle(AuroraPalette.strongBlue)
                .frame(maxWidth: .infinity, minHeight: 44).contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .dialogTrigger(store.activeSheet == .addHost)
        }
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
                if !device.online, let mac = device.macAddress, !mac.isEmpty {
                    coverAction("远程开机") { store.wakeDevice(device) }
                } else if connectable, device.apps.count > 1 {
                    coverAction("应用") { store.openSheet(.deviceApps, deviceId: device.id) }
                        .dialogTrigger(selected && store.activeSheet == .deviceApps)
                }
            }

            HStack(spacing: 2) {
                tool("文件传输", .folderSync, enabled: device.online && (device.supportsFiles || device.supportsClipboard)) {
                    store.navigate(.fileHub, deviceId: device.id)
                }
                tool("终端", .terminal, enabled: device.online && device.supportsTerminal) {
                    store.navigate(.terminal, deviceId: device.id)
                }
                tool("端口映射", .panels, enabled: device.online, action: onPorts)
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
        WallpaperBackdropView(wallpaperId: device.wallpaperId)
            .aspectRatio(1.85, contentMode: .fit)
            .overlay { if !device.online { Color.white.opacity(0.30) } }
            .overlay {
                LinearGradient(stops: [
                    .init(color: .clear, location: 0.34),
                    .init(color: Color(red: 0.043, green: 0.067, blue: 0.133).opacity(0.84), location: 1)
                ], startPoint: .top, endPoint: .bottom)
            }
            .overlay(alignment: .topLeading) {
                HStack(spacing: 5) {
                    if device.online { Circle().frame(width: 6, height: 6) }
                    else { Circle().strokeBorder(lineWidth: 1).frame(width: 6, height: 6) }
                    Text(device.online ? "在线" : "离线").font(.system(size: 12, weight: .semibold))
                }
                .foregroundStyle(device.online ? AuroraPalette.statusOnline : AuroraPalette.muted)
                .padding(.horizontal, 7).padding(.vertical, 3)
                .background(AuroraPalette.onlineBadgeBg, in: RoundedRectangle(cornerRadius: 6))
                .padding(10)
            }
            .overlay(alignment: .bottomLeading) {
                Text(device.name)
                    .font(.system(size: 17, weight: .semibold)).foregroundStyle(.white)
                    .lineLimit(2).multilineTextAlignment(.leading)
                    .padding(.horizontal, 13).padding(.bottom, 10)
            }
            .contentShape(Rectangle())
    }

    private func coverAction(_ name: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(name).font(.system(size: 12, weight: .semibold)).foregroundStyle(.white)
                .padding(.horizontal, 10).padding(.vertical, 4)
                .background(.black.opacity(0.56), in: RoundedRectangle(cornerRadius: 6))
                .frame(minWidth: 44, minHeight: 44).contentShape(Rectangle())
        }
        .buttonStyle(.plain).padding(.trailing, 10)
        .accessibilityLabel("\(device.name) \(name)")
    }

    private func tool(_ name: String, _ icon: HomeIcon, enabled: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            VStack(spacing: 3) {
                icon.image(17)
                Text(name).font(.system(size: 11)).lineLimit(1).minimumScaleFactor(0.85)
            }
            .foregroundStyle(enabled ? AuroraPalette.ink : AuroraPalette.disabledText)
            .frame(maxWidth: .infinity, minHeight: 48)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel("\(device.name) \(name)")
        .disabled(!enabled)
    }
}
