// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI
import UniformTypeIdentifiers

private let repository = "https://github.com/blowingwind05/Aurora"

struct AuroraLogDocument: FileDocument {
    static var readableContentTypes: [UTType] { [.plainText] }
    let data: Data

    init(data: Data) { self.data = data }

    init(configuration: ReadConfiguration) throws {
        guard let bytes = configuration.file.regularFileContents else { throw CocoaError(.fileReadCorruptFile) }
        data = bytes
    }

    func fileWrapper(configuration: WriteConfiguration) throws -> FileWrapper {
        FileWrapper(regularFileWithContents: data)
    }

    static func cancelled(_ error: Error) -> Bool {
        error is CancellationError || (error as? CocoaError)?.code == .userCancelled ||
            (error as? URLError)?.code == .cancelled
    }
}

struct MoreView: View {
    @ObservedObject var store: AuroraMobileStore
    let onOpenURL: (String) -> Void
    let onPorts: () -> Void
    @State private var preparingLog = false
    @State private var export: AuroraMobileLog.Export?

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            HomeHeader(title: "更多")
            VStack(spacing: 0) {
                HomeRow(title: "设置", icon: .gear, next: true, large: true) { store.navigate(.settings) }
                HomeRow(title: store.checkingUpdate ? "正在检查更新" : "检查更新", icon: .refresh,
                        busy: store.checkingUpdate, large: true, action: store.checkUpdates)
                HomeRow(title: "导出日志", icon: .fileDown, busy: preparingLog, large: true) { preparingLog = true }
                HomeRow(title: "开源地址", icon: .github, large: true) { onOpenURL(repository) }
                HomeRow(title: "帮助", icon: .help, large: true) {
                    onOpenURL(repository + "#从极光窗口开始")
                }
                HomeRow(title: "反馈", icon: .feedback, next: true, large: true) { store.openSheet(.feedback) }
                    .dialogTrigger(store.activeSheet == .feedback)
                HomeRow(title: "关于", icon: .info, next: true, large: true) { store.navigate(.about) }
            }
            .padding(6).homeCard()

            HomeRow(title: "端口映射", icon: .panels,
                    value: MobileView.portForward.isAvailable ? "\(store.portForwards.count) 条活跃" : "暂不可用",
                    next: true, enabled: MobileView.portForward.isAvailable, action: onPorts)
                .padding(6).homeCard()
        }
        .task(id: preparingLog) {
            guard preparingLog else { return }
            defer { preparingLog = false }
            do {
                let snapshot = try await store.log.export()
                guard !Task.isCancelled else { return }
                export = snapshot
            } catch {
                if !Task.isCancelled { exportFailed(error, stage: "prepare") }
            }
        }
        .fileExporter(isPresented: Binding(get: { export != nil }, set: { if !$0 { export = nil } }),
                      document: export.map { AuroraLogDocument(data: $0.data) },
                      contentType: .plainText, defaultFilename: export?.filename) { result in
            switch result {
            case .success:
                store.log.record("log.export", .ok)
                store.showToast("日志已导出")
            case .failure(let error):
                exportFailed(error, stage: "save")
            }
        }
    }

    private func exportFailed(_ error: Error, stage: StaticString) {
        guard !AuroraLogDocument.cancelled(error) else { return }
        store.log.record("log.export", .failed("file_io"), .init("stage", stage), .init("code", (error as NSError).code))
        store.showToast("日志导出失败，请检查保存位置后重试。")
    }
}

enum HomePreference: String {
    case codec = "编码格式"
    case input = "默认输入方式"
}

private extension TouchInputMode {
    var homeTitle: String {
        switch self {
        case .directTouch: return "直接触控"
        case .gamingVkPlan: return "游戏键位"
        default: return rawValue
        }
    }
}

struct HomeSettings: View {
    @ObservedObject var store: AuroraMobileStore
    @Binding var preference: HomePreference?

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            SubpageHeader(title: "设置") { store.navigate(.more) }
            HomeHeading(title: "画面")
            VStack(spacing: 0) {
                videoRow(.codec, store.defaultCodec == .auto ? "自动" : store.defaultCodec.rawValue)
                settingSwitch("HDR", $store.defaultHDR)
                    .disabled(store.defaultCodec == .h264 || !AuroraAppleStreamEngine.detectHardwareCodecs().hevc)
            }
            .padding(.horizontal, 9).padding(.vertical, 5).homeCard()
            HomeHeading(title: "串流")
            VStack(spacing: 0) {
                HomeRow(title: HomePreference.input.rawValue, value: store.defaultInputMode.homeTitle,
                        next: true) { preference = .input }
                    .dialogTrigger(preference == .input)
            }
            .padding(.horizontal, 9).padding(.vertical, 5).homeCard()

