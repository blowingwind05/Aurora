// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI

@MainActor
struct StreamDrawer: View {
    @ObservedObject var store: AuroraMobileStore
    let session: ActiveStreamSession
    let size: CGSize
    @Binding var usePreset: Bool
    let toggleKeyboard: () -> Void
    let close: () -> Void

    private enum Page: String {
        case home = "控制中心", video = "画面", input = "输入", audio = "声音"
        case stats = "性能统计", safety = "安全", editor = "设置隐私屏保"
    }

    @State private var page = Page.home
    @State private var sliderFrames: [CGRect] = []
    @GestureState private var swipe: CGFloat = 0
    @AccessibilityFocusState private var focus: Page?
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    private var compact: Bool { size.height < 395 }
    private var profile: HostStreamProfile { store.profile(for: session.device) }
    private var width: CGFloat {
        page == .editor ? min(540, size.width * 0.92) : min(308, size.width * 0.74)
    }

    var body: some View {
        VStack(spacing: 0) {
            if page == .home {
                home
            } else {
                header
                if page == .editor {
                    StreamScreensaverEditor(store: store, session: session)
                        .id(session.displayEpoch)
                        .background(GeometryReader { editor in
                            AuroraPalette.clear.preference(key: StreamSliderBounds.self,
                                value: [editor.frame(in: .named("streamStage"))])
                        })
                } else {
                    ScrollView {
                        VStack(alignment: .leading, spacing: compact ? 9 : 14) {
                            switch page {
                            case .stats: statistics
                            case .video: video
                            case .input: input
                            case .audio: audio
                            case .safety:
                                safety
                                privacy
                            default: EmptyView()
                            }
                        }
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(.horizontal, 15).padding(.top, compact ? 8 : 10).padding(.bottom, 12)
                    }
                    .id(page)
                }
            }
        }
        .frame(width: width, height: size.height, alignment: .top)
        .foregroundColor(AuroraPalette.ink)
        .font(.system(size: 14, weight: .medium))
        .tint(AuroraPalette.blue)
        .buttonStyle(.plain)
        .environment(\.colorScheme, .light)
        .background(AuroraPalette.white.ignoresSafeArea())
        .overlay(alignment: .leading) { AuroraPalette.line.frame(width: 1) }
        .shadow(color: AuroraPalette.drawerShadow, radius: 12, x: -5)
        .onPreferenceChange(StreamSliderBounds.self) { sliderFrames = $0 }
        .simultaneousGesture(dismissGesture)
        .offset(x: swipe)
        .animation(reduceMotion ? nil : .easeOut(duration: 0.18), value: width)
        .accessibilityElement(children: .contain)
        .accessibilityAddTraits(.isModal)
        .accessibilityAction(.escape) { back() }
        .background {
            if page == .home {
                Button("收起控制中心", action: close)
                    .keyboardShortcut(.cancelAction).opacity(0).accessibilityHidden(true)
            }
        }
        .onAppear { focus = .video }
    }

    private var dismissGesture: some Gesture {
        DragGesture(minimumDistance: 10, coordinateSpace: .named("streamStage"))
            .updating($swipe) { value, progress, _ in
                guard !sliderFrames.contains(where: { $0.contains(value.startLocation) }),
                      value.translation.width > abs(value.translation.height) else { return }
                progress = value.translation.width
            }
            .onEnded { value in
                let dx = value.translation.width
                guard !sliderFrames.contains(where: { $0.contains(value.startLocation) }),
                      dx > abs(value.translation.height) else { return }
                if dx >= 76 || (dx >= 32 && value.predictedEndTranslation.width > 150) { close() }
            }
    }

    private func back() {
        switch page {
        case .home: close()
        case .editor: page = .safety; focus = .editor
        default: focus = page; page = .home
        }
    }

