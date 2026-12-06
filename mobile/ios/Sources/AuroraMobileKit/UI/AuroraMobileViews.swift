// SPDX-License-Identifier: GPL-3.0-only
import AVFoundation
import PhotosUI
import SwiftUI
#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

private enum FloatingSubMenu: String {
    case home = ""
    case display = "显示设置"
    case qualityAudio = "画质与声音"
    case input = "操作方式"
    case clipboard = "剪贴板与文字"
    case hostActions = "电脑操作"
}

public struct AuroraMobileRootView: View {
    @StateObject private var store = AuroraMobileStore()
    @Environment(\.openURL) private var openURL
    @Environment(\.scenePhase) private var scenePhase
    @State private var selectedPhotoItem: PhotosPickerItem?

    public init() {}

    public var body: some View {
        ZStack(alignment: .bottom) {
            AuroraPalette.paper.ignoresSafeArea()

            if store.currentView == .stream, let session = store.activeSession {
                AuroraStreamView(
                    store: store,
                    session: session,
                    onPullClipboard: {
                        Task {
                            let remote = await store.pullRemoteClipboard()
                            if !remote.isEmpty { writePasteboard(remote) }
                        }
                    },
                    onPushClipboard: {
                        store.pushLocalClipboard(readPasteboard())
                    }
                )
            } else {
                VStack(spacing: 0) {
                    ScrollView {
                        VStack(alignment: .leading, spacing: 0) {
                            let fallbackDevice = store.selectedDevice ?? AuroraDevice(id: "unselected", name: "未选择电脑", online: false, canStream: false)
                            switch store.currentView {
                            case .devices:
                                DevicesView(store: store)
                            case .terminal:
                                AuroraTerminalView(store: store, device: fallbackDevice)
                            case .portForward:
                                AuroraPortForwardView(
                                    store: store,
                                    device: fallbackDevice,
                                    onOpenBrowser: { port in launchURL("http://127.0.0.1:\(port)") },
                                    onCopy: copyText
                                )
                            case .fileHub:
                                AuroraFileClipboardView(
                                    store: store,
                                    device: fallbackDevice,
                                    onPullClipboard: {
                                        Task {
                                            let remote = await store.pullRemoteClipboard()
                                            if !remote.isEmpty { writePasteboard(remote) }
                                        }
                                    },
                                    onPushClipboard: {
                                        store.pushLocalClipboard(readPasteboard())
                                    }
                                )
                            case .account:
                                TailscaleAccountView(store: store, onCopy: copyText)
                            case .accounts:
                                SwitchAccountView(store: store)
                            case .more:
                                MoreView(store: store, onOpenURL: launchURL)
                            case .about:
                                AboutView(store: store, onOpenURL: launchURL)
                            case .stream:
                                EmptyView()
                            }
                        }
                        .padding(.top, 14)
                        .padding(.horizontal, 16)
                        .padding(.bottom, 16)
                    }

                    Divider().overlay(AuroraPalette.line)

                    HStack(spacing: 4) {
                        let activeTab = BottomTab.active(for: store.currentView)
                        ForEach(BottomTab.allCases, id: \.rawValue) { tab in
                            let selected = tab == activeTab
                            Button {
                                switch tab {
                                case .devices: store.navigate(.devices)
                                case .account: store.navigate(.account)
                                case .more: store.navigate(.more)
                                }
                            } label: {
                                VStack(spacing: 3) {
                                    switch tab {
                                    case .devices:
                                        Image(systemName: "display")
                                            .font(.system(size: 17, weight: .medium))
                                            .foregroundStyle(selected ? AuroraPalette.blue : AuroraPalette.muted)
                                            .frame(width: 20, height: 20)
                                    case .account:
                                        if store.signedIn, let acct = store.activeAccount {
                                            AuroraAvatarView(initial: acct.initial, size: 20, fontSize: 12)
                                        } else {
                                            Image(systemName: "circle.grid.3x3.fill")
                                                .font(.system(size: 16))
                                                .foregroundStyle(selected ? AuroraPalette.blue : AuroraPalette.muted)
                                                .frame(width: 20, height: 20)
                                        }
                                    case .more:
                                        Image(systemName: "line.3.horizontal")
                                            .font(.system(size: 17, weight: .medium))
                                            .foregroundStyle(selected ? AuroraPalette.blue : AuroraPalette.muted)
                                            .frame(width: 20, height: 20)
                                    }
                                    Text(tab.rawValue)
                                        .font(.system(size: 11, weight: selected ? .semibold : .regular))
                                        .foregroundStyle(selected ? AuroraPalette.blue : AuroraPalette.muted)
                                }
                                .frame(maxWidth: .infinity, minHeight: 48)
                                .contentShape(Rectangle())
                            }
                            .buttonStyle(.plain)
                        }
                    }
                    .padding(.horizontal, 12)
                    .padding(.vertical, 5)
                    .background(AuroraPalette.white.ignoresSafeArea(edges: .bottom))
                }
            }

            if store.activeSheet != nil {
                AuroraModalSheetHostView(
                    store: store,
                    selectedPhotoItem: $selectedPhotoItem,
                    onCopy: copyText,
                    onOpenURL: launchURL
                )
            }

            if let toast = store.toastMessage {
                Text(toast)
                    .font(.system(size: 12))
                    .foregroundStyle(.white)
                    .padding(.horizontal, 12)
                    .padding(.vertical, 7)
                    .background(AuroraPalette.toastBg, in: RoundedRectangle(cornerRadius: 10))
                    .padding(.bottom, store.currentView == .stream ? 24 : 72)
                    .allowsHitTesting(false)
            }
        }
        .preferredColorScheme(.light)
        .onChange(of: store.browserLoginURL) { url in
            if let url {
                store.browserLoginURL = nil
                openURL(url)
            }
        }
        .onChange(of: scenePhase) { phase in
            if phase == .active && !store.accountRefreshing && AuroraNativeBridge.shared.isEmbeddedTailnetLinked {
                store.refreshAccount()
            }
        }
        .onChange(of: selectedPhotoItem) { newItem in
            guard let newItem else { return }
            Task {
                if let data = try? await newItem.loadTransferable(type: Data.self) {
                    if store.currentView == .fileHub {
                        store.uploadFileData(fileName: "Photo_\(Int(Date().timeIntervalSince1970)).jpg", data: data)
                    } else {
                        store.draftWallpaper = WallpaperChoice(
                            id: "custom-\(UUID().uuidString)",
                            title: "自定义图片",
                            customImageData: data
                        )
                    }
                }
            }
        }
    }

    private func launchURL(_ raw: String) {
        if let url = URL(string: raw) { openURL(url) }
    }

    private func copyText(_ text: String) {
        writePasteboard(text)
        store.showToast("已复制：\(text)")
    }

    private func writePasteboard(_ text: String) {
        #if canImport(UIKit)
        UIPasteboard.general.string = text
        #elseif canImport(AppKit)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
        #endif
    }

    private func readPasteboard() -> String {
        #if canImport(UIKit)
        return UIPasteboard.general.string ?? ""
        #elseif canImport(AppKit)
        return NSPasteboard.general.string(forType: .string) ?? ""
        #else
        return ""
        #endif
    }
}

// MARK: - 1. Clean Devices Page (`设备` — Zero Mock Data, Works on LAN Without Login)

