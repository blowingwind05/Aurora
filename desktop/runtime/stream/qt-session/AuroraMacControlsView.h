// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QDir>
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickView>
#include <QStringList>

#include <functional>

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
    explicit AuroraMacControlsView(const QUrl& source)
    {
        setFlags(Qt::SubWindow);
        setColor(Qt::transparent);
        setSource(source);
        if (auto* menu = rootObject()) {
            // Size the native panel before the first Qt scene graph frame.
            QMetaObject::invokeMethod(menu, "layoutNativeHome");
            connect(menu, SIGNAL(controlPageOpened(QString)), this, SLOT(openPage(QString)));
            connect(menu, SIGNAL(toggleFullscreenRequested()), this, SLOT(toggleFullscreen()));
            connect(menu, SIGNAL(connectionDetailsRequested()), this, SLOT(showConnectionDetails()));
            connect(menu, SIGNAL(disconnectRequested()), this, SLOT(disconnectStream()));
            connect(menu, SIGNAL(closeRequested()), this, SLOT(closeControls()));
            connect(menu, SIGNAL(settingRequested(QString,QString)), this, SLOT(requestSetting(QString,QString)));
            connect(menu, SIGNAL(bitrateRequested(int)), this, SLOT(requestBitrate(int)));
            connect(menu, SIGNAL(audioGainRequested(int)), this, SLOT(requestAudioGain(int)));
            connect(menu, SIGNAL(safetyRequested(QString,bool)), this, SLOT(requestSafety(QString,bool)));
            connect(menu, SIGNAL(privacyRequested(QString)), this, SLOT(requestPrivacy(QString)));
            connect(menu, SIGNAL(manageUnlockPasswordRequested()), this, SLOT(manageUnlockPassword()));
            connect(menu, SIGNAL(privacyAppearanceRequested()), this, SLOT(openPrivacyAppearance()));
            connect(menu, SIGNAL(releaseMouseRequested()), this, SLOT(releaseMouse()));
            connect(menu, &QQuickItem::heightChanged, this, [this] {
                if (onResize) onResize();
            }, Qt::QueuedConnection);
        }
    }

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
    void showConnectionDetails() { if (onShowConnectionDetails) onShowConnectionDetails(); }
    void closeControls() { if (onClose) onClose(); }
    void requestSetting(const QString& name, const QString& value) { if (onSetting) onSetting(name, value); }
    void requestBitrate(int kbps) { if (onBitrate) onBitrate(kbps); }
    void requestAudioGain(int gain) { if (onAudioGain) onAudioGain(gain); }
    void requestSafety(const QString& name, bool enabled) { if (onSafety) onSafety(name, enabled); }
    void requestPrivacy(const QString& mode) { if (onPrivacy) onPrivacy(mode); }
    void manageUnlockPassword() { if (onManageUnlockPassword) onManageUnlockPassword(); }
    void openPrivacyAppearance() { if (onPrivacyAppearance) onPrivacyAppearance(); }
    void releaseMouse() { if (onReleaseMouse) onReleaseMouse(); }
};