    private var header: some View {
        Text(page.rawValue)
            .font(.system(size: 16, weight: .semibold))
            .frame(maxWidth: .infinity, minHeight: 44)
            .accessibilityAddTraits(.isHeader)
            .overlay(alignment: .leading) {
                Button(action: back) {
                    StreamIcon(.back, size: 16).foregroundColor(AuroraPalette.muted)
                        .frame(width: 44, height: 44).contentShape(Rectangle())
                }
                .accessibilityLabel("返回上一级")
                .keyboardShortcut(.cancelAction)
                .padding(.leading, 4)
            }
            .overlay(alignment: .bottom) { AuroraPalette.line.frame(height: 1) }
    }

    private var latency: String { session.receiveStats?.rttMs.map { "\($0) ms" } ?? "—" }

    private var statistics: some View {
        let sample = session.receiveStats
        let warning = sample?.poor == true
        let tint = warning ? AuroraPalette.signalWarning : AuroraPalette.statusOnline
        return VStack(spacing: 0) {
            HStack {
                Text("网络延迟").foregroundStyle(AuroraPalette.muted)
                Spacer()
                if sample != nil {
                    HStack(spacing: 4) {
                        StreamIcon(.signal, size: 16)
                        Text(warning ? "网络较差" : "良好")
                    }.foregroundStyle(tint)
                }
            }.font(.system(size: 13)).padding(.top, size.height <= 370 ? 2 : 6)
            HStack(spacing: 16) {
                HStack(alignment: .firstTextBaseline, spacing: 5) {
                    Text(session.latencyLabel).font(.system(size: 44, weight: .semibold)).tracking(-1)
                    if sample?.rttMs != nil { Text("ms").font(.system(size: 16, weight: .medium)) }
                }.fixedSize()
                if let sample { LatencyTrend(history: sample.history) }
                else { Spacer() }
            }.frame(height: 50).padding(.top, 3).padding(.bottom, size.height <= 370 ? 6 : 9)
            AuroraPalette.line.frame(height: 1)
            HStack(spacing: 16) {
                Text("连接路径").font(.system(size: 12)).foregroundStyle(AuroraPalette.muted)
                    .frame(width: firstColumnWidth, alignment: .leading)
                Text(session.mediaPathLabel ?? "—").font(.system(size: 13, weight: .medium))
                    .frame(maxWidth: .infinity, minHeight: 22, alignment: .leading)
            }.padding(.vertical, size.height <= 370 ? 7 : 10)
            AuroraPalette.line.frame(height: 1)
            LazyVGrid(columns: [
                GridItem(.fixed(firstColumnWidth), spacing: 16, alignment: .topLeading),
                GridItem(.flexible(minimum: 0), alignment: .topLeading)
            ], spacing: size.height <= 370 ? 11 : 15) {
                metric("接收码率", sample.map { String(format: "%.2f Mbps", Double($0.receivedKbps) / 1000) } ?? "—")
                metric("网络丢帧", sample?.lossHundredths.map { String(format: "%.2f%%", Double($0) / 100) } ?? "—")
                metric("画面分辨率", "\(session.frameWidth) × \(session.frameHeight)")
                metric("接收帧率", sample == nil ? "—" : session.receiveFPSLabel + " FPS")
                metric("视频编码", "\(session.codecLabel) · \(session.chromaLabel)")
                metric("平均解码耗时", sample?.decodeUs.map { String(format: "%.1f ms", Double($0) / 1000) } ?? "—")
            }.padding(.top, size.height <= 370 ? 11 : 15)
        }
        .padding(.horizontal, 5).monospacedDigit().foregroundStyle(AuroraPalette.ink)
    }

    // The same 20 pt margins and 16 pt gutter apply to the route and the grid.
    private var firstColumnWidth: CGFloat { max(0, width - 40 - 16) * 1.15 / 2.15 }

    private func metric(_ label: String, _ value: String) -> some View {
        VStack(alignment: .leading, spacing: 3) {
            Text(label).font(.system(size: 12)).foregroundStyle(AuroraPalette.muted).frame(minHeight: 17)
            Text(value).font(.system(size: 16, weight: .medium)).frame(minHeight: 22)
        }.accessibilityElement(children: .combine)
    }