private struct DevicesView: View {
    @ObservedObject var store: AuroraMobileStore

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack {
                Text("设备")
                    .font(.system(size: 24, weight: .bold))
                    .foregroundStyle(AuroraPalette.ink)
                Spacer()
                Button { store.openSheet(.addHost) } label: {
                    Text("+ 添加电脑")
                        .font(.system(size: 12, weight: .semibold))
                        .foregroundStyle(AuroraPalette.blue)
                        .padding(.horizontal, 12)
                        .padding(.vertical, 7)
                        .background(AuroraPalette.presetFill, in: RoundedRectangle(cornerRadius: 8))
                }
                .buttonStyle(.plain)

                Button(action: store.refreshDevices) {
                    Image(systemName: "arrow.clockwise")
                        .font(.system(size: 18, weight: .medium))
                        .foregroundStyle(AuroraPalette.muted)
                        .frame(width: 40, height: 40)
                }
                .buttonStyle(.plain)
            }

            if store.devices.isEmpty {
                EmptyStateCard(
                    systemIcon: "display",
                    title: "暂未发现在线电脑",
                    subtitle: "请确认电脑已启动 Aurora 并与手机处于同一 Wi-Fi，或点击下方手动输入电脑 IP；跨网远控可在「组网」页登录 Tailscale。",
                    actionTitle: "手动输入电脑 IP",
                    action: { store.openSheet(.addHost) }
                )
            } else {
                ForEach(store.devices) { device in
                    DeviceCardView(
                        device: device,
                        onConnect: { store.enterStream(device: device, watchOnly: false) },
                        onOpenApps: { store.openSheet(.deviceApps, deviceId: device.id) },
                        onWake: { store.wakeDevice(device) },
                        onTool: { label in
                            switch label {
                            case "远控桌面": store.enterStream(device: device, watchOnly: false)
                            case "终端": store.navigate(.terminal, deviceId: device.id)
                            case "文件": store.navigate(.fileHub, deviceId: device.id)
                            default: store.openSheet(.deviceMore, deviceId: device.id)
                            }
                        },
                        onMore: { store.openSheet(.deviceMore, deviceId: device.id) }
                    )
                }
            }
        }
    }
}

private struct DeviceCardView: View {
    let device: AuroraDevice
    let onConnect: () -> Void
    let onOpenApps: () -> Void
    let onWake: () -> Void
    let onTool: (String) -> Void
    let onMore: () -> Void

    var body: some View {
        VStack(spacing: 0) {
            ZStack(alignment: .bottomLeading) {
                WallpaperBackdropView(wallpaperId: device.wallpaperId)
                    .aspectRatio(1.95, contentMode: .fill)
                    .clipped()
                    .overlay {
                        if !device.online { Color.white.opacity(0.32) }
                    }
                    .overlay(
                        LinearGradient(
                            stops: [
                                .init(color: .clear, location: 0.30),
                                .init(color: Color(red: 0.04, green: 0.07, blue: 0.13).opacity(0.80), location: 1.0),
                            ],
                            startPoint: .top,
                            endPoint: .bottom
                        )
                    )
                    .contentShape(Rectangle())
                    .onTapGesture {
                        if device.online && device.canStream { onConnect() }
                    }

                VStack {
                    HStack {
                        let statusText = !device.online ? "离线" : (device.certSha256Hex != nil ? "在线 · 已配对" : "在线")
                        HStack(spacing: 5) {
                            Circle()
                                .fill(device.online ? AuroraPalette.statusOnline : AuroraPalette.disabledText)
                                .frame(width: 6, height: 6)
                            Text(statusText)
                                .font(.system(size: 11, weight: .semibold))
                                .foregroundStyle(device.online ? AuroraPalette.statusOnline : AuroraPalette.disabledText)
                        }
                        .padding(.horizontal, 8)
                        .padding(.vertical, 4)
                        .background(AuroraPalette.onlineBadgeBg, in: RoundedRectangle(cornerRadius: 6))

                        Spacer()

                        if !device.online, device.macAddress != nil {
                            Button(action: onWake) {
                                Text("远程开机")
                                    .font(.system(size: 11, weight: .semibold))
                                    .foregroundStyle(.white)
                                    .padding(.horizontal, 10)
                                    .padding(.vertical, 5)
                                    .background(AuroraPalette.blue, in: RoundedRectangle(cornerRadius: 7))
                            }
                            .buttonStyle(.plain)
                        } else if device.online && device.apps.count > 1 {
                            Button(action: onOpenApps) {
                                Text("应用")
                                    .font(.system(size: 11))
                                    .foregroundStyle(.white)
                                    .padding(.horizontal, 9)
                                    .padding(.vertical, 4)
                                    .background(Color.black.opacity(0.65), in: RoundedRectangle(cornerRadius: 7))
                            }
                            .buttonStyle(.plain)
                        }
                    }
                    Spacer()
                }
                .padding(11)

                VStack(alignment: .leading, spacing: 2) {
                    Text(device.name)
                        .font(.system(size: 17, weight: .semibold))
                        .foregroundStyle(.white)
                        .lineLimit(1)
                    let addr = [
                        device.lanAddress.map { "局域网 \($0)" },
                        device.tailscaleAddress.map { "Tailscale \($0)" }
                    ].compactMap { $0 }.joined(separator: " · ")
                    if !addr.isEmpty {
                        Text(addr)
                            .font(.system(size: 11))
                            .foregroundStyle(.white.opacity(0.82))
                            .lineLimit(1)
                    }
                }
                .padding(.horizontal, 14)
                .padding(.vertical, 11)
            }

            HStack(spacing: 2) {
                ForEach([("远控桌面", "display"), ("终端", "terminal"), ("文件", "folder")], id: \.0) { item in
                    Button { onTool(item.0) } label: {
                        HStack(spacing: 4) {
                            Image(systemName: item.1).font(.system(size: 12))
                            Text(item.0).font(.system(size: 12, weight: .medium)).lineLimit(1)
                        }
                        .foregroundStyle(device.online ? AuroraPalette.ink : AuroraPalette.disabledText)
                        .frame(maxWidth: .infinity, minHeight: 42)
                    }
                    .buttonStyle(.plain)
                    .disabled(!device.online)
                }
                Button(action: onMore) {
                    HStack(spacing: 4) {
                        Image(systemName: "ellipsis.circle").font(.system(size: 12))
                        Text("更多").font(.system(size: 12, weight: .medium))
                    }
                    .foregroundStyle(AuroraPalette.ink)
                    .frame(maxWidth: .infinity, minHeight: 42)
                }
                .buttonStyle(.plain)
            }
            .padding(.horizontal, 4)
            .padding(.vertical, 2)
            .background(AuroraPalette.white)
        }
        .clipShape(RoundedRectangle(cornerRadius: 14))
        .overlay(RoundedRectangle(cornerRadius: 14).stroke(AuroraPalette.line, lineWidth: 1))
    }
}

// MARK: - 2. Sidecar Productivity Screens (Terminal, PortForward, Files)

private struct AuroraTerminalView: View {
    @ObservedObject var store: AuroraMobileStore
    let device: AuroraDevice
    @State private var draft = ""

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            SubpageHeader(title: "\(device.name) · 远程终端") { store.navigate(.devices) }
            ScrollView {
                VStack(alignment: .leading, spacing: 4) {
                    ForEach(store.terminalLines) { line in
                        Text(line.text)
                            .font(.system(size: 12, design: .monospaced))
                            .foregroundStyle(line.isSystem ? Color.cyan : (line.isCommand ? Color.green : Color.white))
                            .frame(maxWidth: .infinity, alignment: .leading)
                    }
                }
                .padding(12)
            }
            .frame(height: 290)
            .background(Color(red: 0.05, green: 0.08, blue: 0.12), in: RoundedRectangle(cornerRadius: 12))

