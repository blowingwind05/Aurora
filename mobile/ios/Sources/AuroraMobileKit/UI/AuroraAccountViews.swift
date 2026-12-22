// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI

struct TailnetSignIn: View {
    @ObservedObject var store: AuroraMobileStore
    let devices: Bool

    var body: some View {
        VStack(spacing: 12) {
            HomeAvatar(account: nil, size: 35, fontSize: 0)
            Text(devices ? "登录后连接设备" : "登录 Tailscale")
                .font(.system(size: 17, weight: .bold))
            Text(devices ? "用 Tailscale 登录，查看自己的设备。" : "登录后可查看并连接自己的设备。")
                .font(.system(size: 13)).foregroundStyle(AuroraPalette.muted)
            if store.accountRefreshing {
                ProgressView("正在读取账户状态").controlSize(.small)
            } else if store.signedIn {
                Text("暂未读取到账户信息，请刷新状态。").font(.footnote)
            } else {
                PrimaryModalButton(title: "登录 Tailscale", disabled: false, login: true, action: store.signIn)
            }
        }
        .multilineTextAlignment(.center)
        .padding(12).frame(maxWidth: .infinity, minHeight: 220).homeCard()
    }
}

struct TailscaleAccountView: View {
    @ObservedObject var store: AuroraMobileStore
    let onCopy: (String) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            HomeHeader(title: "Tailscale 账户", refreshLabel: "刷新 Tailscale 状态",
                       refreshing: store.accountRefreshing, refresh: store.refreshAccount)
            if let account = store.confirmedHomeAccount {
                identity(account)
                network(account)
                Button { store.openSheet(.logout) } label: {
                    HStack(spacing: 7) {
                        HomeIcon.logout.image(17)
                        Text("退出登录").font(.system(size: 14, weight: .semibold))
                    }
                    .foregroundStyle(AuroraPalette.destructiveText)
                    .frame(maxWidth: .infinity, minHeight: 48).homeCard()
                }
                .buttonStyle(.plain)
                .dialogTrigger(store.activeSheet == .logout)
                .padding(.top, 4)
            } else if let message = store.home.phase.message {
                if let preview = store.home.preview {
                    identity(preview, pending: true).disabled(true)
                }
                if store.home.preview == nil || store.home.phase != .checking {
                    ProgressView(message).frame(maxWidth: .infinity).padding()
                }
            } else if store.home.phase == .signedOut {
                TailnetSignIn(store: store, devices: false)
            }
        }
    }

    private var connected: some View {
        HStack(spacing: 4) {
            Circle().frame(width: 6, height: 6)
            Text("已连接").font(.system(size: 11))
        }
        .foregroundStyle(AuroraPalette.statusOnline)
    }

    private func identity(_ account: AccountProfile, pending: Bool = false) -> some View {
        Button { store.navigate(.accounts) } label: {
            HStack(spacing: 12) {
                HomeAvatar(account: account, size: 60, fontSize: 22, cached: store.home.avatar)
                VStack(alignment: .leading, spacing: 3) {
                    let name = Text(account.name).font(.system(size: 18, weight: .bold))
                    if pending {
                        name
                    } else {
                        ViewThatFits(in: .horizontal) {
                            HStack(spacing: 7) { name; connected }.fixedSize()
                            VStack(alignment: .leading, spacing: 2) { name; connected }
                        }
                    }
                    if !account.login.isEmpty {
                        Text(account.login).font(.system(size: 12)).foregroundStyle(AuroraPalette.muted)
                    }
                }
                Spacer(minLength: 0)
                if !pending { HomeIcon.next.image(16).foregroundStyle(AuroraPalette.muted) }
            }
            .multilineTextAlignment(.leading)
            .padding(15).homeCard()
        }
        .buttonStyle(.plain)
        .accessibilityHint("切换或添加 Tailscale 账户")
    }

    private func network(_ account: AccountProfile) -> some View {
        let address = account.address.trimmingCharacters(in: .whitespacesAndNewlines)
        return VStack(alignment: .leading, spacing: 10) {
            Text("网络").font(.system(size: 14, weight: .semibold)).accessibilityAddTraits(.isHeader)
            HStack(alignment: .top, spacing: 10) {
                VStack(alignment: .leading, spacing: 0) {
                    Text("所属网络").font(.system(size: 11)).foregroundStyle(AuroraPalette.muted)
                    Text(account.network.isEmpty ? "暂无" : account.network)
                        .font(.system(size: 13, weight: .semibold)).frame(minHeight: 36)
                }
                .frame(maxWidth: .infinity, alignment: .leading)
                VStack(alignment: .leading, spacing: 0) {
                    Text("本机 Tailscale 地址").font(.system(size: 11)).foregroundStyle(AuroraPalette.muted)
                    if address.isEmpty {
                        Text("暂无").font(.system(size: 13)).frame(minHeight: 36)
                    } else {
                        Button { onCopy(address) } label: {
                            HStack(spacing: 2) {
                                Text(address).font(.system(size: 13, weight: .semibold))
                                HomeIcon.copy.image(15).foregroundStyle(AuroraPalette.muted)
                                    .frame(width: 44, height: 44)
                            }
                            .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .accessibilityLabel("复制本机 Tailscale 地址")
                        .accessibilityValue(address)
                        .padding(.vertical, -4)
                    }
                }
                .frame(maxWidth: .infinity, alignment: .leading)
            }
        }
        .padding(13).homeCard()
    }
}

