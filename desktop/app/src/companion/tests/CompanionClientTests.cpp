// SPDX-License-Identifier: GPL-3.0-only
#include "CompanionClient.h"
#include "aurora_session.h"
#include "HostCompanionServer.h"
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QScopeGuard>
#include <QSslKey>
#include <QSslSocket>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

using namespace Aurora;
using namespace Aurora::Host;
namespace {
QByteArray fixture(QString name)
{
    QFile file(QDir(QStringLiteral(TLS_FIXTURES)).filePath(name));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
bool write(const QString &name, const QByteArray &data)
{
    QFile file(name);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}
}
class CompanionClientTests : public QObject {
    Q_OBJECT
    QTemporaryDir dir;
    HostLayout layout = *HostLayout::forDirectories(HostPlatform::Windows, dir.path(), dir.path());
    QByteArray pin;
    QSslConfiguration identity;
    QString clipboard;
    std::optional<bool> passwordFocus;
    HostCompanionServer server{layout, dir.path(), {
        [this](QString &out){ out = clipboard; return QString{}; },
        [this](const QString &in){ clipboard = in; return QString{}; }, {},
        [](bool &locked, bool &supported){ locked = supported = true; return QString{}; },
        [this]{ return passwordFocus; }
    }};
private slots:
    void agentCapabilitiesAndEnvelope() {
        auto caps = aurora_agent_capabilities("AURORA/AGENT/1", 14);
        QVERIFY(caps.verified);
        aurora_agent_feature(&caps, "terminalX", 9);
        aurora_agent_feature(&caps, "files\0", 6);
        aurora_agent_feature(&caps, "Power", 5);
        QVERIFY(!caps.terminal && !caps.files && !caps.power);
        for (const QByteArray name : {"clipboard", "power", "terminal", "files", "lockState", "files"})
            aurora_agent_feature(&caps, name.constData(), name.size());
        QVERIFY(caps.clipboard && caps.power && caps.terminal && caps.files && caps.lock_state);
        caps = aurora_agent_capabilities("AURORA/AGENT/2", 14);
        aurora_agent_feature(&caps, "lockState", 9);
        QVERIFY(!caps.verified && !caps.lock_state);
        QVERIFY(!aurora_agent_capabilities("AURORA/AGENT/1\0", 15).verified);
        // 0 missing, 1 explicit null or scalar, 2 object.
        for (int result = 0; result <= 2; ++result) {
            for (int error = 0; error <= 2; ++error) {
                const int expected = result == 2 && !error ? AURORA_RPC_RESULT :
                    error == 2 && !result ? AURORA_RPC_ERROR : AURORA_RPC_INVALID;
                QCOMPARE(aurora_agent_response("2.0", 3, true, result != 0, result == 2,
                                               error != 0, error == 2), expected);
            }
        }
        QVERIFY(aurora_agent_response("2.0", 3, false, true, true, false, false) == AURORA_RPC_INVALID);
        QVERIFY(aurora_agent_response("2.0\0", 4, true, true, true, false, false) == AURORA_RPC_INVALID);
    }