            HStack(spacing: 8) {
                TextField("输入命令…", text: $draft)
                    .textFieldStyle(.roundedBorder)
                    .font(.system(size: 13, design: .monospaced))
                PrimaryModalButton(title: "执行", disabled: draft.trimmingCharacters(in: .whitespaces).isEmpty) {
                    store.runTerminalCommand(draft)
                    draft = ""
                }
            }
        }
    }
}

private struct AuroraPortForwardView: View {
    @ObservedObject var store: AuroraMobileStore
    let device: AuroraDevice
    let onOpenBrowser: (Int) -> Void
    let onCopy: (String) -> Void
    @State private var label = "本地开发服务"
    @State private var remotePort = "8080"
    @State private var localPort = "18080"

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            SubpageHeader(title: "本地端口转发") { store.navigate(.more) }
            VStack(alignment: .leading, spacing: 8) {
                HStack(spacing: 8) {
                    TextField("名称", text: $label).textFieldStyle(.roundedBorder)
                    TextField("远端端口", text: $remotePort).textFieldStyle(.roundedBorder)
                    TextField("本地端口", text: $localPort).textFieldStyle(.roundedBorder)
                }
                PrimaryModalButton(title: "启动本地转发", disabled: Int(remotePort) == nil) {
                    if let rp = Int(remotePort) {
                        store.createPortForward(label: label, remotePort: rp, localPort: Int(localPort) ?? 0)
                    }
                }
            }
            .padding(12)
            .background(AuroraPalette.white, in: RoundedRectangle(cornerRadius: 11))
            .overlay(RoundedRectangle(cornerRadius: 11).stroke(AuroraPalette.line, lineWidth: 1))

            ForEach(store.portForwards) { rule in
                HStack {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(rule.label).font(.system(size: 13, weight: .semibold)).foregroundStyle(AuroraPalette.ink)
                        Text("127.0.0.1:\(rule.localPort) → \(rule.targetHost):\(rule.remotePort)")
                            .font(.system(size: 11, design: .monospaced)).foregroundStyle(AuroraPalette.muted)
                    }
                    Spacer()
                    SecondaryModalButton(title: "打开") { onOpenBrowser(rule.localPort) }
                    DangerModalButton(title: "关闭") { store.stopPortForward(id: rule.id) }
                }
                .padding(12)
                .background(AuroraPalette.white, in: RoundedRectangle(cornerRadius: 11))
                .overlay(RoundedRectangle(cornerRadius: 11).stroke(AuroraPalette.line, lineWidth: 1))
            }
        }
    }
}

private struct AuroraFileClipboardView: View {
    @ObservedObject var store: AuroraMobileStore
    let device: AuroraDevice
    let onPullClipboard: () -> Void
    let onPushClipboard: () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            SubpageHeader(title: "\(device.name) · 文件与剪贴板") { store.navigate(.devices) }
            VStack(alignment: .leading, spacing: 10) {
                Text("剪贴板同步").font(.system(size: 14, weight: .semibold)).foregroundStyle(AuroraPalette.ink)
                HStack(spacing: 8) {
                    SecondaryModalButton(title: "复制电脑剪贴板", action: onPullClipboard)
                    PrimaryModalButton(title: "发送到电脑剪贴板", disabled: false, action: onPushClipboard)
                }
            }
            .padding(14)
            .background(AuroraPalette.white, in: RoundedRectangle(cornerRadius: 11))
            .overlay(RoundedRectangle(cornerRadius: 11).stroke(AuroraPalette.line, lineWidth: 1))

            if !store.remoteFiles.isEmpty {
                VStack(alignment: .leading, spacing: 8) {
                    Text("共享目录文件").font(.system(size: 14, weight: .semibold)).foregroundStyle(AuroraPalette.ink)
                    ForEach(store.remoteFiles) { item in
                        HStack {
                            Text(item.fileName).font(.system(size: 13)).foregroundStyle(AuroraPalette.ink)
                            Spacer()
                            Text(item.statusLabel).font(.system(size: 12)).foregroundStyle(AuroraPalette.blue)
                        }
                        .padding(.vertical, 4)
                    }
                }
                .padding(14)
                .background(AuroraPalette.white, in: RoundedRectangle(cornerRadius: 11))
                .overlay(RoundedRectangle(cornerRadius: 11).stroke(AuroraPalette.line, lineWidth: 1))
            }
        }
    }
}

// MARK: - 3. Tailscale Mesh & Restrained More Page (Zero Show-Off Clutter)

private struct TailscaleAccountView: View {
    @ObservedObject var store: AuroraMobileStore
    let onCopy: (String) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("异地组网").font(.system(size: 24, weight: .bold)).foregroundStyle(AuroraPalette.ink)

            if !store.signedIn || store.activeAccount == nil {
                EmptyStateCard(
                    systemIcon: "circle.grid.3x3.fill",
                    title: "登录 Tailscale 跨网远控",
                    subtitle: "同一 Wi-Fi 下无需登录即可在「设备」页直连电脑；如需在外网远控家中或办公室电脑，可登录同一 Tailscale 账户自动组网。",
                    actionTitle: "登录 Tailscale",
                    action: store.signIn
                )
            } else if let acct = store.activeAccount {
                Button { store.navigate(.accounts) } label: {
                    HStack(spacing: 12) {
                        AuroraAvatarView(initial: acct.initial, size: 52, fontSize: 20)
                        VStack(alignment: .leading, spacing: 3) {
                            Text(acct.name).font(.system(size: 17, weight: .bold)).foregroundStyle(AuroraPalette.ink)
                            if !acct.login.isEmpty {
                                Text(acct.login).font(.system(size: 12)).foregroundStyle(AuroraPalette.muted)
                            }
                        }
                        Spacer()
                        Image(systemName: "chevron.right").font(.system(size: 13)).foregroundStyle(AuroraPalette.muted)
                    }
                    .padding(14)
                    .background(AuroraPalette.white, in: RoundedRectangle(cornerRadius: 11))
                    .overlay(RoundedRectangle(cornerRadius: 11).stroke(AuroraPalette.line, lineWidth: 1))
                }
                .buttonStyle(.plain)

                Button { store.openSheet(.logout) } label: {
                    Text("退出登录")
                        .font(.system(size: 14, weight: .medium))
                        .foregroundStyle(AuroraPalette.destructiveText)
                        .frame(maxWidth: .infinity, minHeight: 46)
                        .background(AuroraPalette.white, in: RoundedRectangle(cornerRadius: 11))
                        .overlay(RoundedRectangle(cornerRadius: 11).stroke(AuroraPalette.line, lineWidth: 1))
                }
                .buttonStyle(.plain)
            }
        }
    }
}

private struct SwitchAccountView: View {
    @ObservedObject var store: AuroraMobileStore

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            SubpageHeader(title: "切换账户") { store.navigate(.account) }
            ForEach(store.accounts) { acct in
                let isCurrent = acct.id == store.activeAccount?.id
                ChoiceModalRow(title: acct.name, selected: isCurrent) { store.switchAccount(acct) }
            }
            PrimaryModalButton(title: "添加其他组网账户", disabled: false) { store.openSheet(.addAccount) }
        }
    }
}

