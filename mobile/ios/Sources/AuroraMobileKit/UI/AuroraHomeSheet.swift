// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI

private struct DeviceAddress: Identifiable {
    let id: String
    let value: String

    init?(_ label: String, _ source: String?) {
        guard let address = source?.trimmingCharacters(in: .whitespacesAndNewlines),
              !address.isEmpty else { return nil }
        id = label
        value = address
    }
}

struct HomeSheet: View {
    @ObservedObject var store: AuroraMobileStore
    let kind: SheetKind
    let onCopy: (String) -> Void
    let onOpenURL: (String) -> Void
    let addAccount: () -> Void
    @State private var hostIpDraft = ""
    @State private var addressesOpen = false
    @State private var removing = false

    // A refresh can remove the original selection. Never act on the first other device.
    private var device: AuroraDevice? {
        if store.currentView == .stream { return store.activeSession?.device }
        return store.devices.first { $0.id == store.selectedDeviceId }
    }

    private var title: String {
        switch kind {
        case .deviceMore:
            if addressesOpen { return "复制 IP 地址" }
            if removing { return "从列表移除" }
            return device?.name ?? "设备不可用"
        case .devicePower:
            guard let device, let action = store.pendingPowerAction else { return "电源操作" }
            return "要\(action.label)「\(device.name)」吗？"
        case .feedback: return "反馈"
        case .addAccount: return "添加 Tailscale 账户"
        default: return kind.defaultTitle
        }
    }

    var body: some View {
        CenteredDialog(title: title, back: addressesOpen ? returnToTools : nil,
                       allowContentDrag: kind != .addHost, dismiss: store.closeSheet) {
            switch kind {
            case .deviceMore, .deviceApps, .devicePower:
                if let device {
                    deviceContent(device)
                } else {
                    note("设备已不在列表中，请关闭后刷新。")
                }
            case .addHost:
                TextField("电脑局域网 IP，例如 192.168.31.204", text: $hostIpDraft)
                    .textFieldStyle(.roundedBorder).font(.system(size: 14))
                    .autocorrectionDisabled()
                    .padding(.horizontal, 8).frame(minHeight: 44)
                actions {
                    PrimaryModalButton(title: "连接并添加",
                                       disabled: hostIpDraft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty) {
                        store.addDirectHost(hostIpDraft)
                    }
                }
            case .feedback:
                HomeRow(title: "blowingwind05@mail.ustc.edu.cn", icon: .mail) {
                    open("mailto:blowingwind05@mail.ustc.edu.cn")
                }
                HomeRow(title: "GitHub Issues", icon: .github) {
                    open("https://github.com/blowingwind05/Aurora/issues")
                }
            case .logout:
                note("退出后，需要重新登录才能通过 Tailscale 连接设备。")
                actions { DangerModalButton(title: "退出登录", action: store.confirmLogout) }
            case .addAccount:
                note("在浏览器登录 Tailscale 并完成授权后，返回 Aurora。")
                actions {
                    PrimaryModalButton(title: "前往登录", disabled: store.accountRefreshing, action: addAccount)
                }
            case .screensaver:
                ForEach([WallpaperChoice.auroraDefault] + WallpaperChoice.builtInPresets) { wallpaper in
                    ChoiceModalRow(title: wallpaper.title, selected: store.draftWallpaper.id == wallpaper.id) {
                        store.draftWallpaper = wallpaper
                    }
                }
                actions {
                    PrimaryModalButton(title: "保存", disabled: store.savingWallpaper,
                                       action: store.savePrivacyScreensaver)
                }
            case .disconnect:
                actions(cancel: "继续远控") {
                    DangerModalButton(title: "断开远控", action: store.disconnectStream)
                }
            }
        }
    }

    private func canRequest(_ action: PowerActionKind, for target: AuroraDevice) -> Bool {
        guard target.online else { return false }
        if let session = store.activeSession {
            guard session.device.id == target.id, !session.watchOnly else { return false }
            // The active session also supports lock via its existing input channel.
            if action == .lock { return true }
        }
        return target.supportsPower
    }

