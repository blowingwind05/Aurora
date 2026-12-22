// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QObject>
#include <QPoint>
#include <QVariantMap>
#include <QString>
#include <QUrl>
#include <QUuid>

#include <memory>

class QQmlEngine;
class QWindow;

namespace Aurora::Session {
class SessionSupervisor;
struct SessionView;
}

// The Qt engine outlives the window. Only embedded playback prepares a window here.
class StreamSessionWindow final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap companionState READ companionState NOTIFY companionStateChanged)
public:
    QVariantMap companionState() const { return companionState_; }
    void setCompanionState(const QVariantMap &state);
    StreamSessionWindow(QQmlEngine &engine, const QUrl &source);
    ~StreamSessionWindow() override;

    QString prepare(const QUuid &attempt, const QString &deviceName,
                    Aurora::Session::SessionSupervisor &session, Aurora::Session::SessionView &view);
    Q_INVOKABLE QPoint cursorPosition() const;
    void show();
    void showProgress(const QString &detail);
    void openUnlockDialog(const QUuid &attempt, const QString &deviceName, bool enableAfterSave);
    void closeUnlockDialog();
    void close(const QUuid &attempt);

signals:
    void companionStateChanged();
    void unlockDialogClosed();
    void activated();
    void cancelStartup();
    void clipboardSyncRequested(bool enabled);
    void autoUnlockRequested(bool enabled);
    void manageUnlockPasswordRequested(bool enableAfterSave);
    void saveUnlockPasswordRequested(bool enabled, const QString &password);
    void clearUnlockPasswordRequested();

private:
    void attachView(Aurora::Session::SessionView &view);
    QVariantMap companionState_;
    QQmlEngine &engine_;
    const QUrl source_;
    std::unique_ptr<QWindow> window_;
    QUuid attempt_;
    std::unique_ptr<QWindow> unlockDialog_;
};
