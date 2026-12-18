// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopBridge.h"
#include "desktop/NativeDesktop.h"

#include <QAction>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonObject>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QTimer>

DesktopBridge::DesktopBridge(NativeDesktop &desktop) : desktop_(desktop)
{
    connect(&desktop_, &NativeDesktop::stateChanged, this, &DesktopBridge::stateChanged);
}

DesktopBridge::~DesktopBridge() = default;

QString DesktopBridge::packagedEntryPoint()
{
    const QDir app(QCoreApplication::applicationDirPath());
    const QString entry = QStringLiteral("ui/desktop/app/qml/Main.qml");
#ifdef Q_OS_MACOS
    return app.absoluteFilePath(QStringLiteral("../Resources/") + entry);
#else
    const auto adjacent = app.absoluteFilePath(entry);
    if (QFileInfo::exists(adjacent))
        return adjacent;
    return app.absoluteFilePath(QStringLiteral("../../") + entry);
#endif
}

void DesktopBridge::installApplicationMenu()
{
#ifdef Q_OS_MACOS
    QCoreApplication::instance()->installEventFilter(this);
    applicationMenu_ = std::make_unique<QMenuBar>();
    auto *application = applicationMenu_->addMenu(tr("Aurora"));
    auto *settings = application->addAction(tr("设置…"), this, [this] { desktop_.activate(QStringLiteral("settings")); });
    settings->setMenuRole(QAction::PreferencesRole);
    settings->setShortcut(QKeySequence::Preferences);
    auto *quit = application->addAction(tr("退出 Aurora"), &desktop_, &NativeDesktop::requestExit);
    quit->setMenuRole(QAction::QuitRole);
    quit->setShortcut(QKeySequence::Quit);
#endif
}

bool DesktopBridge::eventFilter(QObject *watched, QEvent *event)
{
#ifdef Q_OS_MACOS
    if (watched == QCoreApplication::instance() && event->type() == QEvent::Quit) {
        // Cocoa asks Qt to quit. Finish the managed shutdown before closing the app.
        event->ignore();
        QTimer::singleShot(0, &desktop_, &NativeDesktop::requestExit);
        return true;
    }
#endif
    return QObject::eventFilter(watched, event);
}

QUrl DesktopBridge::choosePrivacyAppearanceImage()
{
    const auto file = QFileDialog::getOpenFileName(nullptr, tr("选择隐私屏保图片"), {},
        tr("图片 (*.png *.jpg *.jpeg)"));
    return file.isEmpty() ? QUrl() : QUrl::fromLocalFile(file);
}

QVariantMap DesktopBridge::state() const
{
    return desktop_.state();
}

void DesktopBridge::send(const QString &action, const QString &deviceId, int deviceEpoch)
{
    desktop_.handleRequest({{"action", action}, {"deviceId", deviceId}, {"deviceEpoch", deviceEpoch}});
}

void DesktopBridge::setAdaptiveBitrateEnabled(bool enabled)
{
    desktop_.setAdaptiveBitrateEnabled(enabled);
}

void DesktopBridge::setFullScreenTopBarReveal(bool enabled)
{
    desktop_.setFullScreenTopBarReveal(enabled);
}

void DesktopBridge::setFullScreenFloatingBall(bool enabled)
{
    desktop_.setFullScreenFloatingBall(enabled);
}

void DesktopBridge::sendPreference(const QString &action, int requestId, const QVariant &value)
{
    desktop_.handleRequest({{"action", action}, {"preferenceRequestId", requestId},
                            {"preferenceValue", QJsonValue::fromVariant(value)}});
}

void DesktopBridge::sendTailscale(const QString &action, const QString &target, int revision)
{
    desktop_.handleRequest({{"action", action}, {"accountTarget", target}, {"accountRevision", revision}});
}

void DesktopBridge::sendHostSettings(const QString &action, const QVariantMap &data)
{
    desktop_.handleRequest({{"action", action}, {"settings", QJsonObject::fromVariantMap(data)}});
}

void DesktopBridge::saveAutoUnlock(const QString &deviceId, int epoch, bool enabled, const QString &password)
{
    desktop_.saveAutoUnlock(deviceId, epoch, enabled, password);
}

void DesktopBridge::clearUnlockPassword(const QString &deviceId, int epoch)
{
    desktop_.clearUnlockPassword(deviceId, epoch);
}
