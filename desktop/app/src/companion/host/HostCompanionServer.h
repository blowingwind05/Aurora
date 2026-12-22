// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "BundledHost.h"
#include <QDeadlineTimer>
#include <QHash>
#include <QHostAddress>
#include <QJsonObject>
#include <QSslConfiguration>
#include <QTcpServer>
#include <functional>
#include <memory>
#include <optional>

class QDir;
class QSslSocket;

namespace Aurora { class ClipboardEndpoint; }
namespace Aurora::Host {

constexpr int CompanionChunkLimit = 256 * 1024;
constexpr int ClipboardFrameLimit = 3 * 1024 * 1024;

struct CompanionPlatform {
    // Empty error indicates success. Providers perform the sensitive-format check
    // while holding the same clipboard snapshot used to fetch the text.
    std::function<QString(QString &)> readClipboard;
    std::function<QString(const QString &)> writeClipboard;
    std::function<QString(const QString &)> power;
    std::function<QString(bool &locked, bool &supported)> lockState;
    std::function<std::optional<bool>()> passwordFocus;
    std::function<std::shared_ptr<ClipboardEndpoint>()> clipboardEndpoint;
};

CompanionPlatform nativeCompanionPlatform();
QString readClipboardText(QString &text, const std::function<bool(const QString &)> &hasFormat,
                          const std::function<QString(QString &)> &readText);

// Owned by the connection's I/O thread. Only the queued GUI work touches the endpoint.
class ClipboardSession final {
public:
    ClipboardSession();
    ~ClipboardSession();
    ClipboardSession(const ClipboardSession &) = delete;
    ClipboardSession &operator=(const ClipboardSession &) = delete;
    bool submit(const CompanionPlatform &platform, QJsonObject params,
                std::function<void(QJsonObject)> complete, std::shared_ptr<QByteArray> body = {});
private:
    struct State;
    std::shared_ptr<State> state_;
};

struct CompanionTimeouts {
    int requestMs = 15000;
    int idleMs = 60000;
};

class HostCompanionServer final : public QTcpServer {
public:
    explicit HostCompanionServer(HostLayout layout, QString shareRoot = {},
                                 CompanionPlatform platform = nativeCompanionPlatform(), CompanionTimeouts timeouts = {});
    explicit HostCompanionServer(const QDir &serviceProfile);
    ~HostCompanionServer() override;
    bool start(QString &error, const QHostAddress &address = QHostAddress::Any, quint16 port = 43827,
               const QByteArray &expectedHostDigest = {});
    void clearGrants();
    void acceptGrant(const QByteArray &clientDigest, const QByteArray &scope, QDeadlineTimer expiry);

protected:
    void incomingConnection(qintptr descriptor) override;

private:
    bool paired(const QSslCertificate &peer, bool requireFreshGrant = true,
                QByteArray *connectionScope = nullptr) const;
    QJsonObject dispatch(const QString &method, const QJsonObject &params) const;
    QString certificateFile_, privateKeyFile_, stateFile_;
    QString shareRoot_;
    CompanionPlatform platform_;
    CompanionTimeouts timeouts_;
    QSslConfiguration identity_;
    QHash<QByteArray, QDeadlineTimer> grants_;
    QHash<QSslSocket *, QByteArray> sockets_; // Scope accepted during the handshake.
    class Subscription;
    QHash<QSslSocket *, Subscription *> subscriptions_;
};

} // namespace Aurora::Host