private struct MoreView: View {
    @ObservedObject var store: AuroraMobileStore
    let onOpenURL: (String) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("更多").font(.system(size: 24, weight: .bold)).foregroundStyle(AuroraPalette.ink)

            Text("默认偏好").font(.system(size: 12, weight: .semibold)).foregroundStyle(AuroraPalette.muted)
            VStack(spacing: 2) {
                SettingValueRow(label: "新电脑默认操作方式", value: store.defaultInputMode.rawValue) {
                    let next: TouchInputMode = store.defaultInputMode == .touchpad ? .directTouch : .touchpad
                    store.setDefaultInputMode(next)
                }
                ToggleRow(title: "硬件解码低延迟优先", isOn: Binding(get: { store.lowLatencyDecode }, set: store.setLowLatencyDecode))
            }
            .padding(.horizontal, 8)
            .padding(.vertical, 4)
            .background(AuroraPalette.white, in: RoundedRectangle(cornerRadius: 11))
            .overlay(RoundedRectangle(cornerRadius: 11).stroke(AuroraPalette.line, lineWidth: 1))

            Text("提示：显示分辨率、帧率、码率、声音与键位按每台电脑独立保存，连接电脑后点击屏幕边缘的半透明悬浮球即可调整。")
                .font(.system(size: 11))
                .foregroundStyle(AuroraPalette.muted)

            Text("辅助工具").font(.system(size: 12, weight: .semibold)).foregroundStyle(AuroraPalette.muted).padding(.top, 4)
            VStack(spacing: 2) {
                SettingValueRow(label: "本地端口转发", value: store.portForwards.isEmpty ? "" : "\(store.portForwards.count) 条活跃") {
                    store.navigate(.portForward)
                }
            }
            .padding(.horizontal, 8)
            .padding(.vertical, 4)
            .background(AuroraPalette.white, in: RoundedRectangle(cornerRadius: 11))
            .overlay(RoundedRectangle(cornerRadius: 11).stroke(AuroraPalette.line, lineWidth: 1))

            Text("关于与支持").font(.system(size: 12, weight: .semibold)).foregroundStyle(AuroraPalette.muted).padding(.top, 4)
            VStack(spacing: 2) {
                SettingValueRow(label: store.checkingUpdate ? "正在检查…" : "检查更新", value: "") { store.checkUpdates() }
                SettingValueRow(label: "问题反馈", value: "") { store.openSheet(.feedback) }
                SettingValueRow(label: "开源仓库", value: "") { onOpenURL("https://github.com/blowingwind05/Aurora") }
                SettingValueRow(label: "关于 Aurora", value: "") { store.navigate(.about) }
            }
            .padding(.horizontal, 8)
            .padding(.vertical, 4)
            .background(AuroraPalette.white, in: RoundedRectangle(cornerRadius: 11))
            .overlay(RoundedRectangle(cornerRadius: 11).stroke(AuroraPalette.line, lineWidth: 1))
        }
    }
}

private struct AboutView: View {
    @ObservedObject var store: AuroraMobileStore
    let onOpenURL: (String) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            SubpageHeader(title: "关于") { store.navigate(.more) }
            VStack(alignment: .leading, spacing: 6) {
                Text("Aurora 远程桌面").font(.system(size: 18, weight: .bold)).foregroundStyle(AuroraPalette.ink)
                Text("iOS \(AuroraUpdateChecker.currentAppVersion()) (Alpha) · GPL-3.0-only").font(.system(size: 12)).foregroundStyle(AuroraPalette.muted)
                Text("开源跨平台低延迟远程桌面应用，基于 Moonlight / Sunshine 超低延迟串流协议与用户态 Tailscale 组网。")
                    .font(.system(size: 13))
                    .foregroundStyle(AuroraPalette.muted)
                    .padding(.top, 2)
            }
            .padding(16)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(AuroraPalette.white, in: RoundedRectangle(cornerRadius: 11))
            .overlay(RoundedRectangle(cornerRadius: 11).stroke(AuroraPalette.line, lineWidth: 1))
        }
    }
}

// MARK: - 4. UU-Remote-Inspired Stream Screen: Edge-Peeking Translucent Ball + 2-Level Menu

private struct AuroraStreamView: View {
    @ObservedObject var store: AuroraMobileStore
    let session: ActiveStreamSession
    let onPullClipboard: () -> Void
    let onPushClipboard: () -> Void

    @State private var menuOpen = false
    @State private var subMenu: FloatingSubMenu = .home
    @State private var dockedRight = false
    @State private var ballYFraction: CGFloat = 0.22
    @State private var lastDragLocation: CGPoint?
    @State private var textDraft = ""

    var body: some View {
        let profile = store.profile(for: session.device)
        GeometryReader { geo in
            ZStack {
                Color(red: 0.035, green: 0.047, blue: 0.07).ignoresSafeArea()

                // Pure Hardware Video Layer (zero fake wallpaper stream fallback)
                AppleVideoLayerRepresentable(engine: store.streamEngine)
                    .scaleEffect(session.zoomScale)
                    .offset(session.panOffset)

                // Local Pointer in Touchpad Mode
                if !session.watchOnly && profile.inputMode == .touchpad {
                    Circle()
                        .fill(.white)
                        .frame(width: 9, height: 9)
                        .shadow(radius: 1.5)
                        .position(x: geo.size.width * session.cursorX, y: geo.size.height * session.cursorY)
                }

                if !session.watchOnly && profile.inputMode == .gamingVkPlan {
                    VkPlanOverlaySwiftView(store: store, session: session, profile: profile, stageSize: geo.size)
                } else if !session.watchOnly && profile.inputMode == .virtualGamepad {
                    VirtualGamepadSwiftOverlay(store: store)
                }

                if session.extendedKeyboardVisible && !session.watchOnly {
                    VStack {
                        Spacer()
                        ExtendedKeyboardDockSwiftView(store: store, session: session)
                    }
                }

                if profile.showCornerStats {
                    VStack {
                        HStack {
                            Text("\(session.rttMs)ms · \(profile.fps)fps · \(session.codecLabel)")
                                .font(.system(size: 10, design: .monospaced))
                                .foregroundStyle(.white.opacity(0.6))
                                .padding(.horizontal, 6)
                                .padding(.vertical, 2)
                                .background(Color.black.opacity(0.32), in: RoundedRectangle(cornerRadius: 4))
                            Spacer()
                        }
                        .padding(10)
                        Spacer()
                    }
                }

                // Half-Hidden Translucent Edge-Peeking Floating Ball (`半遮掩半透明贴边悬浮球`)
                if !menuOpen {
                    let ballSize: CGFloat = 38
                    let peekHide: CGFloat = 16
                    let ballX = dockedRight ? (geo.size.width + peekHide - ballSize * 0.5) : (ballSize * 0.5 - peekHide)
                    let ballY = min(max(36, geo.size.height * ballYFraction), max(36, geo.size.height - 36))

                    Circle()
                        .fill(Color(red: 0.08, green: 0.11, blue: 0.15).opacity(0.38))
                        .frame(width: ballSize, height: ballSize)
                        .overlay(Circle().stroke(Color.white.opacity(0.22), lineWidth: 0.8))
                        .overlay(
                            Image(systemName: dockedRight ? "chevron.left" : "chevron.right")
                                .font(.system(size: 10, weight: .semibold))
                                .foregroundStyle(.white.opacity(0.8))
                                .offset(x: dockedRight ? -6 : 6)
                        )
                        .position(x: ballX, y: ballY)
                        .onTapGesture {
                            subMenu = .home
                            menuOpen = true
                        }
                        .gesture(
                            DragGesture()
                                .onEnded { v in
                                    dockedRight = v.location.x > geo.size.width * 0.5
                                    ballYFraction = min(0.92, max(0.08, v.location.y / max(1, geo.size.height)))
                                }
                        )
                }

                // Expanded Two-Level Per-Host Menu (`点开悬浮球展开二级菜单`)
                if menuOpen {
                    ZStack(alignment: dockedRight ? .trailing : .leading) {
                        Color.black.opacity(0.28)
                            .ignoresSafeArea()
                            .onTapGesture { menuOpen = false }

                        floatingTwoLevelPanel(profile: profile)
                            .frame(width: 320)
                            .padding(14)
                            .background(Color(red: 0.08, green: 0.11, blue: 0.16).opacity(0.95), in: RoundedRectangle(cornerRadius: 16))
                            .overlay(RoundedRectangle(cornerRadius: 16).stroke(Color.white.opacity(0.12), lineWidth: 1))
                            .padding(.horizontal, 20)
                    }
                }
            }
            .contentShape(Rectangle())
            .gesture(
                DragGesture(minimumDistance: 0)
                    .onChanged { val in
                        guard !menuOpen, !session.watchOnly, !session.editingVkLayout else { return }
                        if profile.inputMode == .touchpad {
                            if let prev = lastDragLocation {
                                let delta = CGSize(width: val.location.x - prev.x, height: val.location.y - prev.y)
                                store.handleTouchpadMove(delta: delta, dtMs: 16.0, stageWidth: geo.size.width)
                            }
                            lastDragLocation = val.location
                        } else if profile.inputMode == .directTouch {
                            let nx = Float(min(1, max(0, val.location.x / max(1, geo.size.width))))
                            let ny = Float(min(1, max(0, val.location.y / max(1, geo.size.height))))
                            store.streamEngine.sendNativeTouch(eventType: 2, pointerId: 0, normX: nx, normY: ny)
                        }
                    }
                    .onEnded { val in
                        lastDragLocation = nil
                        guard !menuOpen, !session.watchOnly else { return }
                        if profile.inputMode == .touchpad && hypot(val.translation.width, val.translation.height) < 5 {
                            store.handleTouchpadClick(right: false)
                        } else if profile.inputMode == .directTouch {
                            let nx = Float(min(1, max(0, val.location.x / max(1, geo.size.width))))
                            let ny = Float(min(1, max(0, val.location.y / max(1, geo.size.height))))
                            store.streamEngine.sendNativeTouch(eventType: 3, pointerId: 0, normX: nx, normY: ny)
                        }
                    }
            )
        }
    }