struct SwitchAccountView: View {
    @ObservedObject var store: AuroraMobileStore
    let onSwitch: (AccountProfile) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            SubpageHeader(title: "切换账户") { store.navigate(.account) }
            HomeHeading(title: "已添加的账户")
            VStack(spacing: 0) {
                ForEach(store.accounts) { account in
                    option(account)
                }
            }
            .padding(6).homeCard()
            Button { store.openSheet(.addAccount) } label: {
                HStack(spacing: 10) {
                    HomeIcon.plus.image(20)
                    Text("添加账户").font(.system(size: 15))
                    Spacer()
                    if store.accountRefreshing { ProgressView().controlSize(.small) }
                    else { HomeIcon.next.image(16).foregroundStyle(AuroraPalette.muted) }
                }
                .foregroundStyle(AuroraPalette.strongBlue)
                .padding(.horizontal, 13).frame(minHeight: 48).homeCard()
            }
            .buttonStyle(.plain)
            .disabled(store.switchingAccountId != nil || store.accountRefreshing)
            .dialogTrigger(store.activeSheet == .addAccount)
            .padding(.top, 14)
        }
    }

    private func option(_ account: AccountProfile) -> some View {
        let current = store.signedIn && store.activeAccount?.id == account.id
        let switching = store.switchingAccountId == account.id
        let detail = [account.login, account.network].filter { !$0.isEmpty }.joined(separator: " · ")
        return Button { onSwitch(account) } label: {
            HStack(spacing: 10) {
                HomeAvatar(account: account, size: 38, fontSize: 15)
                VStack(alignment: .leading, spacing: 3) {
                    Text(account.name).font(.system(size: 15, weight: .semibold))
                    if !detail.isEmpty {
                        Text(detail).font(.system(size: 12)).foregroundStyle(AuroraPalette.muted)
                    }
                }
                Spacer(minLength: 0)
                if switching {
                    ProgressView().controlSize(.small).accessibilityLabel("正在切换")
                } else if current {
                    HomeIcon.check.image(17).foregroundStyle(AuroraPalette.blue)
                }
            }
            .multilineTextAlignment(.leading)
            .padding(.horizontal, 8).padding(.vertical, 7).frame(minHeight: 60)
            .background(current ? AuroraPalette.selected : AuroraPalette.clear, in: RoundedRectangle(cornerRadius: 7))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .disabled(current || store.switchingAccountId != nil || store.accountRefreshing)
        .accessibilityAddTraits(current ? .isSelected : [])
    }
}
