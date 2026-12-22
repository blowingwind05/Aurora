// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QHash>
#include <memory>
#include <string>
#include <QJsonObject>
#include <QSslConfiguration>
#include <QTimer>
#include <functional>

class QSslSocket;

namespace Aurora {
class CompanionClient final : public QObject {
    Q_OBJECT
public:
    template<typename T> using Reply = std::function<void(T, QString error)>;
    struct LockState {
        bool locked = false;
        bool supported = false;
        bool focusSupported = false;
        bool passwordFocused = false;
        bool sessionStateKnown = false;
    };

    CompanionClient(QString host, quint16 port, QByteArray hostCertificateSha256,
                    QSslConfiguration controllerIdentity, QObject *parent = nullptr, int timeoutMs = 5000);
    ~CompanionClient() override;
    void start();
    void stop();
    bool isReady() const;
    void ping(Reply<QString> reply);
    void capabilities(Reply<QJsonObject> reply);
    void requestPower(const QString &action, std::function<bool()> stillCurrent, Reply<bool> reply);
    void lockState(Reply<LockState> reply);
    void subscribeClipboard(Reply<QJsonObject> reply);
    void transferClipboard(const QString &session, const QString &id, qint64 size,
                           std::function<QByteArray(qint64)> readBlock = {});
    void cancelTransfer();
    void syncClipboard(const QJsonObject &message, Reply<QJsonObject> reply);
    void readClipboard(Reply<QString> reply);
    void writeClipboard(const QString &text, Reply<bool> reply);

signals:
    void connected();
    void clipboardChanged(const QJsonObject &message);
    void clipboardBlock(const QString &id, qint64 offset, const QByteArray &data);
    void clipboardUploaded(const QString &id);
    void clipboardFailed(const QString &id);
    void connectionError(const QString &error);

private:
    void connectSocket();
    void dropSocket(const QString &error);
    void readReplies();
    struct Wire;
    struct Transfer;
    std::unique_ptr<Wire> wire_;
    Transfer *transfer_ = nullptr;
    QSslSocket *newSocket(std::function<void()> encrypted, std::function<void(QString)> failed);
    void failTransfer();
    void readTransfer();
    void writeTransfer();
    std::string authority() const;
    bool sendFrame(int opcode, const QByteArray &data);
    QTimer idle_;
    void request(const QString &method, const QJsonObject &params, Reply<QJsonObject> reply);
    QString host_;
    quint16 port_;
    QByteArray pin_;
    QSslConfiguration identity_;
    QSslSocket *socket_ = nullptr;
    QTimer reconnect_, handshake_;
    QHash<QString, Reply<QJsonObject>> pending_;
    quint64 nextId_ = 0;
    int timeoutMs_, backoffMs_ = 250;
    bool running_ = false, ready_ = false;
};
}