    @ViewBuilder
    private func floatingTwoLevelPanel(profile: HostStreamProfile) -> some View {
        let device = session.device
        if subMenu == .home {
            VStack(alignment: .leading, spacing: 10) {
                HStack {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(device.name).font(.system(size: 15, weight: .semibold)).foregroundStyle(.white).lineLimit(1)
                        Text("\(session.rttMs)ms · \(session.resolutionLabel) · \(profile.fps)Hz")
                            .font(.system(size: 11)).foregroundStyle(.white.opacity(0.55))
                    }
                    Spacer()
                    Button {
                        menuOpen = false
                        store.disconnectStream()
                    } label: {
                        Text("退出远控")
                            .font(.system(size: 11, weight: .medium))
                            .foregroundStyle(Color(red: 0.99, green: 0.65, blue: 0.65))
                            .padding(.horizontal, 10)
                            .padding(.vertical, 5)
                            .background(Color.red.opacity(0.18), in: RoundedRectangle(cornerRadius: 7))
                    }
                    .buttonStyle(.plain)
                }

                HStack(spacing: 8) {
                    floatingTile("操作方式", subtitle: profile.inputMode.shortLabel, icon: "cursorarrow") { subMenu = .input }
                    floatingTile("软键盘", subtitle: session.extendedKeyboardVisible ? "已展开" : "唤起输入", icon: "keyboard") {
                        menuOpen = false
                        if !session.extendedKeyboardVisible { store.toggleExtendedKeyboard() }
                    }
                }
                HStack(spacing: 8) {
                    floatingTile("显示设置", subtitle: "\(profile.resolutionMode.rawValue) · \(profile.fps)Hz", icon: "display") { subMenu = .display }
                    floatingTile("画质与声音", subtitle: "\(profile.bitrateMbps)M · \(profile.codec.rawValue)", icon: "slider.horizontal.3") { subMenu = .qualityAudio }
                }
                HStack(spacing: 8) {
                    floatingTile("剪贴板", subtitle: "同步与发文字", icon: "doc.on.clipboard") { subMenu = .clipboard }
                    floatingTile("电脑操作", subtitle: "快捷键 · 锁屏", icon: "power") { subMenu = .hostActions }
                }
            }
        } else {
            VStack(alignment: .leading, spacing: 10) {
                HStack {
                    Button { subMenu = .home } label: {
                        HStack(spacing: 4) {
                            Image(systemName: "chevron.left").font(.system(size: 12, weight: .semibold))
                            Text(subMenu.rawValue).font(.system(size: 14, weight: .semibold))
                        }
                        .foregroundStyle(.white)
                    }
                    .buttonStyle(.plain)
                    Spacer()
                    Text(device.name).font(.system(size: 11)).foregroundStyle(.white.opacity(0.45)).lineLimit(1)
                }

                Divider().overlay(Color.white.opacity(0.08))

                switch subMenu {
                case .display:
                    Text("分辨率（仅对当前主机生效）").font(.system(size: 11)).foregroundStyle(.white.opacity(0.55))
                    ScrollView(.horizontal, showsIndicators: false) {
                        HStack(spacing: 6) {
                            ForEach(HostResolutionMode.allCases, id: \.rawValue) { mode in
                                darkPill(mode.rawValue, selected: profile.resolutionMode == mode) {
                                    store.updateHostVideo(resolutionMode: mode)
                                }
                            }
                        }
                    }
                    Text("画面帧率").font(.system(size: 11)).foregroundStyle(.white.opacity(0.55))
                    HStack(spacing: 6) {
                        ForEach([30, 60, 120], id: \.self) { fpsVal in
                            darkPill("\(fpsVal) FPS", selected: profile.fps == fpsVal) {
                                store.updateHostVideo(fps: fpsVal)
                            }
                        }
                    }

                case .qualityAudio:
                    Text("画面码率").font(.system(size: 11)).foregroundStyle(.white.opacity(0.55))
                    HStack(spacing: 6) {
                        ForEach([(8, "8M"), (20, "20M"), (40, "40M"), (80, "80M")], id: \.0) { item in
                            darkPill(item.1, selected: profile.bitrateMbps == item.0) {
                                store.updateHostBitrate(item.0)
                            }
                        }
                    }
                    Toggle("声音传到手机", isOn: Binding(get: { profile.playAudioOnPhone }, set: store.updateHostPhoneAudio))
                        .font(.system(size: 12)).foregroundStyle(.white).tint(AuroraPalette.blue)
                    Toggle("显示左上角延迟参数", isOn: Binding(get: { profile.showCornerStats }, set: store.updateHostCornerStats))
                        .font(.system(size: 12)).foregroundStyle(.white).tint(AuroraPalette.blue)

                case .input:
                    ForEach(TouchInputMode.allCases, id: \.rawValue) { mode in
                        Button { store.updateHostInputMode(mode) } label: {
                            HStack {
                                Text(mode.rawValue).font(.system(size: 12, weight: .semibold)).foregroundStyle(.white)
                                Spacer()
                                if profile.inputMode == mode {
                                    Image(systemName: "checkmark").font(.system(size: 11)).foregroundStyle(AuroraPalette.blue)
                                }
                            }
                            .padding(9)
                            .background(Color.white.opacity(profile.inputMode == mode ? 0.14 : 0.05), in: RoundedRectangle(cornerRadius: 8))
                        }
                        .buttonStyle(.plain)
                    }

                case .clipboard:
                    HStack(spacing: 6) {
                        darkPill("复制电脑剪贴板", selected: false) { onPullClipboard() }
                        darkPill("发剪贴板到电脑", selected: false) { onPushClipboard() }
                    }
                    HStack(spacing: 6) {
                        TextField("输入发送到电脑的文字", text: $textDraft)
                            .textFieldStyle(.roundedBorder)
                            .font(.system(size: 12))
                        darkPill("发送", selected: true) {
                            if !textDraft.isEmpty {
                                store.sendKeyboardText(textDraft)
                                textDraft = ""
                                menuOpen = false
                            }
                        }
                    }

                case .hostActions:
                    HStack(spacing: 6) {
                        darkPill("Ctrl+Alt+Del", selected: false) {
                            menuOpen = false
                            store.sendKeyTap(vk: 46, mod: 6, pressed: true)
                            store.sendKeyTap(vk: 46, mod: 6, pressed: false)
                        }
                        darkPill("显示桌面", selected: false) {
                            menuOpen = false
                            store.sendKeyTap(vk: 68, mod: 8, pressed: true)
                            store.sendKeyTap(vk: 68, mod: 8, pressed: false)
                        }
                        darkPill("锁定电脑", selected: false) {
                            menuOpen = false
                            store.requestPower(.lock)
                        }
                    }

                case .home:
                    EmptyView()
                }
            }
        }
    }

    private func floatingTile(_ title: String, subtitle: String, icon: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            VStack(alignment: .leading, spacing: 3) {
                Image(systemName: icon).font(.system(size: 13)).foregroundStyle(.white.opacity(0.85))
                Text(title).font(.system(size: 12, weight: .medium)).foregroundStyle(.white)
                Text(subtitle).font(.system(size: 10)).foregroundStyle(.white.opacity(0.5)).lineLimit(1)
            }
            .padding(10)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(Color.white.opacity(0.06), in: RoundedRectangle(cornerRadius: 10))
        }
        .buttonStyle(.plain)
    }

    private func darkPill(_ text: String, selected: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(text)
                .font(.system(size: 11, weight: selected ? .semibold : .regular))
                .foregroundStyle(.white)
                .padding(.horizontal, 10)
                .padding(.vertical, 6)
                .background(selected ? AuroraPalette.blue : Color.white.opacity(0.08), in: RoundedRectangle(cornerRadius: 7))
        }
        .buttonStyle(.plain)
    }
}

