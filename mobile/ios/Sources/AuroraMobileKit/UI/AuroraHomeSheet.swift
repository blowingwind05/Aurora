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

@MainActor
struct HomeSheet: View {
    @ObservedObject var store: AuroraMobileStore
    let kind: SheetKind
    let onCopy: (String) -> Void
    let onOpenURL: (String) -> Void
    let addAccount: () -> Void
    @State private var addressesOpen = false
    @State private var unlockOpen = false
    @State private var removal: OfflineDeviceRemoval?
    @FocusState private var cancelFocused: Bool

    // A refresh can remove the original selection. Never act on the first other device.
    private var device: AuroraDevice? {
        if store.currentView == .stream { return store.activeSession?.device }
        return store.devices.first { $0.id == store.selectedDeviceId }
    }

    private var title: String {
        switch kind {
        case .deviceMore:
            if let removal { return "要移除「\(removal.name)」吗？" }
            if addressesOpen { return "复制 IP 地址" }
            if unlockOpen { return "自动解锁" }
            return device?.name ?? "设备不可用"
        case .unlockPassword:
            return device.map { store.hasUnlockPassword(for: $0) } == true ? "更新解锁密码" : "设置解锁密码"
        case .devicePower:
            guard let device, let action = store.pendingPowerAction else { return "电源操作" }
            return "要\(action.label)「\(device.name)」吗？"
        case .feedback: return "反馈"
        case .addAccount: return "添加 Tailscale 账户"
        default: return kind.defaultTitle
        }
    }

    var body: some View {
        CenteredDialog(title: title, back: backAction,
                       passwordLayout: unlockOpen || kind == .unlockPassword,
                       focusClose: removal == nil,
                       dismiss: store.closeSheet) {
            sheetContent
        }
        .onChange(of: removalTarget) { current in
            if let removal, current != removal { store.closeSheet() }
        }
    }

    private var removalTarget: OfflineDeviceRemoval? {
        guard kind == .deviceMore, let device else { return nil }
        return store.offlineRemoval(for: device)
    }

    private var backAction: (() -> Void)? {
        if addressesOpen { return returnToTools }
        return nil
    }

    @ViewBuilder private var sheetContent: some View {
        switch kind {
        case .deviceMore, .devicePower:
            if let device {
                deviceContent(device)
            } else {
                note("设备已不在列表中，请关闭后刷新。")
            }
        case .unlockPassword:
            if let device, let key = store.unlockSecretKey(for: device) {
                UnlockPasswordEditor(store: store, device: device, key: key,
                                     inStream: true, enableOnSave: store.unlockEnableOnSave, done: store.closeSheet)
                    .id(key)
            } else {
                note("无法确认当前设备身份。")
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
                PrimaryModalButton(title: "前往登录", disabled: store.accountRefreshing, login: true, action: addAccount)
            }
        case .screensaver:
            ForEach(WallpaperChoice.screensavers) { wallpaper in
                ChoiceModalRow(title: wallpaper.title, selected: store.draftWallpaper.id == wallpaper.id) {
                    store.draftWallpaper = wallpaper
                    store.clearWallpaperFeedback()
                }
            }
            actions {
                PrimaryModalButton(title: store.wallpaperButtonTitle, disabled: store.savingWallpaper || store.activeSession == nil,
                                   action: store.savePrivacyScreensaver)
            }
        case .disconnect:
            actions(cancel: "继续远控") {
                DangerModalButton(title: "断开远控", action: store.disconnectStream)
            }
        }
    }

    @ViewBuilder private func deviceContent(_ target: AuroraDevice) -> some View {
        if kind == .devicePower {
            if let action = store.pendingPowerAction, store.canRequestPower(target) {
                if action == .lock {
                    note("远端设备将进入锁屏状态。")
                } else {
                    note(action == .shutdown
                        ? "关机将断开当前连接。重新开机后才能再次连接，请先保存远端工作。"
                        : "\(action.label)将断开当前连接，请先保存远端工作。")
                }
                actions {
                    DangerModalButton(title: "确认\(action.label)") {
                        guard let device, device.id == target.id, store.canRequestPower(device),
                              store.pendingPowerAction == action else { return }
                        store.confirmPower()
                    }
                }
            } else {
                note("设备离线或不支持此电源操作。")
            }
        } else if let removal {
            Text("这台电脑再次上线时，会自动回到设备列表。")
                .font(.system(size: 14)).foregroundStyle(AuroraPalette.muted)
                .fixedSize(horizontal: false, vertical: true)
                .padding(.horizontal, 8).padding(.top, 4)
            Button {
                onOpenURL("https://login.tailscale.com/admin/machines")
            } label: {
                HStack(spacing: 3) {
                    Text("前往 Tailscale 管理设备")
                    HomeIcon.external.image(14).rotationEffect(.degrees(-45))
                }
                .font(.system(size: 14)).foregroundStyle(AuroraPalette.blue)
                .padding(.horizontal, 8).frame(minHeight: 36).contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityAddTraits(.isLink)
            actions {
                DangerModalButton(title: "移除") { store.removeOfflineDevice(removal) }
                    .disabled(store.accountRefreshing || removalTarget != removal)
            }
        } else if unlockOpen {
            if let key = store.unlockSecretKey(for: target) {
                UnlockPasswordEditor(store: store, device: target, key: key, done: returnToTools)
                    .id(key)
            } else {
                note("无法确认当前设备身份。")
            }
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
            let saved = store.hasUnlockPassword(for: target)
            HomeRow(title: "自动解锁", icon: .key,
                    value: saved ? (store.autoUnlockEnabled(for: target) ? "已开启" : "已保存") : "未设置",
                    next: true, enabled: store.unlockSecretKey(for: target) != nil) { unlockOpen = true }
            let power = store.canRequestPower(target)
            HomeRow(title: "锁屏", icon: .lock, enabled: power) { store.requestPower(.lock) }
            HomeRow(title: "重启", icon: .restart, enabled: power) { store.requestPower(.restart) }
            HomeRow(title: "关机", icon: .power, enabled: power) { store.requestPower(.shutdown) }
            if target.online && !target.supportsPower {
                note("此设备未提供电源控制。")
            }
            if let request = removalTarget {
                Rectangle().fill(AuroraPalette.line).frame(height: 1).padding(.vertical, 4)
                Button {
                    removal = request
                } label: {
                    HStack(spacing: 9) {
                        StreamIcon(.trash, size: 18)
                        Text("移除设备").font(.system(size: 14))
                        Spacer(minLength: 0)
                    }
                    .foregroundStyle(AuroraPalette.destructiveText)
                    .padding(.horizontal, 8).frame(minHeight: 44).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
            }
        }
    }

    private func returnToTools() { addressesOpen = false; unlockOpen = false }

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
                .focused($cancelFocused)
                .onAppear { if removal != nil { cancelFocused = true } }
            confirm()
        }
        .padding(8)
    }
}

