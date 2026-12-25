// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "DirectNetwork.h"

#include <QNetworkProxy>
#include <QNetworkRequest>
#include <QTcpServer>
#include <QTcpSocket>

namespace Aurora::DirectNetwork {

// QNetworkAccessManager owns its descriptors. Keep Qt's HTTP, TLS, pin checks
// and cancellation, and scope only the remote TCP leg. The local end accepts
// one connection for a fixed peer. It never parses or terminates TLS.
class DirectHttp final : public QObject
{
public:
    bool prepare(QNetworkRequest &request)
    {
        auto url = request.url();
        const QHostAddress host(url.host());
        if (host.isNull() || url.port() <= 0) return false;
        if (!port_) {
            remote_.setProxy(QNetworkProxy::NoProxy);
            if (!prepareTcp(remote_, host)) return false;
            if (remote_.socketDescriptor() == -1) return true; // local forward or tailnet
            listener_.setProxy(QNetworkProxy::NoProxy);
            listener_.setMaxPendingConnections(1);
            if (!listener_.listen(QHostAddress::LocalHost, 0)) return false;
            port_ = listener_.serverPort();
            peer_ = url.authority();
            connect(&listener_, &QTcpServer::newConnection, this, [this, host, port = quint16(url.port())] {
                auto *local = listener_.nextPendingConnection();
                listener_.close();
                if (!local) return;
                local->setParent(this);
                local->setSocketOption(QAbstractSocket::LowDelayOption, 1);
                connect(local, &QTcpSocket::disconnected, this, [this] { remote_.abort(); });
                connect(&remote_, &QTcpSocket::errorOccurred, local, [local](auto error) {
                    if (error != QAbstractSocket::RemoteHostClosedError) local->abort();
                });
                connect(&remote_, &QTcpSocket::connected, local, [this, local] {
                    remote_.setSocketOption(QAbstractSocket::LowDelayOption, 1);
                    pipe(*local, remote_);
                    pipe(remote_, *local);
                });
                local->setReadBufferSize(Buffer);
                remote_.setReadBufferSize(Buffer);
                remote_.connectToHost(host, port);
            });
        }
        if (peer_ != url.authority()) return false;
        request.setPeerVerifyName(url.host());
        request.setRawHeader("Host", peer_.toLatin1());
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        url.setHost(QStringLiteral("127.0.0.1"));
        url.setPort(port_);
        request.setUrl(url);
        return true;
    }

    bool closed() const {
        return port_ && !listener_.isListening() && remote_.state() == QAbstractSocket::UnconnectedState;
    }

private:
    static constexpr qint64 Buffer = 256 * 1024;
    static void pipe(QTcpSocket &from, QTcpSocket &to)
    {
        auto drain = [&from, &to] {
            if (to.state() != QAbstractSocket::ConnectedState) return;
            const qint64 room = Buffer - to.bytesToWrite();
            if (room > 0 && from.bytesAvailable()) {
                const auto bytes = from.read(room);
                if (to.write(bytes) != bytes.size()) {
                    to.abort();
                    return;
                }
            }
            if (from.state() == QAbstractSocket::UnconnectedState && !from.bytesAvailable())
                to.disconnectFromHost();
        };
        connect(&from, &QTcpSocket::readyRead, &to, drain);
        connect(&from, &QTcpSocket::disconnected, &to, drain);
        connect(&to, &QTcpSocket::bytesWritten, &from, drain);
        drain();
    }

    QTcpServer listener_;
    QTcpSocket remote_;
    QString peer_;
    quint16 port_ = 0;
};

} // namespace Aurora::DirectNetwork