private struct VkPlanOverlaySwiftView: View {
    @ObservedObject var store: AuroraMobileStore
    let session: ActiveStreamSession
    let profile: HostStreamProfile
    let stageSize: CGSize
    @State private var wheelThumb: CGSize = .zero

    var body: some View {
        ZStack {
            ForEach(store.activeVkPreset(for: profile).controls) { ctrl in
                let r = CGFloat(ctrl.radiusDp)
                let cx = stageSize.width * CGFloat(ctrl.relX / 100.0)
                let cy = stageSize.height * CGFloat(ctrl.relY / 100.0)

                if ctrl.type == "direction_wheel" {
                    ZStack {
                        Circle()
                            .stroke(Color.white.opacity(0.35), lineWidth: 1)
                            .background(Circle().fill(Color.black.opacity(0.25)))
                            .frame(width: r * 2, height: r * 2)
                        Circle()
                            .fill(Color.white.opacity(0.35))
                            .frame(width: 34, height: 34)
                            .offset(wheelThumb)
                    }
                    .position(x: cx, y: cy)
                    .gesture(
                        DragGesture(minimumDistance: 0)
                            .onChanged { v in
                                let dx = v.location.x - cx
                                let dy = v.location.y - cy
                                let dist = max(0.001, hypot(dx, dy))
                                let clamped = min(dist, r)
                                wheelThumb = CGSize(width: dx / dist * clamped, height: dy / dist * clamped)
                                store.onVkWheelVector(dx: Float(dx / r), dy: Float(dy / r))
                            }
                            .onEnded { _ in
                                wheelThumb = .zero
                                store.onVkWheelVector(dx: 0, dy: 0)
                            }
                    )
                } else {
                    Text(ctrl.label)
                        .font(.system(size: 11, weight: .semibold))
                        .foregroundStyle(.white)
                        .frame(width: r * 2, height: r * 2)
                        .background(Color.black.opacity(0.32), in: Circle())
                        .overlay(Circle().stroke(Color.white.opacity(0.38), lineWidth: 1))
                        .position(x: cx, y: cy)
                        .gesture(
                            DragGesture(minimumDistance: 0)
                                .onChanged { _ in
                                    if ctrl.type == "mouse_button" {
                                        store.streamEngine.sendMouseButton(button: UInt8(ctrl.mouseButton), pressed: true)
                                    } else if ctrl.vkCode > 0 {
                                        store.sendKeyTap(vk: ctrl.vkCode, mod: ctrl.modifiers, pressed: true)
                                    }
                                }
                                .onEnded { _ in
                                    if ctrl.type == "mouse_button" {
                                        store.streamEngine.sendMouseButton(button: UInt8(ctrl.mouseButton), pressed: false)
                                    } else if ctrl.vkCode > 0 {
                                        store.sendKeyTap(vk: ctrl.vkCode, mod: ctrl.modifiers, pressed: false)
                                    }
                                }
                        )
                }
            }
        }
    }
}

private struct VirtualGamepadSwiftOverlay: View {
    @ObservedObject var store: AuroraMobileStore

    var body: some View {
        VStack {
            Spacer()
            HStack {
                Circle()
                    .stroke(Color.white.opacity(0.35), lineWidth: 1.2)
                    .background(Circle().fill(Color.black.opacity(0.25)))
                    .frame(width: 108, height: 108)
                Spacer()
                HStack(spacing: 10) {
                    ForEach([("X", 0x4000), ("Y", 0x8000), ("A", 0x1000), ("B", 0x2000)], id: \.0) { btn in
                        Text(btn.0)
                            .font(.system(size: 12, weight: .bold))
                            .foregroundStyle(.white)
                            .frame(width: 40, height: 40)
                            .background(Color.black.opacity(0.35), in: Circle())
                            .gesture(
                                DragGesture(minimumDistance: 0)
                                    .onChanged { _ in store.streamEngine.sendGamepadState(buttonFlags: Int32(btn.1), leftTrigger: 0, rightTrigger: 0, lx: 0, ly: 0, rx: 0, ry: 0) }
                                    .onEnded { _ in store.streamEngine.sendGamepadState(buttonFlags: 0, leftTrigger: 0, rightTrigger: 0, lx: 0, ly: 0, rx: 0, ry: 0) }
                            )
                    }
                }
            }
            .padding(.horizontal, 24)
            .padding(.bottom, 20)
        }
    }
}

private struct ExtendedKeyboardDockSwiftView: View {
    @ObservedObject var store: AuroraMobileStore
    let session: ActiveStreamSession

