// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AuroraNativePalette.h"

#include "../AuroraStreamSessionProtocol.h"
#include "../streaming/aurora-connection-details.h"

#include <QDir>
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickView>
#include <QStringList>
#include <QTimer>

#include <cstdio>
#include <functional>
#include <utility>

inline bool auroraMacSessionChromeEnabled()
{
    return qEnvironmentVariableIntValue("AURORA_QT_SESSION") == 1 &&
           QGuiApplication::platformName() == QStringLiteral("cocoa");
}

inline QUrl auroraMacSessionQml(const QString& file)
{
    // Build-Mac-Streamer stages the shared QML, theme and icons together.
    const QDir bin(QCoreApplication::applicationDirPath());
    return QUrl::fromLocalFile(bin.absoluteFilePath(
        QStringLiteral("../Resources/ui/desktop/app/qml/stream/") + file));
}

class AuroraMacControlsView final : public QQuickView {
    Q_OBJECT

public:
    explicit AuroraMacControlsView(const QUrl& source);

    void focusInitial(bool keyboard)
    {
        const QVariant reason = int(keyboard ? Qt::TabFocusReason : Qt::MouseFocusReason);
        QMetaObject::invokeMethod(rootObject(), "focusInitial", Q_ARG(QVariant, reason));
    }

    void showPage(int page)
    {
        const QVariant name = pages().value(page);
        QMetaObject::invokeMethod(rootObject(), "showControlPage", Q_ARG(QVariant, name));
    }

    bool goBack()
    {
        QVariant handled;
        const QVariant reason = int(Qt::TabFocusReason);
        return QMetaObject::invokeMethod(rootObject(), "goBack", Q_RETURN_ARG(QVariant, handled),
                                         Q_ARG(QVariant, reason)) && handled.toBool();
    }

    std::function<void(int)> onOpenPage;
    std::function<void()> onToggleFullscreen;
    std::function<void()> onDisconnect;
    std::function<void()> onShowConnectionDetails;
    std::function<void()> onClose;
    std::function<void()> onResize;
    std::function<void(const QString&, const QString&)> onSetting;
    std::function<void(int)> onBitrate;
    std::function<void(int)> onAudioGain;
    std::function<void(const QString&, bool)> onSafety;
    std::function<void(const QString&)> onPrivacy;
    std::function<void()> onManageUnlockPassword;
    std::function<void()> onPrivacyAppearance;
    std::function<void()> onReleaseMouse;

private:
    QTimer detailsTimer_;
    std::function<void()> capturePasswordOpener_;
    std::function<void()> reopenPasswordOpener_;

    static const QStringList& pages()
    {
        static const QStringList names{QStringLiteral(""), QStringLiteral("quality"), QStringLiteral("audio"),
                                       QStringLiteral("input"), QStringLiteral("safety")};
        return names;
    }

private slots:
    void openPage(const QString& page)
    {
        const auto index = pages().indexOf(page);
        if (index >= 0 && onOpenPage) onOpenPage(int(index));
    }

    void toggleFullscreen() { if (onToggleFullscreen) onToggleFullscreen(); }
    void disconnectStream() { if (onDisconnect) onDisconnect(); }
    void updateDetailsTimer()
    {
        if (rootObject()->property("detailsReturnToControls").toBool()) {
            refreshDetails();
            detailsTimer_.start();
        } else {
            detailsTimer_.stop();
        }
    }

    void refreshDetails()
    {
        const auto sample = AuroraConnectionMonitor::instance().latest();
        QVariantMap metrics;
        if (sample.roundTripMs > 0) metrics.insert("latency", QString::number(sample.roundTripMs) + " ms");
        if (sample.width > 0 && sample.height > 0)
            metrics.insert("resolution", QStringLiteral("%1 × %2").arg(sample.width).arg(sample.height));
        if (sample.fpsHundredths > 0) metrics.insert("frameRate", QString::number(sample.fpsHundredths / 100.0, 'f', 1) + " fps");
        if (sample.videoKbps > 0) metrics.insert("bitrate", QString::number(sample.videoKbps / 1000.0, 'f', 1) + " Mbps");
        if (sample.lossHundredths >= 0) metrics.insert("networkLoss", QString::number(sample.lossHundredths / 100.0, 'f', 1) + '%');
        if (sample.decodeMicroseconds >= 0) metrics.insert("decodeTime", QString::number(sample.decodeMicroseconds / 1000.0, 'f', 1) + " ms");
        const QStringList codecs{"H.264", "HEVC (H.265)", "AV1"};
        if (sample.codec >= 1 && sample.codec <= codecs.size()) metrics.insert("codec", codecs.at(sample.codec - 1));
        rootObject()->setProperty("connectionMetrics", metrics);
        rootObject()->setProperty("networkPoor", sample.poor);
    }
    void closeControls() { if (onClose) onClose(); }
    void requestSetting(const QString& name, const QString& value) { if (onSetting) onSetting(name, value); }
    void requestBitrate(int kbps) { if (onBitrate) onBitrate(kbps); }
    void requestAudioGain(int gain) { if (onAudioGain) onAudioGain(gain); }
    void requestSafety(const QString& name, bool enabled) { if (onSafety) onSafety(name, enabled); }
    void requestPrivacy(const QString& mode) { if (onPrivacy) onPrivacy(mode); }
    void manageUnlockPassword(bool enableAfterSave)
    {
        capturePasswordOpener_();
        if (enableAfterSave) {
            if (onClose) onClose();
            std::puts(Aurora::StreamSession::EnableAfterPasswordSave);
            std::fflush(stdout);
        } else if (onManageUnlockPassword) {
            onManageUnlockPassword();
        }
    }
    void restorePasswordOpener()
    {
        if (auto reopen = std::exchange(reopenPasswordOpener_, {})) reopen();
    }
    void openPrivacyAppearance() { if (onPrivacyAppearance) onPrivacyAppearance(); }
    void releaseMouse() { if (onReleaseMouse) onReleaseMouse(); }
};