    void initTestCase() {
        identity = QSslConfiguration::defaultConfiguration();
        pin = QSslCertificate(fixture("pinned-cert.pem")).digest(QCryptographicHash::Sha256);
        QVERIFY(QDir().mkpath(QFileInfo(layout.certificateFile()).absolutePath()));
        QVERIFY(write(layout.certificateFile(), fixture("pinned-cert.pem")));
        QVERIFY(write(layout.privateKeyFile(), fixture("pinned-key.pem")));
        const QJsonObject paired{{"cert",QString::fromLatin1(fixture("other-cert.pem"))}};
        QVERIFY(write(layout.stateFile(), QJsonDocument(QJsonObject{{"root",QJsonObject{{"named_devices",QJsonArray{paired}}}}}).toJson()));
        identity.setLocalCertificate(QSslCertificate(fixture("other-cert.pem")));
        identity.setPrivateKey(QSslKey(fixture("other-key.pem"), QSsl::Rsa));
        QString error;
        QVERIFY2(server.start(error, QHostAddress::LocalHost, 0, pin), qPrintable(error));
    }
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    void unavailableRouteDoesNotDial() {
        CompanionClient client("2001:2::7", server.serverPort(), pin, identity);
        QSignalSpy failed(&client, &CompanionClient::connectionError);
        client.start();
        QCOMPARE(failed.size(), 1);
        QCOMPARE(failed.first().first().toString(), QStringLiteral("No physical route to companion"));
        QVERIFY(!client.isReady());
        client.stop();
    }
#endif
    void bypassesApplicationProxy() {
        const auto previousProxy = QNetworkProxy::applicationProxy();
        const bool usedSystemProxy = QNetworkProxyFactory::usesSystemConfiguration();
        const auto restoreProxy = qScopeGuard([previousProxy, usedSystemProxy] {
            if (usedSystemProxy)
                QNetworkProxyFactory::setUseSystemConfiguration(true);
            else
                QNetworkProxy::setApplicationProxy(previousProxy);
        });
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"), 1));

        HostCompanionServer directServer(layout, dir.path(), {});
        QString error;
        QVERIFY2(directServer.start(error, QHostAddress::LocalHost, 0, pin), qPrintable(error));
        QCOMPARE(directServer.proxy().type(), QNetworkProxy::NoProxy);
        CompanionClient client("127.0.0.1", directServer.serverPort(), pin, identity);
        client.start();
        // Qt can bypass proxies for loopback even when the socket inherits DefaultProxy.
        const auto *socket = client.findChild<QSslSocket *>();
        QVERIFY(socket);
        QCOMPARE(socket->proxy().type(), QNetworkProxy::NoProxy);
        QTRY_VERIFY(client.isReady());
        int replies = 0;
        client.ping([&](QString protocol, QString error) {
            QVERIFY(error.isEmpty());
            QCOMPARE(protocol, QStringLiteral("AURORA/AGENT/1"));
            ++replies;
        });
        client.capabilities([&](QJsonObject caps, QString error) {
            QVERIFY(error.isEmpty());
            QVERIFY(caps.value("features").toArray().contains("files"));
            ++replies;
        });
        QTRY_COMPARE(replies, 2);
    }
    void pairedIpv6Loopback() {
        QTcpServer probe;
        if (!probe.listen(QHostAddress::LocalHostIPv6, 0))
            QSKIP("IPv6 loopback unavailable");
        probe.close();
        HostCompanionServer local(layout, dir.path(), {});
        QString error;
        QVERIFY2(local.start(error, QHostAddress::LocalHostIPv6, 0, pin), qPrintable(error));
        bool replied = false;
        CompanionClient client("::1", local.serverPort(), pin, identity);
        client.start();
        QTRY_VERIFY(client.isReady());
        client.ping([&](QString protocol, QString failure) {
            QVERIFY(failure.isEmpty());
            QCOMPARE(protocol, QStringLiteral("AURORA/AGENT/1"));
            replied = true;
        });
        QTRY_VERIFY(replied);
    }