    @ViewBuilder private func deviceContent(_ target: AuroraDevice) -> some View {
        if kind == .devicePower {
            if let action = store.pendingPowerAction, canRequest(action, for: target) {
                if action == .lock {
                    note("锁定后，需在电脑上解锁才能继续操作。")
                } else {
                    note(action == .shutdown
                        ? "关机将断开当前连接。重新开机后才能再次连接，请先保存远端工作。"
                        : "\(action.label)将断开当前连接，请先保存远端工作。")
                }
                actions {
                    DangerModalButton(title: "确认\(action.label)") {
                        guard let device, device.id == target.id, canRequest(action, for: device),
                              store.pendingPowerAction == action else { return }
                        store.confirmPower()
                    }
                }
            } else {
                note("设备离线或不支持此电源操作。")
            }
        } else if kind == .deviceApps {
            ForEach(target.apps) { app in
                ChoiceModalRow(title: app.title, selected: false) {
                    store.enterStream(device: target, watchOnly: false, app: app)
                }
                .disabled(!target.online || !target.canStream)
            }
        } else if removing {
            note("要从本机列表移除「\(target.name)」吗？")
            actions { DangerModalButton(title: "移除") { store.removeDevice(target) } }
        } else {
            tools(target)
        }
    }

    @ViewBuilder private func tools(_ target: AuroraDevice) -> some View {
        let addresses = [
            DeviceAddress("局域网", target.lanAddress),
            DeviceAddress("Tailscale", target.tailscaleAddress),
            DeviceAddress("公网 IPv6", target.publicIPv6)
        ].compactMap { $0 }
        if addressesOpen {
            ForEach(addresses) { address in
                Button {
                    store.closeSheet()
                    onCopy(address.value)
                } label: {
                    HStack {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(address.id).font(.system(size: 13.5, weight: .semibold))
                            Text(address.value).font(.system(size: 12, design: .monospaced))
                                .foregroundStyle(AuroraPalette.muted)
                        }
                        Spacer()
                        HomeIcon.copy.image().foregroundStyle(AuroraPalette.muted)
                    }
                    .multilineTextAlignment(.leading)
                    .padding(.horizontal, 8).padding(.vertical, 6)
                    .frame(minHeight: 52).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityHint("复制地址")
            }
            if addresses.isEmpty { note("暂无可复制的地址。") }
        } else {
            HomeRow(title: "复制 IP 地址", icon: .copy, value: "\(addresses.count) 个",
                    next: true, enabled: !addresses.isEmpty) { addressesOpen = true }
            HomeRow(title: "自动解锁", icon: .key, value: "暂不支持", enabled: false) {}
            let power = target.online && target.supportsPower
            HomeRow(title: "重启", icon: .restart, enabled: power) { store.requestPower(.restart) }
            HomeRow(title: "关机", icon: .power, enabled: power) { store.requestPower(.shutdown) }
            if target.online && !target.supportsPower {
                note("此设备未提供电源控制。")
            }
            Button { removing = true } label: {
                Text("从列表移除").font(.system(size: 14))
                    .foregroundStyle(AuroraPalette.destructiveText)
                    .padding(.horizontal, 8)
                    .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
        }
    }

    private func returnToTools() { addressesOpen = false }

    private func open(_ address: String) {
        store.closeSheet()
        onOpenURL(address)
    }

    private func note(_ message: String) -> some View {
        Text(message).font(.system(size: 13)).foregroundStyle(AuroraPalette.muted)
            .fixedSize(horizontal: false, vertical: true)
            .padding(.horizontal, 8).padding(.top, 4).padding(.bottom, 10)
    }

    private func actions<Content: View>(cancel: String = "取消", @ViewBuilder confirm: () -> Content) -> some View {
        HStack(spacing: 8) {
            Spacer(minLength: 0)
            SecondaryModalButton(title: cancel, action: store.closeSheet)
            confirm()
        }
        .padding(8)
    }
}

private extension PowerActionKind {
    var label: String {
        switch self {
        case .restart: return "重启"
        case .shutdown: return "关机"
        default: return rawValue
        }
    }
}
