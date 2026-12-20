// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI

@MainActor
struct StreamDrawer: View {
    @ObservedObject var store: AuroraMobileStore
    let session: ActiveStreamSession
    let size: CGSize
    @Binding var usePreset: Bool
    let toggleKeyboard: () -> Void
    let compose: () -> Void
    let close: () -> Void

    private enum Page: String {
        case home = "控制中心", video = "画面", input = "输入", audio = "声音"
        case privacy = "隐私", safety = "安全", editor = "设置隐私屏保"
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
                        .id(session.device.id)
                } else {
                    ScrollView {
                        VStack(alignment: .leading, spacing: compact ? 9 : 14) {
                            switch page {
                            case .video: video
                            case .input: input
                            case .audio: audio
                            case .privacy: privacy
                            case .safety: safety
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
        case .editor: page = .privacy; focus = .editor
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

    private var home: some View {
        VStack(spacing: 0) {
            ScrollView {
                VStack(spacing: 2) {
                    entry(.video, .monitor, "\(resolutionName(session.pendingResolution ?? profile.resolutionMode)) · \(profile.fps) FPS")
                    entry(.input, .pointer, session.watchOnly ? "仅观看" : modeName(profile.inputMode))
                    entry(.audio, .volume, audioSummary)
                    entry(.privacy, .privacy, privacySummary)
                    entry(.safety, .shield, safetySummary)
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
                    .disabled(!session.canCreateDisplay || !session.canEditDisplays)
                }
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 5) {
                        ForEach(session.sessionDisplays.isEmpty ? [session.activeDisplay] : session.sessionDisplays) { screen in
                            HStack(spacing: 0) {
                                Button { store.selectDisplay(screen, from: session) } label: {
                                    Text(screen.name).padding(.horizontal, 13).frame(minHeight: 44)
                                }
                                .disabled(!screen.selectable || screen.id == session.selectedDisplayID)
                                .accessibilityAddTraits(screen.id == session.selectedDisplayID ? .isSelected : [])
                                if screen.isVirtual {
                                    Button { store.removeDisplay(screen, from: session) } label: {
                                        StreamIcon(.close, size: 16).frame(width: 44, height: 44)
                                    }
                                    .accessibilityLabel("关闭" + screen.name)
                                    .disabled(!session.canRemove(screen))
                                }
                            }
                            .buttonStyle(.plain)
                            .disabled(!session.canSwitchDisplay)
                            .background(screen.id == session.selectedDisplayID ? AuroraPalette.selected : AuroraPalette.paper,
                                        in: RoundedRectangle(cornerRadius: 8))
                        }
                    }
                }
                if session.switchingDisplay { hint("正在更新显示器…") }
            }
            VStack(alignment: .leading, spacing: 4) {
                label("分辨率")
                HStack(spacing: 5) {
                    ForEach([HostResolutionMode.followHost, .p720, .p1080, .p1440], id: \.rawValue) { mode in
                        chip(resolutionName(mode), selected: (session.pendingResolution ?? profile.resolutionMode) == mode) {
                            store.updateHostVideo(resolutionMode: mode, from: session)
                        }
                        .disabled(session.resizePlan(mode) == nil)
                    }
                }
            }
            VStack(alignment: .leading, spacing: 4) {
                label("帧率")
                HStack(spacing: 5) {
                    ForEach(StreamPreferences.frameRates, id: \.self) { fps in
                        chip("\(fps)", selected: (session.pendingFps ?? session.fps) == fps) {
                            store.updateHostVideo(fps: fps, from: session)
                        }
                        .disabled(session.cadenceCommand(fps) == nil)
                    }
                }
            }
            StreamSlider(title: "视频码率", value: session.pendingBitrateKbps ?? session.bitrateKbps, range: StreamPreferences.bitrateRange, step: 500,
                         format: { "\(streamMbps($0)) Mbps" }, commit: store.updateHostBitrateKbps)
            DisclosureGroup("更多分辨率") {
                HStack(spacing: 6) {
                    ForEach([HostResolutionMode.fitScreen, .p2160], id: \.rawValue) { mode in
                        chip(mode.rawValue, selected: (session.pendingResolution ?? profile.resolutionMode) == mode) {
                            store.updateHostVideo(resolutionMode: mode, from: session)
                        }
                        .disabled(session.resizePlan(mode) == nil)
                    }
                }
            }
            .font(.system(size: 13)).frame(minHeight: 44)
        }
    }

    private func modeName(_ mode: TouchInputMode) -> String {
        switch mode {
        case .touchpad: return "触控板"
        case .directTouch: return "直接触控"
        case .gamingVkPlan: return "游戏键位"
        case .virtualGamepad: return "虚拟手柄"
        }
    }

    private func modeIcon(_ mode: TouchInputMode) -> StreamIcon.Symbol {
        switch mode {
        case .touchpad: return .pointer
        case .directTouch: return .touch
        case .gamingVkPlan: return .grid
        case .virtualGamepad: return .gamepad
        }
    }

    private func selectMode(_ mode: TouchInputMode) {
        guard !session.watchOnly else { return }
        if mode == .gamingVkPlan || mode == .virtualGamepad {
            if session.extendedKeyboardVisible { store.toggleExtendedKeyboard() }
            close()
        }
        if profile.inputMode != mode { store.updateHostInputMode(mode) }
    }

    private var input: some View {
        Group {
            VStack(alignment: .leading, spacing: 5) {
                label("操控模式")
                LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 6), count: 2), spacing: 6) {
                    ForEach(TouchInputMode.allCases, id: \.rawValue) { mode in
                        chip(modeName(mode), icon: modeIcon(mode), selected: profile.inputMode == mode) {
                            selectMode(mode)
                        }
                    }
                }
                .disabled(session.watchOnly)
                if session.watchOnly { hint("当前为观看模式，远端输入不可用。") }
            }
            VStack(spacing: 0) {
                row("快捷扩展键盘", .keyboard, session.extendedKeyboardVisible ? "已展开" : "已收起",
                    action: toggleKeyboard).disabled(session.watchOnly)
                toggle("性能统计", .sliders, profile.showCornerStats, store.updateHostCornerStats)
                #if os(iOS)
                toggle("同步剪贴板", .clipboard, store.syncClipboard, store.updateClipboardSync)
                    .disabled(!store.canSyncClipboard)
                #endif
                if profile.inputMode == .gamingVkPlan {
                    presetSelector.disabled(session.watchOnly)
                }
                row("发送文字", .keyboard, action: compose)
                    .disabled(session.watchOnly)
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
        let phone = profile.playAudioOnPhone && profile.streamVolumePercent > 0
        guard session.safety.phase == .ready, let snapshot = session.safety.snapshot else {
            return phone ? "手机音量 · \(profile.streamVolumePercent)%" : "手机静音"
        }
        if !phone { return snapshot.muted ? "全部静音" : "手机静音" }
        return "\(snapshot.muted ? "远端静音" : "同步播放") · \(profile.streamVolumePercent)%"
    }

    private var safetySummary: String {
        if session.watchOnly { return "仅观看" }
        if store.autoUnlockEnabled(for: session.device) && store.hasUnlockPassword(for: session.device) {
            return "自动解锁已开启"
        }
        let state = session.safety
        guard state.phase == .ready, let snapshot = state.snapshot else {
            return state.phase == .unsupported ? "旧端不支持" : "状态未确认"
        }
        guard snapshot.lockAvailable else { return "结束锁屏不可用" }
        return snapshot.lockOnEnd ? "结束时锁屏" : "结束锁屏已关"
    }

    @ViewBuilder
    private func hostSwitch(_ setting: SessionSafetySetting, title: String, icon: StreamIcon.Symbol,
                            unsupported: String) -> some View {
        let state = session.safety
        if let snapshot = state.snapshot {
            toggle(title, icon, snapshot[setting]) {
                store.setSessionSafety(setting, enabled: $0)
            }
            .disabled(!state.canChange(setting))
            if !snapshot.supports(setting) { hint(unsupported) }
        } else {
            HStack {
                rowLabel(title, icon)
                Spacer()
                hint(state.phase == .checking ? "确认中" : "不可用")
            }
            .foregroundColor(AuroraPalette.muted)
        }
    }

    @ViewBuilder
    private func safetyNotice(_ phase: SessionSafetyState.Phase, gain: Bool = false) -> some View {
        switch phase {
        case .inactive:
            hint(session.watchOnly ? "观看模式下不能更改被控端设置。" : "需要已配对的远控会话。")
        case .checking, .changing:
            HStack(spacing: 6) {
                ProgressView().controlSize(.small)
                hint(gain ? "正在确认采集音量…" : "正在等待被控端确认…")
            }
        case .unsupported:
            hint(gain ? "被控端不支持采集音量。" : "被控端不支持即时安全设置。")
        case .unconfirmed:
            HStack {
                hint(gain ? "采集音量未确认。" : "状态未确认，请检查连接和被控端版本。")
                Spacer(minLength: 4)
                Button("重试") { store.refreshSessionSafety() }
                    .foregroundColor(AuroraPalette.strongBlue).frame(minWidth: 44, minHeight: 44)
            }
        case .ready: EmptyView()
        }
    }

    private var audio: some View {
        VStack(alignment: .leading, spacing: 0) {
            hostSwitch(.mute, title: "被控端静音", icon: .mute, unsupported: "当前音频路径不支持即时静音。")
            hostSwitch(.restore, title: "结束后恢复被控端声音", icon: .volume,
                       unsupported: "被控端不支持结束后保持静音。")
            safetyNotice(session.safety.phase)
            toggle("同步声音到手机", .volume, profile.playAudioOnPhone, store.updateHostPhoneAudio)
            StreamSlider(title: "串流音量", value: profile.streamVolumePercent, range: 0...100, step: 1,
                         format: { "\($0)%" }, live: true, commit: store.updateHostVolume)
                .disabled(!profile.playAudioOnPhone).opacity(profile.playAudioOnPhone ? 1 : AuroraPalette.disabledControlOpacity).padding(.top, 8)
            if session.safety.phase == .ready || session.safety.phase == .changing {
                if let gain = session.safety.gain {
                    StreamSlider(title: "被控端采集音量", value: gain, range: 0...100, step: 1,
                                 format: { "\($0)%" }, commit: store.setCaptureGain)
                        .disabled(!session.safety.canChangeGain).padding(.top, 8)
                    hint("调节编码前的声音，不改变被控端扬声器音量。")
                }
                safetyNotice(session.safety.gainPhase, gain: true)
            }
        }
    }

    private var privacySummary: String {
        if session.privacyRestoring { return "正在恢复显示器…" }
        if session.privacyBusy { return "正在确认…" }
        if !session.device.supportsPrivacy { return "不可用" }
        if !session.privacyConfirmed { return "未确认" }
        return session.privacyMode == .off ? "已关闭" : session.privacyMode.rawValue
    }

    private var privacy: some View {
        Group {
            VStack(alignment: .leading, spacing: 6) {
                label("隐私模式")
                HStack(spacing: 5) {
                    ForEach(PrivacyProtectionMode.allCases, id: \.rawValue) { mode in
                        chip(mode.rawValue, selected: session.privacyConfirmed && session.privacyMode == mode) {
                            store.selectPrivacy(mode)
                        }.disabled(mode == .displayOff && !session.privacyDisplayOff)
                    }
                }
                .disabled(!session.device.supportsPrivacy || session.privacyBusy || store.savingWallpaper ||
                          session.watchOnly || session.device.certSha256Hex == nil)
                if session.watchOnly || session.device.certSha256Hex == nil {
                    hint(session.watchOnly ? "观看模式下仅可预览屏保。" : "设备尚未配对，仅可预览屏保。")
                } else if !session.device.supportsPrivacy {
                    hint("当前连接不支持隐私保护。")
                } else if session.privacyRestoring {
                    hint("正在恢复显示器并启动隐私屏保…")
                } else if !session.privacyConfirmed {
                    hint("隐私保护状态暂未确认。")
                } else if session.privacyMode == .displayOff {
                    hint("已关闭物理显示器，当前由虚拟屏独占画面。")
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
            hostSwitch(.lock, title: "结束后锁定电脑", icon: .lock, unsupported: "当前桌面不支持结束后锁屏。")
            safetyNotice(session.safety.phase)
            row("锁定电脑", .lock) {
                close()
                store.requestPower(.lock)
            }
            .disabled(session.watchOnly)
        }
    }

    private func label(_ title: String) -> some View {
        Text(title).font(.system(size: 13, weight: .semibold)).accessibilityAddTraits(.isHeader)
    }

    private func hint(_ text: String) -> some View {
        Text(text).font(.system(size: 12)).foregroundColor(AuroraPalette.muted)
            .fixedSize(horizontal: false, vertical: true)
    }

    private func chip(_ title: String, icon: StreamIcon.Symbol? = nil, selected: Bool,
                      action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 6) {
                if let icon { StreamIcon(icon, size: 16) }
                Text(title).lineLimit(1).minimumScaleFactor(0.8)
            }
            .font(.system(size: 13, weight: selected ? .semibold : .regular))
            .foregroundColor(selected ? AuroraPalette.strongBlue : AuroraPalette.ink)
            .frame(maxWidth: .infinity, minHeight: 44)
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