    private var home: some View {
        VStack(spacing: 0) {
            ScrollView {
                VStack(spacing: 2) {
                    entry(.video, .monitor, "\(resolutionName(session.choices.resolution ?? session.pendingResolution ?? profile.resolutionMode)) · \(session.choices.fps ?? session.pendingFps ?? session.fps) FPS")
                    entry(.input, .pointer, session.watchOnly ? "仅观看" : currentMode.shortLabel)
                    entry(.audio, .volume, audioSummary)
                    entry(.safety, .shield, safetySummary)
                    entry(.stats, .signal, latency)
                }
                .padding(8).padding(.top, 2)
            }
            HStack(spacing: 8) {
                footer(session.extendedKeyboardVisible ? "收起键盘" : "键盘", .keyboard, action: toggleKeyboard)
                    .disabled(session.watchOnly)
                footer("断开远控", .logout, destructive: true) { store.disconnectStream() }
            }
            .padding(.horizontal, 12).padding(.top, 8).padding(.bottom, 10)
        }
    }

    private func entry(_ target: Page, _ icon: StreamIcon.Symbol, _ value: String) -> some View {
        Button { page = target } label: {
            HStack(spacing: 10) {
                StreamIcon(icon, size: 19).foregroundColor(AuroraPalette.muted)
                Text(target.rawValue).font(.system(size: 15, weight: .semibold)).fixedSize()
                Spacer(minLength: 0)
                Text(value).font(.system(size: 12.5)).foregroundColor(AuroraPalette.muted).lineLimit(1)
                StreamIcon(.next, size: 14).foregroundColor(AuroraPalette.disabledText)
            }
            .padding(.horizontal, 10).frame(minHeight: compact ? 44 : 48).contentShape(Rectangle())
        }
        .accessibilityLabel(target.rawValue).accessibilityValue(value)
        .accessibilityFocused($focus, equals: target)
    }