    var body: some View {
        let layout = store.keyboardLayouts[session.activeKeyboardKey]
            ?? AuroraVkPlanRepository.fallbackKeyboards["windows"]!
        VStack(spacing: 5) {
            HStack {
                ForEach([("windows", "Windows"), ("macos", "macOS"), ("terminal", "终端")], id: \.0) { tab in
                    Button { store.switchKeyboardLayout(tab.0) } label: {
                        Text(tab.1)
                            .font(.system(size: 11, weight: .medium))
                            .foregroundStyle(.white)
                            .padding(.horizontal, 9)
                            .padding(.vertical, 4)
                            .background(session.activeKeyboardKey == tab.0 ? AuroraPalette.blue : Color.white.opacity(0.1), in: RoundedRectangle(cornerRadius: 6))
                    }
                    .buttonStyle(.plain)
                }
                Spacer()
                Button("收起") { store.toggleExtendedKeyboard() }
                    .font(.system(size: 11)).foregroundStyle(.white.opacity(0.8)).buttonStyle(.plain)
            }
            ForEach(Array(layout.rows.enumerated()), id: \.offset) { _, row in
                HStack(spacing: 4) {
                    ForEach(Array(row.enumerated()), id: \.offset) { _, key in
                        let stickyOn = key.sticky && key.modBit != 0 && (session.stickyModifiers & key.modBit) != 0
                        Button {
                            if key.sticky && key.modBit != 0 {
                                store.toggleStickyModifier(key.modBit)
                            } else if let txt = key.text, !txt.isEmpty {
                                store.sendKeyboardText(txt)
                            } else if key.vk > 0 {
                                store.sendKeyTap(vk: key.vk, mod: key.mod, pressed: true)
                                store.sendKeyTap(vk: key.vk, mod: key.mod, pressed: false)
                            }
                        } label: {
                            Text(key.label)
                                .font(.system(size: 11))
                                .foregroundStyle(.white)
                                .frame(maxWidth: .infinity, minHeight: 33)
                                .background(stickyOn ? AuroraPalette.blue : Color.white.opacity(0.1), in: RoundedRectangle(cornerRadius: 6))
                        }
                        .buttonStyle(.plain)
                    }
                }
            }
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 6)
        .background(Color(red: 0.06, green: 0.09, blue: 0.14).opacity(0.94))
    }
}

// MARK: - 5. Clean Modal Sheet Host (`AuroraModalSheetHostView`)

private struct AuroraModalSheetHostView: View {
    @ObservedObject var store: AuroraMobileStore
    @Binding var selectedPhotoItem: PhotosPickerItem?
    let onCopy: (String) -> Void
    let onOpenURL: (String) -> Void
    @State private var hostIpDraft = ""

    var body: some View {
        let kind = store.activeSheet ?? .feedback
        let dev = store.activeSession?.device ?? store.selectedDevice
        let title: String = switch kind {
        case .deviceMore: dev?.name ?? "电脑选项"
        case .devicePower: store.pendingPowerAction?.rawValue ?? "电源操作"
        default: kind.defaultTitle
        }

        ZStack {
            AuroraPalette.sheetBackdrop.ignoresSafeArea()
                .onTapGesture { store.closeSheet() }

            VStack(alignment: .leading, spacing: 10) {
                HStack {
                    Text(title).font(.system(size: 17, weight: .semibold)).foregroundStyle(AuroraPalette.ink)
                    Spacer()
                    Button { store.closeSheet() } label: {
                        Image(systemName: "xmark").font(.system(size: 15, weight: .semibold)).foregroundStyle(AuroraPalette.ink)
                            .frame(width: 34, height: 34)
                    }
                    .buttonStyle(.plain)
                }

                switch kind {
                case .addHost:
                    TextField("输入电脑局域网 IP，例如 192.168.31.204", text: $hostIpDraft)
                        .textFieldStyle(.roundedBorder)
                        .font(.system(size: 13, design: .monospaced))
                    PrimaryModalButton(title: "连接并添加", disabled: hostIpDraft.trimmingCharacters(in: .whitespaces).isEmpty) {
                        store.addDirectHost(hostIpDraft)
                    }

                case .feedback:
                    PrimaryModalButton(title: "打开 GitHub Issues", disabled: false) {
                        store.closeSheet()
                        onOpenURL("https://github.com/blowingwind05/Aurora/issues")
                    }

                case .deviceMore:
                    if let dev {
                        if let lan = dev.lanAddress {
                            SettingValueRow(label: "局域网地址", value: lan) { onCopy(lan) }
                        }
                        if dev.online {
                            SettingValueRow(label: "远程终端", value: "") { store.navigate(.terminal, deviceId: dev.id) }
                            SettingValueRow(label: "文件与剪贴板", value: "") { store.navigate(.fileHub, deviceId: dev.id) }
                        }
                        DangerModalButton(title: "从列表移除") { store.removeDevice(dev) }
                    }

                case .deviceApps:
                    if let dev {
                        ForEach(dev.apps) { app in
                            ChoiceModalRow(title: app.title, selected: false) {
                                store.enterStream(device: dev, watchOnly: false, app: app)
                            }
                        }
                    }

                case .devicePower:
                    Text("确定要执行「\(store.pendingPowerAction?.rawValue ?? "")」吗？")
                        .font(.system(size: 13)).foregroundStyle(AuroraPalette.muted)
                    HStack(spacing: 8) {
                        SecondaryModalButton(title: "取消") { store.closeSheet() }
                        DangerModalButton(title: "确认") { store.confirmPower() }
                    }

                case .screensaver:
                    ForEach(WallpaperChoice.builtInPresets) { wp in
                        ChoiceModalRow(title: wp.title, selected: store.draftWallpaper.id == wp.id) {
                            store.draftWallpaper = wp
                        }
                    }
                    PrimaryModalButton(title: "保存", disabled: false) { store.savePrivacyScreensaver() }

                case .disconnect:
                    HStack(spacing: 8) {
                        SecondaryModalButton(title: "继续远控") { store.closeSheet() }
                        DangerModalButton(title: "退出远控") { store.disconnectStream() }
                    }

                case .addAccount:
                    PrimaryModalButton(title: "继续授权", disabled: false) { store.confirmAddAccount() }

                case .logout:
                    DangerModalButton(title: "退出登录") { store.confirmLogout() }
                }
            }
            .padding(16)
            .frame(maxWidth: 400)
            .background(AuroraPalette.white, in: RoundedRectangle(cornerRadius: 14))
            .overlay(RoundedRectangle(cornerRadius: 14).stroke(AuroraPalette.line, lineWidth: 1))
            .padding(16)
        }
    }
}

// MARK: - Shared Components

private struct AppleVideoLayerRepresentable: View {
    let engine: AuroraAppleStreamEngine
    var body: some View {
        #if canImport(UIKit)
        UIKitVideoLayerBridge(engine: engine)
        #else
        Color.clear
        #endif
    }
}

#if canImport(UIKit)
private struct UIKitVideoLayerBridge: UIViewRepresentable {
    let engine: AuroraAppleStreamEngine
    func makeUIView(context: Context) -> AppleTouchPencilVideoView {
        let view = AppleTouchPencilVideoView()
        view.engine = engine
        view.isMultipleTouchEnabled = true
        engine.displayLayer.frame = view.bounds
        view.layer.addSublayer(engine.displayLayer)
        return view
    }
    func updateUIView(_ uiView: AppleTouchPencilVideoView, context: Context) {
        uiView.engine = engine
        engine.displayLayer.frame = uiView.bounds
    }
}

