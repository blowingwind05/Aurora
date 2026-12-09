// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import "../common" as Aurora

QtObject {
    id: notices
    property var session
    property bool active: false

    function settingNotice(message) {
        if (/^已保存[，,]下次连接生效[。]?$/.test(message)) return qsTr("下次连接生效")
        return /^(已自动解锁远端桌面|远端桌面已解锁|已保存(此设备的)?(解锁密码|剪贴板设置)?|(解锁密码|剪贴板设置)已保存)[。！!]?$/.test(message)
            ? "" : message || ""
    }

    component ControlNotice: Aurora.AuroraTransientNotice {
        active: notices.active
    }
    component CompanionNotice: ControlNotice {
        persistent: /^(被控端不支持|辅助服务不可用：)/.test(message)
    }

    readonly property Aurora.AuroraTransientNotice video: ControlNotice {
        message: {
            const result = notices.session ? notices.session.videoSettingsMessage || "" : ""
            // Older native toolbars also used this field for encoder telemetry and progress.
            return /^(正在应用|正在查询实时码率|实时编码器 |已应用[。…]?$|编码器已确认新码率。$|已重新确认当前码率。$)/.test(result) ? "" : result
        }
    }
    readonly property Aurora.AuroraTransientNotice bitrate: ControlNotice {
        message: notices.session ? notices.session.bitrateError || "" : ""
    }
    readonly property Aurora.AuroraTransientNotice floatingBall: ControlNotice {
        message: notices.session ? notices.session.floatingBallFeedback || "" : ""
    }
    readonly property Aurora.AuroraTransientNotice topBar: ControlNotice {
        message: notices.session ? notices.session.topBarRevealFeedback || "" : ""
    }
    readonly property Aurora.AuroraTransientNotice gain: ControlNotice {
        message: notices.session && notices.session.audioGain ? notices.session.audioGain.message || "" : ""
    }
    readonly property Aurora.AuroraTransientNotice safety: ControlNotice {
        message: notices.session && notices.session.sessionSafety ? notices.session.sessionSafety.message || "" : ""
    }
    readonly property Aurora.AuroraTransientNotice privacy: ControlNotice {
        message: notices.session ? notices.session.privacyScreenMessage || "" : ""
        persistent: /^(当前连接无法确认隐私保护状态|被控端未提供隐私保护|当前会话不支持隐私保护|被控端当前无法控制隐私保护|隐私保护状态暂未确认)/.test(message)
    }
    readonly property Aurora.AuroraTransientNotice clipboard: CompanionNotice {
        message: notices.session ? notices.settingNotice(notices.session.clipboardSyncMessage) : ""
    }
    readonly property Aurora.AuroraTransientNotice unlock: CompanionNotice {
        message: notices.session ? notices.settingNotice(notices.session.autoUnlockMessage) : ""
    }
}