    private func footer(_ title: String, _ icon: StreamIcon.Symbol, destructive: Bool = false,
                        action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 6) {
                StreamIcon(icon)
                Text(title).font(.system(size: 14, weight: .semibold))
            }
            .frame(maxWidth: .infinity, minHeight: 44)
            .foregroundColor(destructive ? AuroraPalette.destructiveText : AuroraPalette.ink)
            .background(destructive ? AuroraPalette.exitFill : AuroraPalette.frame,
                        in: RoundedRectangle(cornerRadius: 8))
        }
    }

    private func resolutionName(_ mode: HostResolutionMode) -> String {
        switch mode {
        case .followHost: return "跟随主机"
        case .p720: return "720p"
        case .p1080: return "1080p"
        default: return mode.rawValue
        }
    }

    private func displayRow(_ screen: RemoteDisplay) -> some View {
        let selected = screen.id == session.selectedDisplayID
        let closable = screen.isVirtual && session.privacyMode != .displayOff
        return HStack(spacing: 0) {
            Button { store.selectDisplay(screen, from: session) } label: {
                HStack(spacing: 9) {
                    StreamIcon(.monitor, size: 16)
                        .foregroundStyle(selected ? AuroraPalette.strongBlue : AuroraPalette.muted)
                    DisplayName(name: screen.name)
                }
                .padding(.leading, 12).padding(.trailing, closable ? 0 : 12)
                .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading)
                .font(.system(size: 13, weight: selected ? .semibold : .regular))
                .foregroundStyle(selected ? AuroraPalette.strongBlue : AuroraPalette.ink)
                .contentShape(Rectangle())
            }
            .disabled(!session.canSwitchDisplay || !screen.selectable || selected)
            .accessibilityLabel(screen.name)
            .accessibilityAddTraits(selected ? .isSelected : [])
            if closable {
                Button { store.removeDisplay(screen, from: session) } label: {
                    StreamIcon(.close, size: 16).foregroundStyle(AuroraPalette.muted)
                        .frame(width: 44, height: 44).contentShape(Rectangle())
                }
                .accessibilityLabel("关闭" + screen.name)
                .disabled(!session.canRemove(screen))
            }
        }
        .background(selected ? AuroraPalette.selected : AuroraPalette.paper, in: RoundedRectangle(cornerRadius: 8))
    }

    private var video: some View {
        Group {
            VStack(alignment: .leading, spacing: 4) {
                HStack {
                    label("远端显示器")
                    Spacer()
                    Button(action: { store.addDisplay(from: session) }) {
                        HStack(spacing: 4) {
                            StreamIcon(.plus, size: 14)
                            Text("新增虚拟屏")
                        }.frame(minHeight: 44)
                    }
                    .font(.system(size: 12, weight: .semibold))
                    .disabled(!session.canCreateDisplay || !session.canEditDisplays || session.privacyMode == .displayOff)
                }
                VStack(spacing: 6) {
                    ForEach(session.sessionDisplays.isEmpty ? [session.activeDisplay] : session.sessionDisplays) { screen in
                        displayRow(screen)
                    }
                }
                if session.switchingDisplay && session.pendingChroma == nil { hint("正在更新显示器…") }
            }
            VStack(alignment: .leading, spacing: 4) {
                label("分辨率")
                LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 6), count: 2), spacing: 6) {
                    ForEach(HostResolutionMode.drawerOptions, id: \.rawValue) { mode in
                        chip(resolutionName(mode), selected: (session.choices.resolution ?? session.pendingResolution ?? profile.resolutionMode) == mode) {
                            store.updateHostVideo(resolutionMode: mode, from: session)
                        }
                        .disabled(session.qualityPreview.resizePlan(mode) == nil)
                    }
                }
            }
            VStack(alignment: .leading, spacing: 4) {
                label("帧率")
                HStack(spacing: 5) {
                    ForEach(StreamPreferences.frameRates, id: \.self) { fps in
                        chip("\(fps)", selected: (session.choices.fps ?? session.pendingFps ?? session.fps) == fps) {
                            store.updateHostVideo(fps: fps, from: session)
                        }
                        .disabled(!session.offersFps(fps))
                    }
                }
            }
            VStack(alignment: .leading, spacing: 4) {
                label("色度采样")
                HStack(spacing: 5) {
                    ForEach(VideoChroma.allCases, id: \.rawValue) { value in
                        let selected = session.selectedChroma == value
                        let enabled = session.offersChroma(value, mode: profile.resolutionMode)
                        chip(value.title, selected: selected) {
                            store.updateHostVideo(yuv444Enabled: value == .c444, from: session)
                        }
                        .disabled(!enabled).opacity(enabled || selected ? 1 : AuroraPalette.disabledControlOpacity)
                    }
                }
                if session.choices.video != nil || session.pendingVideo != nil {
                    hint("正在调整视频格式…")
                } else if let pending = session.choices.chroma ?? session.pendingChroma {
                    hint("正在切换至 \(pending.title)…")
                }
            }
            StreamSlider(title: "视频码率", value: session.choices.bitrate ?? session.pendingBitrateKbps ?? session.bitrateKbps, range: StreamPreferences.bitrateRange, step: 500,
                         format: { "\(streamMbps($0)) Mbps" }, commit: store.updateHostBitrateKbps)
                .disabled(!session.qualityPreview.canAdjustBitrate)
            AuroraPalette.line.frame(height: 1)
            Toggle(isOn: Binding(get: { session.choices.adaptive ?? (!session.restoringBitrate && profile.adaptiveBitrate) }, set: { enabled in
                store.setAdaptiveBitrate(enabled, from: session)
            })) {
                Text("自适应码率").font(.system(size: 13, weight: .semibold))
            }
            .toggleStyle(.switch).frame(minHeight: 44)
            .disabled(!session.qualityPreview.canRunAdaptiveBitrate)
            if session.restoringBitrate { hint("正在恢复手动码率…") }
            Toggle("HDR", isOn: Binding(get: { session.selectedHDR }, set: { value in
                store.updateHostVideo(hdrEnabled: value, from: session)
            }))
            .font(.system(size: 13, weight: .semibold))
            .toggleStyle(.switch).frame(minHeight: 44)
            .disabled(!session.offersHDR(!session.selectedHDR, mode: profile.resolutionMode))
        }
    }

    private var currentMode: TouchInputMode { session.effectiveInputMode(profile.inputMode) }

    private func modeIcon(_ mode: TouchInputMode) -> StreamIcon.Symbol {
        switch mode {
        case .touchpad: return .pointer
        case .directTouch: return .touch
        case .nativeTouch: return .nativeTouch
        }
    }

    private func inputChoice(_ mode: TouchInputMode) -> some View {
        let selected = currentMode == mode
        return Button {
            if !selected { store.updateHostInputMode(mode) }
        } label: {
            VStack(spacing: 5) {
                StreamIcon(modeIcon(mode), size: 19)
                    .foregroundStyle(selected ? AuroraPalette.strongBlue : AuroraPalette.muted)
                Text(mode.shortLabel)
                    .font(.system(size: 13, weight: selected ? .semibold : .regular))
                    .foregroundStyle(selected ? AuroraPalette.strongBlue : AuroraPalette.ink)
                    .lineLimit(1).minimumScaleFactor(0.8).frame(height: 18)
            }
            .frame(minWidth: 0, maxWidth: .infinity)
            .frame(height: 60)
            .background(selected ? AuroraPalette.selected : AuroraPalette.paper, in: RoundedRectangle(cornerRadius: 8))
            .contentShape(Rectangle())
        }
        .accessibilityAddTraits(selected ? .isSelected : [])
    }

    private var input: some View {
        Group {
            VStack(alignment: .leading, spacing: 5) {
                label("操控模式")
                HStack(spacing: 6) {
                    ForEach(session.inputModes, id: \.self) { mode in inputChoice(mode) }
                }
                .disabled(session.watchOnly)
                if session.watchOnly { hint("当前为观看模式，远端输入不可用。") }
            }
            VStack(alignment: .leading, spacing: 5) {
                label("虚拟控件")
                HStack(spacing: 6) {
                    ForEach(VirtualControlMode.allCases, id: \.self) { control in
                        chip(control.rawValue, selected: control == session.virtualControls) {}
                    }
                }
                .disabled(true)
                .opacity(AuroraPalette.disabledControlOpacity)
                hint("暂不可用").frame(minHeight: 18)
            }
            VStack(spacing: 0) {
                #if os(iOS)
                toggle("同步剪贴板", .clipboard, store.syncClipboard, store.updateClipboardSync)
                    .disabled(!store.canSyncClipboard)
                if store.syncClipboard {
                    hint("前台控制时同步新复制的文字和图片。旧版仅同步文字，不同步文件。")
                }
                #endif
                if session.virtualControls == .keys {
                    presetSelector.disabled(session.watchOnly)
                }
            }
        }
    }

    private var presetSelector: some View {
        Menu {
            Button("常用键位") { usePreset = false; close() }
            ForEach(store.vkPresets) { preset in
                Button(preset.name) {
                    usePreset = true
                    store.selectVkPreset(preset)
                    close()
                }
            }
        } label: {
            HStack {
                rowLabel("游戏布局", .grid)
                Spacer()
                let preset = store.vkPresets.first { $0.id == profile.activeVkPresetId }
                Text(usePreset ? preset?.name ?? "常用键位" : "常用键位")
                    .font(.system(size: 12)).foregroundColor(AuroraPalette.muted)
            }
        }
    }

    private var audioSummary: String {
        guard session.safety.snapshot != nil else {
            return profile.playAudioOnPhone ? "手机播放" : "手机静音"
        }
        if !profile.playAudioOnPhone { return session.safety.selection(.mute) ? "全部静音" : "仅远端播放" }
        return session.safety.selection(.mute) ? "远端静音" : "同步播放"
    }

    private var safetySummary: String {
        if session.watchOnly { return "仅观看" }
        if session.privacyRestoring && session.desiredPrivacy == nil { return "正在恢复显示器…" }
        if let mode = session.selectedPrivacy, mode != .off { return mode.rawValue }
        if store.autoUnlockEnabled(for: session.device) && store.hasUnlockPassword(for: session.device) {
            return "自动解锁已开启"
        }
        let state = session.safety
        guard state.snapshot?.lockAvailable == true else { return "" }
        return state.selection(.lock) ? "结束时锁屏" : ""
    }

    private func hostSwitch(_ setting: SessionSafetySetting, title: String, icon: StreamIcon.Symbol) -> some View {
        let state = session.safety
        return toggle(title, icon, state.selection(setting)) {
            store.setSessionSafety(setting, enabled: $0)
        }
        .disabled(session.watchOnly || !state.canChange(setting))
    }

    private var audio: some View {
        VStack(alignment: .leading, spacing: 0) {
            hostSwitch(.mute, title: "被控端静音", icon: .mute)
            hostSwitch(.restore, title: "结束后恢复电脑声音", icon: .volume)
            toggle("同步声音到手机", .volume, profile.playAudioOnPhone, store.updateHostPhoneAudio)
            if session.safety.phase == .ready || session.safety.phase == .changing {
                if let gain = session.safety.desiredGain ?? session.safety.gain {
                    StreamSlider(title: "采集音量", value: gain, range: 0...100, step: 1,
                                 format: { "\($0)%" }, commit: store.setCaptureGain)
                        .disabled(session.watchOnly || !session.safety.canChangeGain).padding(.top, 8)
                }
            }
        }
    }

    private var privacy: some View {
        Group {
            VStack(alignment: .leading, spacing: 6) {
                label("隐私保护")
                HStack(spacing: 5) {
                    ForEach(PrivacyProtectionMode.allCases, id: \.rawValue) { mode in
                        chip(mode.rawValue, selected: session.selectedPrivacy == mode) {
                            store.selectPrivacy(mode)
                        }.disabled(mode == .displayOff && !session.privacyDisplayOff)
                    }
                }
                .disabled(!session.device.supportsPrivacy || store.savingWallpaper ||
                          session.watchOnly || session.device.certSha256Hex == nil)
                if session.watchOnly || session.device.certSha256Hex == nil {
                    hint(session.watchOnly ? "观看模式下仅可预览屏保。" : "设备尚未配对，仅可预览屏保。")
                } else if !session.device.supportsPrivacy {
                    hint("当前连接不支持隐私保护。")
                } else if session.desiredPrivacy == nil && session.privacyRestoring {
                    hint("正在恢复显示器并启动隐私屏保…")
                }
            }
            row("设置隐私屏保", .image, store.savedWallpaper.title) { page = .editor }
                .accessibilityFocused($focus, equals: .editor)
        }
    }

    private var safety: some View {
        VStack(alignment: .leading, spacing: 0) {
            let saved = store.hasUnlockPassword(for: session.device)
            let editable = !session.watchOnly && store.unlockSecretKey(for: session.device) != nil
            toggle("锁屏时自动解锁", .shield, saved && store.autoUnlockEnabled(for: session.device)) { enabled in
                if enabled && !saved {
                    store.openUnlockPasswordSheet(enableOnSave: true)
                } else {
                    store.setAutoUnlockEnabled(enabled, for: session.device)
                }
            }
            .disabled(!editable)
            row(saved ? "更新解锁密码" : "设置解锁密码", .key) { store.openUnlockPasswordSheet() }
                .disabled(!editable)
            if saved && !session.watchOnly {
                row("立即解锁远端桌面", .lock) { store.unlockStreamNow() }
                    .disabled(!store.canUnlockStream || store.unlockBusy)
            }
            if store.unlockBusy {
                hint("正在解锁…")
            } else if let status = store.unlockStatus {
                hint(status)
            }
            hostSwitch(.lock, title: "结束后锁定电脑", icon: .lock)
        }
    }

    private func label(_ title: String) -> some View {
        Text(title).font(.system(size: 13, weight: .semibold)).accessibilityAddTraits(.isHeader)
    }

    private func hint(_ text: String) -> some View {
        Text(text).font(.system(size: 12)).foregroundColor(AuroraPalette.muted)
            .fixedSize(horizontal: false, vertical: true)
    }

    private func chip(_ title: String, selected: Bool,
                      action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title).lineLimit(1).minimumScaleFactor(0.8)
                .font(.system(size: 13, weight: selected ? .semibold : .regular))
                .foregroundColor(selected ? AuroraPalette.strongBlue : AuroraPalette.ink)
                .frame(minWidth: 0, maxWidth: .infinity, minHeight: 44)
                .background(selected ? AuroraPalette.selected : AuroraPalette.paper, in: RoundedRectangle(cornerRadius: 8))
        }
        .accessibilityAddTraits(selected ? .isSelected : [])
    }

    private func rowLabel(_ title: String, _ icon: StreamIcon.Symbol) -> some View {
        HStack(spacing: 9) {
            StreamIcon(icon).foregroundColor(AuroraPalette.muted)
            Text(title)
        }
        .frame(minHeight: 48)
    }

    private func row(_ title: String, _ icon: StreamIcon.Symbol, _ value: String = "",
                     action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 9) {
                rowLabel(title, icon)
                Spacer(minLength: 0)
                if !value.isEmpty { Text(value).font(.system(size: 12)).foregroundColor(AuroraPalette.muted) }
                StreamIcon(.next, size: 15).foregroundColor(AuroraPalette.muted)
            }
            .contentShape(Rectangle())
        }
    }

    private func toggle(_ title: String, _ icon: StreamIcon.Symbol, _ value: Bool,
                        _ update: @escaping (Bool) -> Void) -> some View {
        Toggle(isOn: Binding(get: { value }, set: update)) { rowLabel(title, icon) }
            .toggleStyle(.switch)
    }
}

