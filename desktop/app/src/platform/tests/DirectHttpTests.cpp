// SPDX-License-Identifier: GPL-3.0-only
#include "../DirectHttp.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSslKey>
#include <QSslSocket>
#include <QTimer>

// Exercise the bound path entirely on loopback, including both TLS identities.
bool Aurora::DirectNetwork::prepareTcp(QTcpSocket &socket, const QHostAddress &peer)
{
    return peer == QHostAddress::LocalHost && socket.bind(QHostAddress::LocalHost, 0);
}

static QByteArray pem(const QString &name)
{
    QFile f(QDir(QCoreApplication::arguments().at(1)).filePath(name));
    if (!f.open(QIODevice::ReadOnly)) qFatal("TLS fixture missing");
    return f.readAll();
}

static const QByteArray body(1024 * 1024 + 32, 'x');

class Host final : public QTcpServer {
    void incomingConnection(qintptr fd) override
    {
        auto *tls = new QSslSocket(this);
        if (!tls->setSocketDescriptor(fd)) qFatal("Cannot accept test connection");
        tls->setLocalCertificate(QSslCertificate(pem("pinned-cert.pem")));
        tls->setPrivateKey(QSslKey(pem("pinned-key.pem"), QSsl::Rsa));
        tls->setPeerVerifyMode(QSslSocket::QueryPeer);
        connect(tls, &QSslSocket::readyRead, this, [this, tls, input = QByteArray()]() mutable {
            input += tls->readAll();
            int end = input.indexOf("\r\n\r\n");
            if (end < 0 || input.size() < end + 4 + body.size()) return;
            if (tls->peerCertificate() != QSslCertificate(pem("other-cert.pem")) ||
                !input.startsWith("POST /probe?q=1 HTTP/1.1\r\n") ||
                !input.left(end).toLower().contains("host: 127.0.0.1:" + QByteArray::number(serverPort())) ||
                input.mid(end + 4) != body) qFatal("Unexpected origin, payload or client identity");
            tls->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " +
                       QByteArray::number(body.size()) + "\r\n\r\n" + body);
            tls->disconnectFromHost();
        });
        tls->startServerEncryption();
    }
};

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    Host host;
    host.setProxy(QNetworkProxy::NoProxy);
    if (!host.listen(QHostAddress::LocalHost, 0)) return 1;
    QNetworkRequest request(QUrl(QStringLiteral("https://127.0.0.1:%1/probe?q=1").arg(host.serverPort())));
    auto ssl = request.sslConfiguration();
    ssl.setLocalCertificate(QSslCertificate(pem("other-cert.pem")));
    ssl.setPrivateKey(QSslKey(pem("other-key.pem"), QSsl::Rsa));
    request.setSslConfiguration(ssl);

    Aurora::DirectNetwork::DirectHttp route;
    if (!route.prepare(request) || request.url().port() == host.serverPort()) return 2;
    QNetworkRequest other(QUrl(QStringLiteral("https://127.0.0.1:1/unrelated")));
    if (route.prepare(other)) return 3;
    QNetworkAccessManager network;
    network.setProxy(QNetworkProxy::NoProxy);
    auto *reply = network.post(request, body);
    QObject::connect(reply, &QNetworkReply::sslErrors, reply, [reply](const auto &errors) {
        if (reply->sslConfiguration().peerCertificate() == QSslCertificate(pem("pinned-cert.pem")))
            reply->ignoreSslErrors(errors);
    });
    QObject::connect(reply, &QNetworkReply::finished, &app, [&] {
        if (reply->error() != QNetworkReply::NoError) qWarning() << reply->errorString();
        app.exit(reply->error() == QNetworkReply::NoError && reply->readAll() == body ? 0 : 4);
    });
    QTimer::singleShot(8000, &app, [] { QCoreApplication::exit(5); });
    return app.exec();
}