            HomeHeading(title: "高级设置")
            settingSwitch("硬件解码低延迟优先", Binding(get: { store.lowLatencyDecode }, set: store.setLowLatencyDecode))
                .padding(.horizontal, 9).padding(.vertical, 5).homeCard()
        }
    }

    private func videoRow(_ option: HomePreference, _ value: String) -> some View {
        HomeRow(title: option.rawValue, value: value, next: true) { preference = option }
            .dialogTrigger(preference == option)
    }

    private func settingSwitch(_ title: String, _ binding: Binding<Bool>) -> some View {
        Toggle(title, isOn: binding)
            .font(.system(size: 14)).toggleStyle(.switch).tint(AuroraPalette.blue)
            .padding(.horizontal, 8).frame(minHeight: 44)
    }
}

struct PreferenceDialog: View {
    @ObservedObject var store: AuroraMobileStore
    let preference: HomePreference
    let dismiss: () -> Void

    var body: some View {
        CenteredDialog(title: preference.rawValue, dismiss: dismiss) {
            switch preference {
            case .codec:
                ForEach([VideoCodecOption.auto, .h264, .hevc], id: \.rawValue) { codec in
                    let enabled = codec != .hevc || AuroraAppleStreamEngine.detectHardwareCodecs().hevc
                    ChoiceModalRow(title: codec == .auto ? "自动" : codec.rawValue, selected: store.defaultCodec == codec) {
                        store.defaultCodec = codec
                        if codec == .h264 { store.defaultHDR = false }
                        dismiss()
                    }
                    .disabled(!enabled).opacity(enabled ? 1 : AuroraPalette.disabledControlOpacity)
                }
            case .input:
                ForEach(TouchInputMode.allCases, id: \.rawValue) { mode in
                    ChoiceModalRow(title: mode.homeTitle, selected: store.defaultInputMode == mode) {
                        store.defaultInputMode = mode
                        dismiss()
                    }
                }
            }
        }
    }
}

struct AboutView: View {
    @ObservedObject var store: AuroraMobileStore
    let onOpenURL: (String) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            SubpageHeader(title: "关于") { store.navigate(.more) }
            VStack(alignment: .leading, spacing: 12) {
                HStack(spacing: 12) {
                    if let logo = bundledImage("aurora_logo", extension: "png") {
                        logo.resizable().scaledToFit().frame(width: 46, height: 46).accessibilityHidden(true)
                    }
                    VStack(alignment: .leading, spacing: 2) {
                        Text("Aurora 远程桌面").font(.system(size: 17, weight: .bold))
                        Text("版本 \(AuroraUpdateChecker.currentAppVersion())")
                            .font(.system(size: 12)).foregroundStyle(AuroraPalette.muted)
                    }
                }
                Text("Aurora 是一款开源的跨平台远程桌面应用。")
                    .font(.system(size: 13)).lineSpacing(4).foregroundStyle(AuroraPalette.muted)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(15).homeCard().padding(.top, 14)
            HomeHeading(title: "项目信息")
            VStack(spacing: 0) {
                link("作者", "blowingwind05", "https://github.com/blowingwind05")
                link("开源仓库", "GitHub", repository)
                link("开源许可", "GPL-3.0-only", repository + "/blob/main/LICENSE")
            }
            .padding(6).homeCard()
            HomeHeading(title: "主要组件")
            VStack(spacing: 0) {
                link("Moonlight", "播放远程桌面并传送输入。", "https://github.com/moonlight-stream/moonlight-qt")
                link("Sunshine", "在被控端采集并发送桌面画面。", "https://github.com/SunshineStream/Sunshine")
                link("Tailscale", "发现同账号设备并建立跨网连接。", "https://github.com/tailscale/tailscale")
            }
            .padding(6).homeCard()
        }
    }

    private func link(_ title: String, _ detail: String, _ address: String) -> some View {
        Button { onOpenURL(address) } label: {
            HStack {
                VStack(alignment: .leading, spacing: 2) {
                    Text(title).font(.system(size: 14, weight: .semibold))
                    Text(detail).font(.system(size: 12)).foregroundStyle(AuroraPalette.muted)
                }
                Spacer()
                HomeIcon.external.image(15).rotationEffect(.degrees(-45)).foregroundStyle(AuroraPalette.muted)
            }
            .multilineTextAlignment(.leading)
            .padding(.horizontal, 8).padding(.vertical, 6)
            .frame(minHeight: 51).contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(.isLink)
    }
}