@MainActor
private struct UnlockPasswordEditor: View {
    @ObservedObject var store: AuroraMobileStore
    let device: AuroraDevice
    let key: AuroraUnlockSecretKey
    let inStream: Bool
    let done: () -> Void
    @State private var enabled: Bool
    @State private var password = ""
    @FocusState private var fieldFocused: Bool
    @State private var revealed = false
    @State private var error: String?

    init(store: AuroraMobileStore, device: AuroraDevice, key: AuroraUnlockSecretKey,
         inStream: Bool = false, enableOnSave: Bool = false, done: @escaping () -> Void) {
        self.store = store
        self.device = device
        self.key = key
        self.inStream = inStream
        self.done = done
        _enabled = State(initialValue: enableOnSave || store.autoUnlockEnabled(for: device))
    }

    var body: some View {
        let saved = store.hasUnlockPassword(for: device)
        let placeholder = saved ? (inStream ? "输入新密码" : "留空保留原密码") : "输入锁屏密码或 PIN"
        let shape = RoundedRectangle(cornerRadius: 10)
        VStack(alignment: .leading, spacing: 8) {
            if !inStream {
                Toggle("锁屏时自动解锁", isOn: $enabled)
                    .tint(AuroraPalette.blue)
                    .frame(minHeight: 44)
            }
            HStack(spacing: 0) {
                Group {
                    if revealed {
                        TextField(placeholder, text: $password)
                    } else {
                        SecureField(placeholder, text: $password)
                    }
                }
                .textFieldStyle(.plain)
                .focused($fieldFocused)
                .autocorrectionDisabled()
                #if os(iOS)
                .textInputAutocapitalization(.never)
                #endif
                Button { revealed.toggle() } label: {
                    Image(systemName: revealed ? "eye.slash" : "eye")
                        .foregroundStyle(AuroraPalette.muted)
                        .frame(width: 44, height: 44)
                }
                .buttonStyle(.plain)
                .accessibilityLabel(revealed ? "隐藏密码" : "显示密码")
            }
            .padding(.leading, 12)
            .frame(minHeight: 46)
            .background(fieldFocused ? AuroraPalette.white : AuroraPalette.paper, in: shape)
            .overlay(shape.strokeBorder(fieldFocused ? AuroraPalette.blue : AuroraPalette.line))
            if !password.isEmpty && !validUnlockPassword(password) {
                Text("密码须为 1–512 字节的可打印文字")
                    .font(.system(size: 12)).foregroundStyle(AuroraPalette.dangerText)
            }
            if let error {
                Text(error).font(.system(size: 12)).foregroundStyle(AuroraPalette.dangerText)
            }
            HStack {
                if saved {
                    Button {
                        do {
                            try store.clearUnlockPassword(for: device, expectedKey: key)
                            password = ""
                            enabled = false
                            error = nil
                        } catch { self.error = error.localizedDescription }
                    } label: {
                        Text("清除密码")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(AuroraPalette.dangerText)
                            .frame(minHeight: 44)
                            .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                }
                Spacer(minLength: 0)
                PrimaryModalButton(title: "保存",
                                   disabled: password.isEmpty ? !saved : !validUnlockPassword(password)) {
                    do {
                        if password.isEmpty {
                            try store.saveUnlockPreference(enabled, for: device, expectedKey: key)
                        } else {
                            try store.saveUnlockPassword(password, for: device, expectedKey: key, enable: enabled)
                        }
                        password = ""
                        done()
                    } catch { self.error = error.localizedDescription }
                }
            }
            .padding(.top, 10)
        }
        .font(.system(size: 15))
        .padding(.top, inStream ? 10 : 0)
        .onDisappear { password = "" }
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
