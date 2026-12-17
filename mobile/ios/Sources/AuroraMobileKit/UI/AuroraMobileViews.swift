// SPDX-License-Identifier: GPL-3.0-only
import PhotosUI
import SwiftUI
import UniformTypeIdentifiers
#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

@MainActor
public struct AuroraMobileRootView: View {
    @StateObject private var store = AuroraMobileStore()
    @Environment(\.openURL) private var openURL
    @Environment(\.scenePhase) private var scenePhase
    @State private var preference: HomePreference?
    @State private var portFromDevice = false
    @State private var switchingTo: String?
    @State private var addingFrom: String?

    public init() {}

    private var dialogOpen: Bool { store.activeSheet != nil || preference != nil }

    public var body: some View {
        ZStack(alignment: .bottom) {
            AuroraPalette.paper.ignoresSafeArea()
            content
                .disabled(dialogOpen)
                .allowsHitTesting(!dialogOpen)
                .accessibilityHidden(dialogOpen)

            if let kind = store.activeSheet {
                HomeSheet(store: store, kind: kind, onCopy: copyText, onOpenURL: launchURL) {
                    let previous = store.activeAccount?.id
                    store.confirmAddAccount()
                    if store.activeSheet == nil { addingFrom = previous }
                }
                .id(kind)
            } else if let preference {
                PreferenceDialog(store: store, preference: preference) { self.preference = nil }
            }

            if let toast = store.toastMessage {
                Text(toast)
                    .font(.system(size: 12)).foregroundStyle(.white)
                    .multilineTextAlignment(.center)
                    .padding(.horizontal, 12).padding(.vertical, 7)
                    .background(AuroraPalette.toastBg, in: RoundedRectangle(cornerRadius: 10))
                    .padding(.horizontal, 16)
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
        .onChange(of: store.accountRefreshing) { refreshing in
            if !refreshing { confirmAccountChange() }
        }
        .onChange(of: store.activeAccount?.id) { _ in
            if !store.accountRefreshing { confirmAccountChange() }
        }
        .onChange(of: store.currentView) { page in
            preference = nil
            if page != .accounts { addingFrom = nil }
            if page != .account { switchingTo = nil }
        }
    }

    // The browser returning or the profile request finishing alone does not confirm a login.
    private func confirmAccountChange() {
        guard store.signedIn, let account = store.activeAccount else { return }
        if switchingTo == account.id, store.currentView == .account {
            store.showToast("已切换至「\(account.name)」")
            switchingTo = nil
        } else if let addingFrom, account.id != addingFrom, store.currentView == .accounts {
            self.addingFrom = nil
            store.navigate(.account)
            store.showToast("已添加「\(account.name)」")
        }
    }

    @ViewBuilder private var content: some View {
        if store.currentView == .stream, let session = store.activeSession {
            AuroraStreamView(
                store: store,
                session: session,
                onPullClipboard: pullClipboard,
                onPushClipboard: { store.pushLocalClipboard(readPasteboard()) }
            )
        } else {
            VStack(spacing: 0) {
                ScrollView {
                    page
                        .frame(maxWidth: 640, alignment: .leading)
                        .padding(.top, 14).padding(.horizontal, 16).padding(.bottom, 16)
                        .frame(maxWidth: .infinity)
                }
                .id(store.currentView)
                .simultaneousGesture(edgeBack)
                .accessibilityAction(.escape) { goBack() }
                HomeTabs(store: store, portFromDevice: portFromDevice) { view in store.navigate(view) }
            }
            .foregroundStyle(AuroraPalette.ink)
        }
    }

    private var edgeBack: some Gesture {
        DragGesture(minimumDistance: 16).onEnded { drag in
            let dx = drag.translation.width
            guard !dialogOpen, drag.startLocation.x < 28, dx > abs(drag.translation.height) * 1.5,
                  dx > 72 || (dx > 32 && drag.predictedEndTranslation.width > 135) else { return }
            goBack()
        }
    }

    private func goBack() {
        switch store.currentView {
        case .accounts: store.navigate(.account)
        case .settings, .about: store.navigate(.more)
        case .portForward: store.navigate(portFromDevice ? .devices : .more)
        case .terminal, .fileHub: store.navigate(.devices)
        default: break
        }
    }

    @ViewBuilder private var page: some View {
        let device = store.devices.first { $0.id == store.selectedDeviceId }
        switch store.currentView {
        case .devices:
            DevicesView(store: store) { target in
                portFromDevice = true
                store.navigate(.portForward, deviceId: target.id)
            }
        case .terminal, .fileHub, .portForward:
            if store.currentView == .portForward {
                AuroraPortForwardView(
                    store: store, device: device, onBack: goBack,
                    onOpenBrowser: { port in launchURL("http://127.0.0.1:\(port)") },
                    onCopy: copyText
                )
            } else if let device, store.currentView == .terminal {
                AuroraTerminalView(store: store, device: device)
            } else if let device {
                AuroraFileClipboardView(store: store, device: device,
                    onPullClipboard: pullClipboard, onPushClipboard: { store.pushLocalClipboard(readPasteboard()) })
            } else {
                SubpageHeader(title: "设备不可用", onBack: goBack)
            }
        case .account:
            TailscaleAccountView(store: store, onCopy: copyText)
        case .accounts:
            SwitchAccountView(store: store) { account in
                addingFrom = nil
                switchingTo = account.id
                store.switchAccount(account)
            }
        case .more:
            MoreView(store: store, onOpenURL: launchURL) {
                portFromDevice = false
                store.navigate(.portForward)
            }
        case .settings:
            HomeSettings(store: store, preference: $preference)
        case .about:
            AboutView(store: store, onOpenURL: launchURL)
        case .stream:
            EmptyView()
        }
    }

    private func pullClipboard() {
        Task {
            let remote = await store.pullRemoteClipboard()
            if !remote.isEmpty { writePasteboard(remote) }
        }
    }

    private func launchURL(_ raw: String) {
        guard let encoded = raw.addingPercentEncoding(withAllowedCharacters: .urlFragmentAllowed.union(CharacterSet(charactersIn: "#"))),
              let url = URL(string: encoded) else {
            store.showToast("链接无效")
            return
        }
        openURL(url) { opened in
            if !opened { store.showToast("无法打开链接，请检查本机可用的应用。") }
        }
    }

    private func copyText(_ text: String) {
        writePasteboard(text)
        store.showToast("已复制地址")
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

// MARK: - Device tools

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
    let device: AuroraDevice?
    let onBack: () -> Void
    let onOpenBrowser: (Int) -> Void
    let onCopy: (String) -> Void
    @State private var label = "本地开发服务"
    @State private var remotePort = "8080"
    @State private var localPort = "18080"

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            SubpageHeader(title: "端口映射", onBack: onBack)
            Text(device?.name ?? "请从设备卡片选择在线电脑")
                .font(.system(size: 14, weight: .semibold))
            VStack(alignment: .leading, spacing: 8) {
                HStack(spacing: 8) {
                    TextField("名称", text: $label).textFieldStyle(.roundedBorder)
                    TextField("远端端口", text: $remotePort).textFieldStyle(.roundedBorder)
                    TextField("本地端口", text: $localPort).textFieldStyle(.roundedBorder)
                }
                PrimaryModalButton(title: "启动本地转发", disabled: device?.online != true || Int(remotePort) == nil) {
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
                        Button { onCopy("127.0.0.1:\(rule.localPort)") } label: {
                            Text("127.0.0.1:\(rule.localPort) → \(rule.targetHost):\(rule.remotePort)")
                                .font(.system(size: 11, design: .monospaced)).foregroundStyle(AuroraPalette.muted)
                        }
                        .accessibilityHint("复制本机地址")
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
    @State private var photo: PhotosPickerItem?

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            SubpageHeader(title: "\(device.name) · 文件与剪贴板") { store.navigate(.devices) }
            PhotosPicker(selection: $photo, matching: .images) {
                HStack {
                    HomeIcon.folderSync.image()
                    Text("选择照片并发送到电脑").font(.system(size: 14))
                    Spacer()
                    if photo != nil { ProgressView().controlSize(.small) }
                }
                .padding(.horizontal, 14).frame(minHeight: 48).homeCard()
            }
            .buttonStyle(.plain)
            .disabled(photo != nil || !device.online)
            .task(id: photo) {
                guard let item = photo else { return }
                let data = try? await item.loadTransferable(type: Data.self)
                guard !Task.isCancelled, store.currentView == .fileHub,
                      store.selectedDeviceId == device.id else { return }
                photo = nil
                guard let data, !data.isEmpty else {
                    store.showToast("无法读取所选照片")
                    return
                }
                let ext = item.supportedContentTypes.first?.preferredFilenameExtension ?? "jpg"
                store.uploadFileData(fileName: "Photo_\(UUID().uuidString).\(ext)", data: data)
            }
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

// MARK: - Shared buttons

struct ChoiceModalRow: View {
    let title: String; let selected: Bool; let action: () -> Void
    var body: some View {
        Button(action: action) {
            HStack {
                Text(title).font(.system(size: 14, weight: selected ? .semibold : .regular)).foregroundStyle(selected ? AuroraPalette.strongBlue : AuroraPalette.ink)
                Spacer()
                if selected { HomeIcon.check.image(15).foregroundStyle(AuroraPalette.strongBlue) }
            }
            .padding(.horizontal, 10).frame(minHeight: 44)
            .background(selected ? AuroraPalette.selected : AuroraPalette.white, in: RoundedRectangle(cornerRadius: 7))
        }.buttonStyle(.plain).accessibilityAddTraits(selected ? .isSelected : [])
    }
}

struct PrimaryModalButton: View {
    let title: String; let disabled: Bool; let action: () -> Void
    var body: some View {
        Button(action: action) {
            Text(title).font(.system(size: 14, weight: .semibold)).foregroundStyle(.white)
                .padding(.horizontal, 14).frame(minHeight: 44)
                .background(AuroraPalette.primarySolid.opacity(disabled ? 0.5 : 1.0), in: RoundedRectangle(cornerRadius: 8))
        }.buttonStyle(.plain).disabled(disabled)
    }
}

struct SecondaryModalButton: View {
    let title: String; let action: () -> Void
    var body: some View {
        Button(action: action) {
            Text(title).font(.system(size: 13, weight: .medium)).foregroundStyle(AuroraPalette.ink)
                .padding(.horizontal, 12).frame(minHeight: 44)
                .background(AuroraPalette.frame, in: RoundedRectangle(cornerRadius: 8))
        }.buttonStyle(.plain)
    }
}

struct DangerModalButton: View {
    let title: String; let action: () -> Void
    var body: some View {
        Button(action: action) {
            Text(title).font(.system(size: 13, weight: .semibold)).foregroundStyle(AuroraPalette.dangerText)
                .padding(.horizontal, 12).frame(minHeight: 44)
                .background(AuroraPalette.dangerFill, in: RoundedRectangle(cornerRadius: 8))
        }.buttonStyle(.plain)
    }
}
