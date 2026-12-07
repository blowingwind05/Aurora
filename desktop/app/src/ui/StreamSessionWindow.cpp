// SPDX-License-Identifier: GPL-3.0-only
#include "StreamSessionWindow.h"
#include "session/SessionSupervisor.h"

#ifdef Q_OS_WIN
#include "platform/WindowsWindowFrame.h"
#endif

#include <QCoreApplication>
#include <QGuiApplication>
#include <QDebug>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QTimer>
#include <QWindow>

StreamSessionWindow::StreamSessionWindow(QQmlEngine &engine, const QUrl &source)
    : engine_(engine), source_(source)
{
}

StreamSessionWindow::~StreamSessionWindow() = default;

QString StreamSessionWindow::prepare(const QUuid &attempt, const QString &deviceName,
                                     Aurora::Session::SessionSupervisor &session, Aurora::Session::SessionView &view)
{
    QQmlComponent component(&engine_, source_);
    if (!component.isReady()) {
        qWarning().noquote() << component.errorString();
        return QCoreApplication::translate("NativeDesktop", "无法加载串流窗口。");
    }

    QVariantMap properties{
        {QStringLiteral("session"), QVariant::fromValue(static_cast<QObject *>(&session))},
        {QStringLiteral("desktopControls"), QVariant::fromValue(static_cast<QObject *>(this))},
        {QStringLiteral("deviceName"), deviceName}
    };
#ifdef Q_OS_WIN
    const bool nativeFrame = QGuiApplication::platformName() == QStringLiteral("windows");
    properties.insert(QStringLiteral("nativeWindowsFrame"), nativeFrame);
#endif
    std::unique_ptr<QObject> object(component.createWithInitialProperties(properties));
    auto *window = qobject_cast<QWindow *>(object.get());
    if (!window)
        return QCoreApplication::translate("NativeDesktop", "无法创建串流窗口。");

#ifdef Q_OS_WIN
    if (nativeFrame && !installWindowsWindowFrame(*window)) {
        qWarning("Aurora could not install the native Windows stream frame.");
        window->setProperty("nativeWindowsFrame", false);
    }
#endif

    connect(window, &QWindow::activeChanged, this, [this, window] {
        if (window_.get() == window && window->isActive()) emit activated();
    });
    object.release();
    window_.reset(window);
    attempt_ = attempt;
    const int top = window->property("videoTop").toInt();
    view.owner = window;
    view.viewport = QRect(0, top, window->width(), qMax(0, window->height() - top));
    return {};
}

void StreamSessionWindow::setCompanionState(const QVariantMap &state)
{
    if (companionState_ != state) {
        companionState_ = state;
        emit companionStateChanged();
    }
}

#ifdef Q_OS_MACOS
void configureMacSessionDialog(QWindow &window);
void presentMacSessionDialog(QWindow &window);
#endif

void StreamSessionWindow::openUnlockDialog(const QUuid &attempt, const QString &deviceName)
{
    if (attempt.isNull() || (window_ && attempt != attempt_)) return;
    if (!unlockDialog_) {
        QQmlComponent component(&engine_, source_.resolved(QUrl(QStringLiteral("UnlockPasswordWindow.qml"))));
        std::unique_ptr<QObject> object(component.createWithInitialProperties({
            {"desktopControls", QVariant::fromValue(static_cast<QObject *>(this))}, {"deviceName", deviceName}
        }));
        auto *dialog = qobject_cast<QWindow *>(object.get());
        if (!dialog) {
            qWarning().noquote() << component.errorString();
            return;
        }
        object.release();
        unlockDialog_.reset(dialog);
        dialog->setTransientParent(window_.get());
        if (window_) {
            dialog->setModality(Qt::WindowModal);
            dialog->setPosition(window_->x() + (window_->width() - dialog->width()) / 2,
                                window_->y() + (window_->height() - dialog->height()) / 2);
        }
#ifdef Q_OS_MACOS
        configureMacSessionDialog(*dialog);
#endif
    }
    QMetaObject::invokeMethod(unlockDialog_.get(), "openEditor");
#ifdef Q_OS_MACOS
    presentMacSessionDialog(*unlockDialog_);
#endif
}

void StreamSessionWindow::closeUnlockDialog()
{
    if (auto *dialog = unlockDialog_.release()) {
        dialog->close();
        dialog->deleteLater();
    }
}

void StreamSessionWindow::show()
{
    if (window_)
        window_->show();
}

void StreamSessionWindow::close(const QUuid &attempt)
{
    if (!window_ || attempt_ != attempt)
        return;

    auto *window = window_.release();
    attempt_ = {};
    window->setProperty("finished", true);
    QTimer::singleShot(0, window, [window] {
        window->close();
        window->deleteLater();
    });
}