#ifdef __OBJC__
#import <AppKit/AppKit.h>
#include "AuroraMacTitleBarView.h"

inline AuroraMacControlsView::AuroraMacControlsView(const QUrl& source)
{
    // The password editor belongs to the desktop process. Remember the owning playback
    // window before AppKit detaches the popover so its original control can reopen it.
    capturePasswordOpener_ = [this] {
        NSView* view = reinterpret_cast<NSView*>(winId());
        const NSInteger number = view.window.parentWindow.windowNumber;
        reopenPasswordOpener_ = [number] {
            NSWindow* owner = [NSApp windowWithWindowNumber:number];
            if (!owner || !owner.visible) return;
            [NSApp activateIgnoringOtherApps:YES];
            for (NSWindow* child in owner.childWindows) {
                if (![child.contentView isKindOfClass:[NSButton class]]) continue;
                NSButton* button = (NSButton*)child.contentView;
                if (button.action == NSSelectorFromString(@"showControls:")) {
                    [button performClick:nil];
                    return;
                }
            }
            for (auto* window : QGuiApplication::allWindows()) {
                auto* title = qobject_cast<AuroraMacTitleBarView*>(window);
                if (title && title->onControls && reinterpret_cast<NSView*>(title->winId()).window == owner) {
                    title->onControls(true);
                    return;
                }
            }
        };
    };
    setFlags(Qt::SubWindow);
    setColor(Aurora::NativePalette::clear);
    setSource(source);
    if (auto* menu = rootObject()) {
        // Size the native panel before the first Qt scene graph frame.
        QMetaObject::invokeMethod(menu, "layoutNativeHome");
        connect(menu, SIGNAL(controlPageOpened(QString)), this, SLOT(openPage(QString)));
        connect(menu, SIGNAL(toggleFullscreenRequested()), this, SLOT(toggleFullscreen()));
        connect(menu, SIGNAL(detailsReturnToControlsChanged()), this, SLOT(updateDetailsTimer()));
        detailsTimer_.setInterval(1000);
        connect(&detailsTimer_, &QTimer::timeout, this, &AuroraMacControlsView::refreshDetails);
        connect(this, &QWindow::visibleChanged, this, [this, menu](bool visible) {
            if (!visible) menu->setProperty("detailsReturnToControls", false);
        });
        connect(menu, &QQuickItem::widthChanged, this, [this] { if (onResize) onResize(); }, Qt::QueuedConnection);
        connect(menu, SIGNAL(disconnectRequested()), this, SLOT(disconnectStream()));
        connect(menu, SIGNAL(closeRequested()), this, SLOT(closeControls()));
        connect(menu, SIGNAL(settingRequested(QString,QString)), this, SLOT(requestSetting(QString,QString)));
        connect(menu, SIGNAL(bitrateRequested(int)), this, SLOT(requestBitrate(int)));
        connect(menu, SIGNAL(audioGainRequested(int)), this, SLOT(requestAudioGain(int)));
        connect(menu, SIGNAL(safetyRequested(QString,bool)), this, SLOT(requestSafety(QString,bool)));
        connect(menu, SIGNAL(privacyRequested(QString)), this, SLOT(requestPrivacy(QString)));
        connect(menu, SIGNAL(manageUnlockPasswordRequested(bool)), this, SLOT(manageUnlockPassword(bool)));
        connect(menu, SIGNAL(restorePasswordOpener()), this, SLOT(restorePasswordOpener()));
        connect(menu, SIGNAL(privacyAppearanceRequested()), this, SLOT(openPrivacyAppearance()));
        connect(menu, SIGNAL(releaseMouseRequested()), this, SLOT(releaseMouse()));
        connect(menu, &QQuickItem::heightChanged, this, [this] {
            if (onResize) onResize();
        }, Qt::QueuedConnection);
    }
}
#endif