private final class AppleTouchPencilVideoView: UIView {
    weak var engine: AuroraAppleStreamEngine?
    override func layoutSubviews() {
        super.layoutSubviews()
        engine?.displayLayer.frame = bounds
    }
    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
        forwardPencilIfNeeded(touches, eventType: 1); super.touchesBegan(touches, with: event)
    }
    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) {
        forwardPencilIfNeeded(touches, eventType: 2); super.touchesMoved(touches, with: event)
    }
    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) {
        forwardPencilIfNeeded(touches, eventType: 3); super.touchesEnded(touches, with: event)
    }
    private func forwardPencilIfNeeded(_ touches: Set<UITouch>, eventType: UInt8) {
        guard let engine, bounds.width > 1, bounds.height > 1 else { return }
        for touch in touches where touch.type == .pencil {
            let loc = touch.location(in: self)
            let nx = Float(min(1, max(0, loc.x / bounds.width)))
            let ny = Float(min(1, max(0, loc.y / bounds.height)))
            let pressure = touch.maximumPossibleForce > 0 ? Float(min(1, max(0, touch.force / touch.maximumPossibleForce))) : 0.5
            engine.sendApplePencil(eventType: eventType, normX: nx, normY: ny, pressure: pressure, altitudeRadians: Float(touch.altitudeAngle))
        }
    }
}
#endif

private struct WallpaperBackdropView: View {
    let wallpaperId: String
    var body: some View {
        let colors: [Color] = switch wallpaperId {
        case "baikal-piano", "baikal-accordion": [Color(red: 0.12, green: 0.25, blue: 0.42), Color(red: 0.28, green: 0.48, blue: 0.68)]
        case "sunset-sky": [Color(red: 0.25, green: 0.16, blue: 0.34), Color(red: 0.68, green: 0.35, blue: 0.28)]
        case "forest-path": [Color(red: 0.10, green: 0.26, blue: 0.22), Color(red: 0.22, green: 0.44, blue: 0.34)]
        default: [Color(red: 0.11, green: 0.24, blue: 0.45), Color(red: 0.24, green: 0.49, blue: 0.72)]
        }
        LinearGradient(colors: colors, startPoint: .topLeading, endPoint: .bottomTrailing)
    }
}

private struct AuroraAvatarView: View {
    let initial: String; let size: CGFloat; let fontSize: CGFloat
    var body: some View {
        Circle()
            .fill(AuroraPalette.avatarBg)
            .frame(width: size, height: size)
            .overlay(Text(String(initial.prefix(1))).font(.system(size: fontSize, weight: .semibold)).foregroundStyle(AuroraPalette.strongBlue))
    }
}

private struct EmptyStateCard: View {
    let systemIcon: String; let title: String; let subtitle: String
    var actionTitle: String? = nil; var action: (() -> Void)? = nil
    var body: some View {
        VStack(spacing: 10) {
            Image(systemName: systemIcon).font(.system(size: 30)).foregroundStyle(AuroraPalette.muted)
            Text(title).font(.system(size: 16, weight: .semibold)).foregroundStyle(AuroraPalette.ink)
            Text(subtitle).font(.system(size: 12)).foregroundStyle(AuroraPalette.muted).multilineTextAlignment(.center)
            if let actionTitle, let action {
                PrimaryModalButton(title: actionTitle, disabled: false, action: action)
            }
        }
        .padding(24)
        .frame(maxWidth: .infinity)
        .background(AuroraPalette.white, in: RoundedRectangle(cornerRadius: 12))
        .overlay(RoundedRectangle(cornerRadius: 12).stroke(AuroraPalette.line, lineWidth: 1))
    }
}

private struct SubpageHeader: View {
    let title: String; let onBack: () -> Void
    var body: some View {
        HStack(spacing: 4) {
            Button(action: onBack) {
                Image(systemName: "chevron.left").font(.system(size: 16, weight: .semibold)).foregroundStyle(AuroraPalette.ink).frame(width: 38, height: 38)
            }.buttonStyle(.plain)
            Text(title).font(.system(size: 20, weight: .bold)).foregroundStyle(AuroraPalette.ink).lineLimit(1)
            Spacer()
        }
    }
}

private struct ToggleRow: View {
    let title: String; @Binding var isOn: Bool
    var body: some View {
        HStack {
            Text(title).font(.system(size: 14)).foregroundStyle(AuroraPalette.ink)
            Spacer()
            Toggle("", isOn: $isOn).labelsHidden().tint(AuroraPalette.blue)
        }
        .padding(.horizontal, 8).frame(minHeight: 46)
    }
}

private struct SettingValueRow: View {
    let label: String; let value: String; let action: () -> Void
    var body: some View {
        Button(action: action) {
            HStack(spacing: 7) {
                Text(label).font(.system(size: 14)).foregroundStyle(AuroraPalette.ink)
                Spacer()
                if !value.isEmpty { Text(value).font(.system(size: 12)).foregroundStyle(AuroraPalette.muted).lineLimit(1) }
                Image(systemName: "chevron.right").font(.system(size: 12)).foregroundStyle(AuroraPalette.muted)
            }
            .padding(.horizontal, 8).frame(minHeight: 46).contentShape(Rectangle())
        }.buttonStyle(.plain)
    }
}

private struct ChoiceModalRow: View {
    let title: String; let selected: Bool; let action: () -> Void
    var body: some View {
        Button(action: action) {
            HStack {
                Text(title).font(.system(size: 13, weight: selected ? .semibold : .regular)).foregroundStyle(selected ? AuroraPalette.strongBlue : AuroraPalette.ink)
                Spacer()
                if selected { Image(systemName: "checkmark").font(.system(size: 13, weight: .bold)).foregroundStyle(AuroraPalette.strongBlue) }
            }
            .padding(.horizontal, 10).frame(minHeight: 44)
            .background(selected ? AuroraPalette.selected : AuroraPalette.white, in: RoundedRectangle(cornerRadius: 7))
        }.buttonStyle(.plain)
    }
}

private struct PrimaryModalButton: View {
    let title: String; let disabled: Bool; let action: () -> Void
    var body: some View {
        Button(action: action) {
            Text(title).font(.system(size: 14, weight: .semibold)).foregroundStyle(.white)
                .padding(.horizontal, 14).frame(minHeight: 42)
                .background(AuroraPalette.primarySolid.opacity(disabled ? 0.5 : 1.0), in: RoundedRectangle(cornerRadius: 8))
        }.buttonStyle(.plain).disabled(disabled)
    }
}

private struct SecondaryModalButton: View {
    let title: String; let action: () -> Void
    var body: some View {
        Button(action: action) {
            Text(title).font(.system(size: 13, weight: .medium)).foregroundStyle(AuroraPalette.ink)
                .padding(.horizontal, 12).frame(minHeight: 40)
                .background(AuroraPalette.frame, in: RoundedRectangle(cornerRadius: 8))
        }.buttonStyle(.plain)
    }
}

private struct DangerModalButton: View {
    let title: String; let action: () -> Void
    var body: some View {
        Button(action: action) {
            Text(title).font(.system(size: 13, weight: .semibold)).foregroundStyle(AuroraPalette.dangerText)
                .padding(.horizontal, 12).frame(minHeight: 40)
                .background(AuroraPalette.dangerFill, in: RoundedRectangle(cornerRadius: 8))
        }.buttonStyle(.plain)
    }
}