// The first candidate uses the label's intrinsic width. Only the fallback
// clips it, leaving the monitor and the independent close button unmasked.
private struct DisplayName: View {
    let name: String

    var body: some View {
        ViewThatFits(in: .horizontal) {
            Text(name).lineLimit(1).fixedSize(horizontal: true, vertical: false)
            GeometryReader { box in
                Text(name).lineLimit(1).fixedSize(horizontal: true, vertical: false)
                    .frame(width: box.size.width, height: box.size.height, alignment: .leading)
                    .clipped()
                    .mask {
                        HStack(spacing: 0) {
                            AuroraPalette.white
                            LinearGradient(colors: [AuroraPalette.white, AuroraPalette.clear],
                                           startPoint: .leading, endPoint: .trailing)
                                .frame(width: min(28, box.size.width))
                        }
                    }
            }
        }
        .frame(minWidth: 0, maxWidth: .infinity, minHeight: 22, alignment: .leading)
    }
}

private struct StreamSliderBounds: PreferenceKey {
    static let defaultValue: [CGRect] = []
    static func reduce(value: inout [CGRect], nextValue: () -> [CGRect]) { value += nextValue() }
}

private struct StreamSlider: View {
    let title: String
    let value: Int
    let range: ClosedRange<Int>
    let step: Int
    let format: (Int) -> String
    var live = false
    let commit: (Int) -> Void
    @GestureState private var draft: Int? = nil
    @Environment(\.isEnabled) private var enabled

