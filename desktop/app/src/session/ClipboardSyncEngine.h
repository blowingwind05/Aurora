// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "aurora_clipboard.h"
#include <memory>
#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>

namespace Aurora { class ClipboardEndpoint; }
namespace Aurora::Session {

struct LocalClipboardAdapter
{
    std::function<QString(QString &text, bool &concealed)> readLocal;
    std::function<QString(const QString &text)> writeLocal;
    std::function<std::shared_ptr<ClipboardEndpoint>()> endpoint;
};

struct RemoteClipboardTransport
{
    // Complete each request once, on the engine's thread.
    using ReadDone = std::function<void(const QString &error, const QString &text)>;
    using WriteDone = std::function<void(const QString &error)>;
    std::function<void(ReadDone done)> readRemote;
    std::function<void(const QString &text, WriteDone done)> writeRemote;
};

LocalClipboardAdapter nativeLocalClipboardAdapter();

class ClipboardSyncEngine : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusMessageChanged)

public:
    ClipboardSyncEngine(LocalClipboardAdapter local, RemoteClipboardTransport remote, QObject *parent = nullptr);
    bool enabled() const { return aurora_clipboard_enabled(state_.get()); }
    bool available() const { return available_; }
    QString statusMessage() const { return message_; }

public slots:
    void setEnabled(bool enabled);
    void syncNow();
    void notifyLocalClipboardChanged();

signals:
    void enabledChanged();
    void availableChanged();
    void statusMessageChanged();

private:
    void dispatch(aurora_clipboard_event_t event, const QString &error = {},
                  const QString &text = {}, bool concealed = false);
    void setStatus(bool available, const QString &message);

    LocalClipboardAdapter local_;
    RemoteClipboardTransport remote_;
    QTimer poll_;
    QTimer retry_;
    std::unique_ptr<aurora_clipboard_t, decltype(&aurora_clipboard_destroy)> state_{
        aurora_clipboard_create(), aurora_clipboard_destroy};
    bool available_ = false;
    QString message_;
};

} // namespace Aurora::Session
