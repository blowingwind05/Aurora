// SPDX-License-Identifier: GPL-3.0-only
#include "StreamSessionWindow.h"
#include "session/SessionSupervisor.h"

#ifdef Q_OS_WIN
#include "platform/WindowsWindowFrame.h"
#include "../../../runtime/stream/qt-session/AuroraPrivacyEditor.h"
#include <QFileDialog>
#endif

#include <QCoreApplication>
#include <QCursor>
#include <QGuiApplication>
#include <QDebug>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QTimer>
#include <QWindow>
#include <QScreen>
#include "../../../runtime/stream/AuroraStreamWindow.h"

StreamSessionWindow::StreamSessionWindow(QQmlEngine &engine, const QUrl &source)
    : engine_(engine), source_(source)
{
}

StreamSessionWindow::~StreamSessionWindow() = default;

QString StreamSessionWindow::prepare(const QUuid &attempt, const QString &deviceName,
                                     Aurora::Session::SessionSupervisor &session, Aurora::Session::SessionView &view)
{
    if (window_ && attempt_.isNull() && !attempt.isNull()) {
        attempt_ = attempt;
        window_->setProperty("startingUp", false);
        attachView(view);
        return {};
    }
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
    auto *art = new AuroraPrivacyEditor(window);
    art->host = [&session] { return session.activeRoute().hostId; };
    art->send = [&session](const QUrl &source) {
        return session.requestPrivacyAppearance(QStringLiteral("save"), source);
    };
    art->pick = [guard = QPointer<AuroraPrivacyEditor>(art)](int request) {
        const auto files = QFileDialog::getOpenFileNames(nullptr, tr("选择隐私屏保图片"), {},
            tr("图片 (*.png *.jpg *.jpeg *.webp)"));
        if (guard) guard->importFiles(request, files);
    };
    connect(&session, &Aurora::Session::SessionSupervisor::privacyAppearanceChanged, art,
            [art, &session] { art->result(session.privacyAppearance()); });
    window->setProperty("appearanceController", QVariant::fromValue(static_cast<QObject *>(art)));
    if (nativeFrame && !installWindowsWindowFrame(*window, Aurora::WindowsPalette::streamSurface, true)) {
        qWarning("Aurora could not install the native Windows stream frame.");
        window->setProperty("nativeWindowsFrame", false);
    }
#endif

    connect(window, &QWindow::activeChanged, this, [this, window] {
        if (window_.get() == window && window->isActive()) emit activated();
    });
    connect(&session, &Aurora::Session::SessionSupervisor::initialVideoSize, window,
            [window, initial = window->size(), fitted = false](const QSize &video) mutable {
        if (fitted) return;
        fitted = true;
        if (window->visibility() != QWindow::Windowed || window->size() != initial || !window->screen()) return;
        const QSize viewport = window->property("videoViewport").toRect().size();
        const auto bounds = window->screen()->availableGeometry().marginsRemoved(window->frameMargins());
        window->setGeometry(Aurora::Stream::initialVideoFrame(window->geometry(), viewport, video,
                                                            bounds, window->minimumSize()));
    });
    object.release();
    window_.reset(window);
    attempt_ = attempt;
    window->setProperty("startingUp", attempt.isNull());
    attachView(view);
    return {};
}

void StreamSessionWindow::showProgress(const QString &detail)
{
    if (window_)
        window_->setProperty("startupDetail", detail);
}

void StreamSessionWindow::attachView(Aurora::Session::SessionView &view)
{
    auto *window = window_.get();
    const QRect viewport = window->property("videoViewport").toRect();
    const int top = window->property("videoTop").toInt();
    view.owner = window;
    view.viewport = viewport.isValid() ? viewport : QRect(0, top, window->width(), qMax(0, window->height() - top));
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

void StreamSessionWindow::openUnlockDialog(const QUuid &attempt, const QString &deviceName, bool enableAfterSave)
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
        if (!window_) {
            connect(dialog, &QWindow::visibleChanged, this, [this, dialog](bool visible) {
                if (!visible && unlockDialog_.get() == dialog) emit unlockDialogClosed();
            });
        }
        dialog->setTransientParent(window_.get());
#ifdef Q_OS_MACOS
        dialog->setFlags(Qt::Tool | Qt::FramelessWindowHint);
        configureMacSessionDialog(*dialog);
#else
        if (window_) {
            dialog->setModality(Qt::WindowModal);
            dialog->setPosition(window_->x() + (window_->width() - dialog->width()) / 2,
                                window_->y() + (window_->height() - dialog->height()) / 2);
        }
#endif
    }
    unlockDialog_->setProperty("enableAfterSave", enableAfterSave);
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

QPoint StreamSessionWindow::cursorPosition() const
{
    return window_ ? window_->mapFromGlobal(QCursor::pos()) : QPoint{};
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