    private var current: Int { clamp(draft ?? value) }
    private func clamp(_ v: Int) -> Int { max(range.lowerBound, min(range.upperBound, v)) }

    private func sliderValue(x: CGFloat, width: CGFloat) -> Int {
        let position = (x - 10) / max(1, width - 20)
        let steps = (range.upperBound - range.lowerBound) / step
        return clamp(range.lowerBound + Int((position * CGFloat(steps)).rounded()) * step)
    }

    var body: some View {
        VStack(spacing: 0) {
            HStack {
                Text(title)
                Spacer()
                Text(format(current)).monospacedDigit().foregroundColor(AuroraPalette.muted)
            }
            .font(.system(size: 13, weight: .semibold))
            GeometryReader { proxy in
                let fraction = CGFloat(current - range.lowerBound) / CGFloat(range.upperBound - range.lowerBound)
                let offset = fraction * max(0, proxy.size.width - 20)
                let tint = enabled ? AuroraPalette.blue : AuroraPalette.muted
                ZStack(alignment: .leading) {
                    Capsule().fill(AuroraPalette.selected).frame(height: 5)
                    Capsule().fill(tint).frame(width: offset + 10, height: 5)
                    Circle().fill(tint).frame(width: 19, height: 19).overlay(Circle().stroke(AuroraPalette.white))
                        .shadow(color: AuroraPalette.controlShadow, radius: 2, y: 1).offset(x: offset)
                }
                .frame(height: 44).contentShape(Rectangle())
                .preference(key: StreamSliderBounds.self, value: [proxy.frame(in: .named("streamStage"))])
                .gesture(DragGesture(minimumDistance: 0)
                    .updating($draft) { gesture, state, _ in
                        state = sliderValue(x: gesture.location.x, width: proxy.size.width)
                    }
                    .onChanged { gesture in
                        if live { commit(sliderValue(x: gesture.location.x, width: proxy.size.width)) }
                    }
                    .onEnded { gesture in
                        commit(sliderValue(x: gesture.location.x, width: proxy.size.width))
                    })
            }
            .frame(height: 44)
        }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(title)
        .accessibilityValue(format(current))
        .accessibilityAdjustableAction { direction in
            guard enabled else { return }
            commit(clamp(value + (direction == .increment ? step : -step)))
        }
    }
}