    void confirmedPowerUsesPairedConnection() {
        QStringList calls;
        CompanionPlatform platform{};
        platform.power = [&](const QString &action) {
            calls.append(action);
            return action == "shutdown" ? QStringLiteral("denied") : QString{};
        };
        HostCompanionServer mock(layout, dir.path(), platform);
        QString error;
        QVERIFY2(mock.start(error, QHostAddress::LocalHost, 0, pin), qPrintable(error));
        CompanionClient client("127.0.0.1", mock.serverPort(), pin, identity);
        client.start();
        QTRY_VERIFY(client.isReady());
        QList<bool> replies;
        auto done = [&](bool accepted, QString) { replies.append(accepted); };
        client.requestPower("restart", [] { return true; }, done);
        QTRY_COMPARE(replies.size(), 1);
        QVERIFY(replies.last());
        client.requestPower("shutdown", [] { return false; }, done);
        QTRY_COMPARE(replies.size(), 2);
        QVERIFY(!replies.last());
        QCOMPARE(calls.size(), 1);
        client.requestPower("shutdown", [] { return true; }, done);
        QTRY_COMPARE(replies.size(), 3);
        QVERIFY(!replies.last());
        QCOMPARE(calls, (QStringList{"restart", "shutdown"}));

        CompanionClient unsupported("127.0.0.1", server.serverPort(), pin, identity);
        unsupported.start();
        QTRY_VERIFY(unsupported.isReady());
        unsupported.requestPower("restart", [] { return true; }, [&](bool ok, QString reason) {
            QCOMPARE(reason, QStringLiteral("unsupported"));
            replies.append(ok);
        });
        QTRY_COMPARE(replies.size(), 4);
        QVERIFY(!replies.last());
        client.requestPower("lock", [] { return true; }, done);
        QTRY_COMPARE(replies.size(), 5);
        QVERIFY(replies.last());
        QCOMPARE(calls.last(), QStringLiteral("lock"));
        client.requestPower("sleep", [] { return true; }, done);
        QCOMPARE(replies.size(), 6);
        QVERIFY(!replies.last());
        QCOMPARE(calls.size(), 3);
    }
    void bulkFailureLeavesControlReady() {
        CompanionClient client("127.0.0.1", server.serverPort(), pin, identity);
        QSignalSpy connections(&client, &CompanionClient::connected);
        QSignalSpy failed(&client, &CompanionClient::clipboardFailed);
        QSignalSpy blocks(&client, &CompanionClient::clipboardBlock);
        client.start();
        QTRY_VERIFY(client.isReady());
        const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto stale = QUuid::createUuid().toString(QUuid::WithoutBraces);
        client.transferClipboard(stale, "../bad", 1);
        client.transferClipboard(stale, id, -1);
        QCOMPARE(failed.size(), 2);
        int invalid = 0;
        for (const auto &message : {QJsonObject{}, QJsonObject{{"chunk",QJsonObject{}}},
                                    QJsonObject{{"offer",QJsonObject{{"inline","AA=="}}}}}) {
            client.syncClipboard(message, [&](QJsonObject, QString error) {
                if (error == "Invalid clipboard request") ++invalid;
            });
        }
        QCOMPARE(invalid, 3);
        client.transferClipboard(stale, id, 123);
        bool pong = false;
        client.ping([&](QString protocol, QString error) {
            pong = error.isEmpty() && protocol == "AURORA/AGENT/1";
        });
        QTRY_VERIFY(pong);
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 3, 7000);
        QCOMPARE(blocks.size(), 0);
        QCOMPARE(connections.size(), 1);
        QVERIFY(client.isReady());
    }
    void clipboardPayloadBounds() {
        CompanionClient client("127.0.0.1", server.serverPort(), pin, identity);
        client.start();
        QTRY_VERIFY(client.isReady());
        const QString limit(128 * 1024, QChar(0xe9));
        int replies = 0;
        for (const auto &invalid : {limit + "!", QStringLiteral("a\0b")}) {
            client.writeClipboard(invalid, [&](bool ok, QString error) {
                QVERIFY(!ok && error == "Invalid clipboard text");
                ++replies;
            });
        }
        QCOMPARE(replies, 2); // Rejected locally, before submitting an RPC.
        client.writeClipboard(limit, [&](bool ok, QString error) {
            QVERIFY(ok && error.isEmpty());
            ++replies;
        });
        QTRY_COMPARE(replies, 3);
        client.readClipboard([&](QString value, QString error) {
            QVERIFY(error.isEmpty() && value == limit);
            ++replies;
        });
        QTRY_COMPARE(replies, 4);
        clipboard = QStringLiteral("a\0b");
        client.readClipboard([&](QString value, QString error) {
            QVERIFY(value.isEmpty() && error == "Invalid clipboard response");
            ++replies;
        });
        QTRY_COMPARE(replies, 5);
        clipboard.clear();
    }
    void roundTripsAndReconnect() {
        CompanionClient client("127.0.0.1", server.serverPort(), pin, identity);
        client.start();
        QTRY_VERIFY(client.isReady());
        int replies = 0;
        client.ping([&](QString protocol, QString error){
            QVERIFY(error.isEmpty()); QCOMPARE(protocol, QStringLiteral("AURORA/AGENT/1")); ++replies;
        });
        client.capabilities([&](QJsonObject caps, QString error){
            QVERIFY(error.isEmpty()); QVERIFY(caps["features"].toArray().contains("lockState")); ++replies;
        });
        client.lockState([&](CompanionClient::LockState state, QString error){
            QVERIFY(error.isEmpty()); QVERIFY(state.supported && state.locked);
            QVERIFY(!state.focusSupported && !state.passwordFocused); ++replies;
        });
        client.writeClipboard("test", [&](bool ok, QString error){ QVERIFY(error.isEmpty() && ok); ++replies; });
        client.readClipboard([&](QString value, QString error){
            QVERIFY(error.isEmpty()); QCOMPARE(value, QStringLiteral("test")); ++replies;
        });
        QTRY_COMPARE(replies, 5);
        QSignalSpy reconnect(&client, &CompanionClient::connected);
        server.clearGrants();
        QTRY_COMPARE(reconnect.count(), 1);
        client.stop();
        QVERIFY(!client.isReady());
    }
    void readsPasswordFocus() {
        CompanionClient client("127.0.0.1", server.serverPort(), pin, identity);
        client.start();
        QTRY_VERIFY(client.isReady());
        int replies = 0;
        for (bool focused : {false, true}) {
            passwordFocus = focused;
            client.lockState([&, focused](CompanionClient::LockState state, QString error) {
                QVERIFY(error.isEmpty());
                QVERIFY(state.locked && state.supported && state.focusSupported);
                QCOMPARE(state.passwordFocused, focused);
                ++replies;
            });
            QTRY_COMPARE(replies, focused ? 2 : 1);
        }
        passwordFocus.reset();
    }
    void requestDeadline() {
        CompanionClient client("127.0.0.1", server.serverPort(), pin, identity, nullptr, 500);
        client.start();
        QTRY_VERIFY(client.isReady());
        int replies = 0;
        client.ping([&](QString, QString error){ QVERIFY(error.isEmpty()); ++replies; });
        QTRY_COMPARE(replies, 1);
        for (auto *socket : server.findChildren<QSslSocket *>())
            if (socket->state() == QAbstractSocket::ConnectedState) socket->blockSignals(true);
        client.ping([&](QString, QString error){ QVERIFY(error.contains("timed out")); ++replies; });
        QTRY_COMPARE(replies, 2);
        client.stop();
        for (auto *socket : server.findChildren<QSslSocket *>()) socket->blockSignals(false);
    }
    void reject_data() {
        QTest::addColumn<QString>("failure");
        for (auto failure : {"wrongPin","missingPin","unpaired"}) QTest::newRow(failure) << QString::fromLatin1(failure);
    }
    void reject() {
        QFETCH(QString, failure);
        auto config = identity;
        auto digest = pin;
        if (failure == "missingPin") digest.clear();
        if (failure == "wrongPin") digest[0] = char(digest[0] ^ 1);
        if (failure == "unpaired") {
            config.setLocalCertificate(QSslCertificate(fixture("pinned-cert.pem")));
            config.setPrivateKey(QSslKey(fixture("pinned-key.pem"), QSsl::Rsa));
        }
        CompanionClient client("127.0.0.1", server.serverPort(), digest, config);
        QSignalSpy errors(&client, &CompanionClient::connectionError);
        QSignalSpy connections(&client, &CompanionClient::connected);
        bool authenticated = false;
        connect(&client, &CompanionClient::connected, this, [&]{
            client.ping([&](QString, QString error){ authenticated |= error.isEmpty(); });
        });
        client.start();
        QTRY_VERIFY(errors.count() > 0);
        QVERIFY(!client.isReady());
        QVERIFY(!authenticated);
        if (failure != "unpaired") QCOMPARE(connections.count(), 0);
        client.stop();
    }
};
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
#if QT_VERSION >= QT_VERSION_CHECK(6,1,0)
    if (qEnvironmentVariableIsSet("AURORA_TEST_TLS") &&
        !QSslSocket::setActiveBackend(qEnvironmentVariable("AURORA_TEST_TLS"))) return 1;
#endif
    CompanionClientTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "CompanionClientTests.moc"
