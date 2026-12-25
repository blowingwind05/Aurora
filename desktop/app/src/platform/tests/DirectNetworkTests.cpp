// SPDX-License-Identifier: GPL-3.0-only
#include "../DirectNetwork.h"
#include "../../../../../shared/moonlight-common-c/src/AuroraPhysicalRoute.h"

#include <QCoreApplication>
#include <QNetworkProxy>
#include <QEventLoop>
#include <QTimer>
#include <QSslSocket>
#include <QTcpServer>
#include <QUdpSocket>
#include <cstdio>
#include <stdexcept>

using namespace Aurora::DirectNetwork;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

// Exercise Qt's real connect path on loopback, without putting a physical
// interface on loopback. The accepted source port must be the pre-bound one.
static void checkQtDial(bool encrypted)
{
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    CHECK(server.listen(QHostAddress::LocalHost, 0));
    QTcpSocket plain;
    QSslSocket tls;
    QTcpSocket &client = encrypted ? static_cast<QTcpSocket &>(tls) : plain;
    client.setProxy(QNetworkProxy::NoProxy);
    const auto fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    CHECK(qintptr(fd) != -1);
    sockaddr_in local{};
    local.sin_family = AF_INET;
#ifdef Q_OS_MACOS
    local.sin_len = sizeof(local);
#endif
    CHECK(::bind(fd, reinterpret_cast<const sockaddr *>(&local), sizeof(local)) == 0);
    CHECK(client.setSocketDescriptor(qintptr(fd), QAbstractSocket::BoundState));
    const auto port = client.localPort();
    bool preserved = false;
    QObject::connect(&client, &QAbstractSocket::stateChanged, &client, [&](QAbstractSocket::SocketState state) {
        if (state == QAbstractSocket::ConnectedState)
            preserved = client.socketDescriptor() == qintptr(fd) && client.localPort() == port;
    });
    if (encrypted) tls.connectToHostEncrypted(QStringLiteral("127.0.0.1"), server.serverPort());
    else plain.connectToHost(QHostAddress::LocalHost, server.serverPort());
    CHECK(client.waitForConnected(2000));
    CHECK(server.waitForNewConnection(2000));
    CHECK(preserved && port && server.nextPendingConnection()->peerPort() == port);
    client.abort();
}

// Query and bind only. Never connect or send data to the sample addresses.
static void inspect(const QHostAddress &target, int family, const unsigned char *bytes)
{
    const auto index = aurora_physical_index(family, bytes);
    CHECK(routeAvailable(target) == bool(index));
    QTcpSocket plain;
    QSslSocket tls;
    for (auto *socket : {&plain, static_cast<QTcpSocket *>(&tls)}) {
        socket->setProxy(QNetworkProxy::NoProxy);
        CHECK(prepareTcp(*socket, target) == bool(index));
        if (!index) {
            CHECK(socket->socketDescriptor() == -1);
            continue;
        }
        CHECK(socket->state() == QAbstractSocket::BoundState && socket->localPort());
        const auto fd = socket->socketDescriptor();
        CHECK(fd != -1);
        const bool v4 = family == AF_INET;
        quint32 actual = 0;
#ifdef Q_OS_WIN
        int size = sizeof(actual);
        CHECK(getsockopt(SOCKET(fd), v4 ? IPPROTO_IP : IPPROTO_IPV6, v4 ? IP_UNICAST_IF : IPV6_UNICAST_IF,
                         reinterpret_cast<char *>(&actual), &size) == 0);
#else
        socklen_t size = sizeof(actual);
        CHECK(getsockopt(int(fd), v4 ? IPPROTO_IP : IPPROTO_IPV6, v4 ? IP_BOUND_IF : IPV6_BOUND_IF,
                         &actual, &size) == 0);
#endif
        CHECK(actual == index);
    }
    std::printf("IPv%d TCP/TLS: %s\n", family == AF_INET ? 4 : 6, index ? "bound" : "unavailable");
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    try {
        // A link transition typically emits several route and address notifications.
        {
            QEventLoop loop;
            auto *changes = watchRouteChanges(&loop);
            CHECK(changes->isSingleShot() && !changes->isActive());
            int reports = 0;
            QObject::connect(changes, &QTimer::timeout, &loop, [&] { ++reports; });
            for (int i = 0; i < 3; ++i)
                CHECK(QMetaObject::invokeMethod(changes, "start", Qt::QueuedConnection));
            QTimer::singleShot(750, &loop, &QEventLoop::quit);
            loop.exec();
            CHECK(reports == 1);
        }
        checkQtDial(false);
        checkQtDial(true);
        for (const auto *ip : {"127.0.0.1", "127.0.0.2", "::1", "100.64.0.2", "fd7a:115c:a1e0::2"}) {
            QTcpSocket socket;
            CHECK(routeAvailable(QHostAddress(ip)));
            CHECK(prepareTcp(socket, QHostAddress(ip)) && socket.socketDescriptor() == -1);
        }
        for (const auto *ip : {"", "198.18.0.1", "2001:2::1", "::ffff:192.0.2.3"}) {
            QSslSocket socket;
            CHECK(!routeAvailable(QHostAddress(ip)));
            CHECK(!prepareTcp(socket, QHostAddress(ip)) && socket.socketDescriptor() == -1);
        }
        QUdpSocket probe;
        probe.setProxy(QNetworkProxy::NoProxy);
        CHECK(probe.bind(QHostAddress::AnyIPv4, 0));
        CHECK(!bindLanProbe(probe.socketDescriptor(), 0));
        CHECK(!bindLanProbe(-1, 1));
        const unsigned char v4[] = {192, 0, 2, 7};
        const unsigned char v6[] = {0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7};
        inspect(QHostAddress("192.0.2.7"), AF_INET, v4);
        inspect(QHostAddress("2001:db8::7"), AF_INET6, v6);
    } catch (const std::exception &error) {
        std::fprintf(stderr, "Direct network check failed: %s\n", error.what());
        return 1;
    }
    return 0;
}