private struct LatencyTrend: View {
    let history: [Int32]

    var body: some View {
        Canvas { context, size in
            guard size.width > 16, history.count > 1 else { return }
            let ceiling = CGFloat(max(30, history.max() ?? 0))
            let dx = (size.width - 8) / CGFloat(history.count - 1)
            func point(_ index: Int) -> CGPoint {
                CGPoint(x: CGFloat(index) * dx, y: size.height * (0.76 - 0.60 * CGFloat(history[index]) / ceiling))
            }
            var start = 0
            while start < history.count {
                if history[start] < 0 { start += 1; continue }
                var end = start
                while end + 1 < history.count && history[end + 1] >= 0 { end += 1 }
                let last = point(end)
                if end > start {
                    var line = Path()
                    line.move(to: point(start))
                    for index in (start + 1)...end { line.addLine(to: point(index)) }
                    context.stroke(line, with: .linearGradient(
                        Gradient(colors: [AuroraPalette.latencyHalo, AuroraPalette.blue]),
                        startPoint: .zero, endPoint: CGPoint(x: size.width * 0.42, y: 0)),
                        style: StrokeStyle(lineWidth: 1.6, lineCap: .round, lineJoin: .round))
                    line.addLine(to: CGPoint(x: last.x, y: size.height))
                    line.addLine(to: CGPoint(x: point(start).x, y: size.height))
                    line.closeSubpath()
                    context.fill(line, with: .linearGradient(
                        Gradient(colors: [AuroraPalette.latencyFill, AuroraPalette.clear]),
                        startPoint: .zero, endPoint: CGPoint(x: 0, y: size.height)))
                }
                if end == history.count - 1 {
                    context.fill(Path(ellipseIn: CGRect(x: last.x-7, y: last.y-7, width: 14, height: 14)),
                                 with: .color(AuroraPalette.latencyHalo))
                    context.fill(Path(ellipseIn: CGRect(x: last.x-3, y: last.y-3, width: 6, height: 6)),
                                 with: .color(AuroraPalette.blue))
                } else if start == end {
                    context.fill(Path(ellipseIn: CGRect(x: last.x-1.5, y: last.y-1.5, width: 3, height: 3)),
                                 with: .color(AuroraPalette.blue))
                }
                start = end + 1
            }
        }.accessibilityLabel("最近 30 秒网络延迟")
    }
}
