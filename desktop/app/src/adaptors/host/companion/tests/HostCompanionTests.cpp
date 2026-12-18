// SPDX-License-Identifier: GPL-3.0-only
#include "HostCompanionServer.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSslKey>
#include <QSslSocket>
#include <QTemporaryDir>
#include <QThread>
#include <stdexcept>
#include <cstdio>
#include <vector>

using namespace Aurora::Host;
namespace {
void check(bool ok, const char *message)
{
    if (!ok) throw std::runtime_error(message);
}

template<class Predicate> void until(Predicate done, const char *message)
{
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < 4500) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(1);
    }
    check(done(), message);
}

QByteArray read(const QString &path)
{
    QFile file(path);
    check(file.open(QIODevice::ReadOnly), "fixture missing");
    return file.readAll();
}

void write(const QString &path, const QByteArray &data)
{
    QFile file(path);
    check(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(), "cannot write fixture");
}

QJsonObject parse(QTcpSocket &socket)
{
    until([&]{ return socket.canReadLine(); }, "missing RPC response");
    QJsonParseError err;
    auto value = QJsonDocument::fromJson(socket.readLine(), &err).object();
    check(err.error == QJsonParseError::NoError && value["jsonrpc"] == QStringLiteral("2.0"), "invalid response");
    return value;
}

QJsonObject call(QSslSocket &socket, const QString &method, QJsonObject params = {})
{
    const QJsonObject request{{"id", 1}, {"jsonrpc", "2.0"}, {"method", method}, {"params", params}};
    socket.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    return parse(socket);
}

void run(const QDir &tls)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 1, 0)
    qInfo() << "TLS backend:" << QSslSocket::activeBackend() << QSslSocket::sslLibraryVersionString();
#endif
    QTemporaryDir temp;
    check(temp.isValid(), "temporary directory");
    auto layout = *HostLayout::forDirectories(HostPlatform::Windows, temp.path(), temp.path());
    const auto hostPem = read(tls.filePath("pinned-cert.pem"));
    const auto clientPem = read(tls.filePath("other-cert.pem"));
    const QSslCertificate serverCert(hostPem), clientCert(clientPem);
    const auto share = temp.filePath("share");
    QString clipboard, marker, powerAction;
    int clipboardReads = 0;
    bool locked = true, supported = true;
    std::optional<bool> passwordFocus;
    QString queryError;
    CompanionPlatform platform{
        [&](QString &text){
            return readClipboardText(text, [&](const QString &type){ return type == marker; },
                                     [&](QString &out){ ++clipboardReads; out = clipboard; return QString{}; });
        },
        [&](const QString &text){ clipboard = text; return QString{}; },
        [&](const QString &action){ powerAction = action; return QString{}; },
        [&](bool &out, bool &available){ out = locked; available = supported; return queryError; },
        [&]{ return passwordFocus; }
    };
    HostCompanionServer server(layout, share, platform);
    QString error;
    auto start = [&]{ return server.start(error, QHostAddress::LocalHost, 0, serverCert.digest(QCryptographicHash::Sha256)); };
    check(!start(), "started without identity");
    QDir().mkpath(QFileInfo(layout.certificateFile()).absolutePath());
    write(layout.certificateFile(), hostPem);
    check(!start(), "started without key");
    write(layout.privateKeyFile(), read(tls.filePath("pinned-key.pem")));
    if (!start()) throw std::runtime_error(error.toStdString());
    auto configure = [&](QSslSocket &client, const QString &identity, quint16 port = 0) {
        client.setPeerVerifyName("Aurora-Offline-Test-pinned");
        client.setPeerVerifyMode(QSslSocket::VerifyPeer);
        if (!identity.isEmpty()) {
            client.setLocalCertificate(QSslCertificate(read(tls.filePath(identity + "-cert.pem"))));
            client.setPrivateKey(QSslKey(read(tls.filePath(identity + "-key.pem")), QSsl::Rsa));
        }
        QObject::connect(&client, qOverload<const QList<QSslError> &>(&QSslSocket::sslErrors), &client,
            [&client, serverCert](const QList<QSslError> &errors) {
                if (client.peerCertificate() != serverCert) return;
                for (const auto &err : errors)
                    if ((err.error() != QSslError::SelfSignedCertificate && err.error() != QSslError::CertificateUntrusted) ||
                    err.certificate() != serverCert) return;
                client.ignoreSslErrors(errors);
            });
        client.connectToHostEncrypted("127.0.0.1", port ? port : server.serverPort());
    };
    auto denied = [&](const QString &identity) {
        QSslSocket client;
        QObject::connect(&client, &QSslSocket::encrypted, &client, [&]{
            client.write("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}\n");
        });
        configure(client, identity);
        until([&]{ return client.state() == QAbstractSocket::UnconnectedState; }, "untrusted connection stayed open");
        check(!client.readAll().contains("AURORA/AGENT"), "untrusted ping succeeded");
    };
    auto state = [&](QJsonObject device) {
        write(layout.stateFile(), QJsonDocument(QJsonObject{{"root", QJsonObject{{"named_devices", QJsonArray{device}}}}}).toJson());
    };
    denied("other");
    write(layout.stateFile(), {});
    denied("other");
    const QJsonObject device{{"certificate", QString::fromLatin1(clientPem)}};
    state(device);
    denied({});
    denied("pinned");
    {
        QTcpSocket plain;
        plain.connectToHost(QHostAddress::LocalHost, server.serverPort());
        plain.write("GET / HTTP/1.1\r\n\r\n");
        until([&]{ return plain.state() == QAbstractSocket::UnconnectedState; }, "plaintext stayed open");
        check(!plain.readAll().contains("jsonrpc"), "plaintext RPC response");
    }
    QSslSocket client;
    configure(client, "other");
    until([&]{ return client.isEncrypted(); }, "paired handshake failed");
    auto result = [&](const QString &method, const QJsonObject &params = QJsonObject{}) {
        const auto reply = call(client, method, params);
        if (!reply["result"].isObject())
            throw std::runtime_error((method + ": " + reply["error"].toObject()["message"].toString()).toStdString());
        return reply["result"].toObject();
    };
    check(result("ping")["protocol"] == QStringLiteral("AURORA/AGENT/1"), "authenticated ping");
    check(result("system.capabilities")["features"] == QJsonArray{"clipboard","files","power","lockState"}, "capabilities");
    check(result("system.lockState") == QJsonObject{{"locked",true},{"supported",true},{"sessionStateKnown",true}}, "locked state");
    for (bool focused : {false, true}) {
        passwordFocus = focused;
        check(result("system.lockState") == QJsonObject{{"locked",true},{"supported",true},{"sessionStateKnown",true},
            {"focusSupported",true},{"passwordFocused",focused}}, "locked state with password focus");
    }
    locked = false;
    check(result("system.lockState") == QJsonObject{{"locked",false},{"supported",true},{"sessionStateKnown",true}}, "unlocked state");
    supported = false;
    check(result("system.lockState") == QJsonObject{{"locked",false},{"supported",false},{"sessionStateKnown",false}}, "unsupported state");
    queryError = "query failed";
    check(call(client,"system.lockState")["error"].toObject()["code"] == -32000, "query failure");
    check(call(client,"system.lockState",{{"unknown",true}})["error"].toObject()["code"] == -32602, "invalid params");
    result("clipboard.set", {{"text","sample"}});
    check(result("clipboard.get")["text"] == QStringLiteral("sample"), "clipboard round trip");
    for (auto value : {"ExcludeClipboardContentFromMonitorProcessing", "CanIncludeInClipboardHistory",
                       "Clipboard Viewer Ignore", "org.nspasteboard.ConcealedType", "org.nspasteboard.TransientType"}) {
        marker = value;
        check(result("clipboard.get")["text"] == QStringLiteral(""), "sensitive clipboard");
    }
    check(clipboardReads == 1, "accessed sensitive clipboard contents");
    check(call(client, "clipboard.set", {{"text",QString(CompanionChunkLimit, QChar(0x6C34))}}).contains("error"), "oversized UTF-8");
    for (auto action : {"lock","sleep","restart","shutdown"}) result("system.power", {{"action",action},{"dryRun",true}});
    check(powerAction.isEmpty(), "dry run executed");
    check(call(client, "system.power", {{"action","invalid"}}).contains("error"), "unknown power action");
    check(call(client, "system.power", {{"action","restart"},{"dryRun","true"}}).contains("error"), "bad dryRun");
    result("system.power", {{"action","lock"}});
    check(powerAction == "lock", "power injection");
    check(call(client, "terminal.create")["error"].toObject()["message"] == QStringLiteral("terminal feature disabled"), "terminal enabled");
    result("fs.upload", {{"path","data"},{"dataBase64","YQ=="},{"truncate",true}});
    result("fs.upload", {{"path","data"},{"offset",1},{"dataBase64","Yg=="}});
    check(result("fs.list")["entries"].toArray().size() == 1, "directory listing");
    check(result("fs.download", {{"path","data"}})["dataBase64"] == QStringLiteral("YWI="), "download bytes");
    check(call(client,"fs.upload", {{"path","data"},{"dataBase64","!"},{"truncate",true}}).contains("error"), "invalid base64");
    check(call(client,"fs.download", {{"path","data"},{"maxBytes",CompanionChunkLimit+1}}).contains("error"), "oversized chunk");
    const auto outside = temp.filePath("outside");
    QDir().mkpath(outside);
    write(QDir(outside).filePath("secret"), "untouched");
#ifdef Q_OS_WIN
    check(QProcess::execute("cmd.exe",{"/d","/c","mklink","/J",QDir::toNativeSeparators(share + "/alias"),
                           QDir::toNativeSeparators(outside)}) == 0, "create junction");
#else
    check(QFile::link(outside, share + "/alias"), "create symlink");
#endif
    for (const auto &path : QStringList{"../outside/secret","dir/../data","C:alias","data:ads","data.", "data ",
                                        "nul.txt","alias/secret",QString("a")+QChar::Null+"b"}) {
        for (auto method : {"fs.list","fs.download","fs.upload"})
            check(call(client, method, {{"path",path},{"dataBase64","Yw=="}}).contains("error"), "sandbox accepted unsafe path");
    }
    check(read(QDir(outside).filePath("secret")) == "untouched", "outside file modified");
    auto disabled = device;
    disabled["enabled"] = "false";
    state(disabled);
    check(call(client,"ping")["error"].toObject()["code"] == -32001, "existing connection survived revocation");
    denied("other");
    state({{"cert",QString::fromLatin1(clientPem)},{"aurora_unpaired","true"}});
    denied("other");
    state({{"cert",QString::fromLatin1(clientPem)},{"aurora_tailnet_scope",QString(64, QLatin1Char('b'))}});
    denied("other");
    server.acceptGrant(clientCert.digest(QCryptographicHash::Sha256), QByteArray(64, 'b'), QDeadlineTimer(30000));
    QSslSocket scoped;
    configure(scoped, "other");
    until([&]{ return scoped.isEncrypted(); }, "active grant denied");
    check(call(scoped,"ping").contains("result"), "active grant ping");
    // Shorten the existing lease after the handshake, independent of TLS backend speed.
    const QDeadlineTimer expiry(50);
    server.acceptGrant(clientCert.digest(QCryptographicHash::Sha256), QByteArray(64, 'b'), expiry);
    until([&]{ return expiry.hasExpired(); }, "lease expiry");
    check(call(scoped,"ping").contains("result"), "established connection lost at lease expiry");
    denied("other");
    state({{"cert",QString::fromLatin1(clientPem)},{"aurora_unpaired",true}});
    check(call(scoped,"ping")["error"].toObject()["code"] == -32001, "unpaired scoped connection survived");
    state({{"cert",QString::fromLatin1(clientPem)},{"aurora_tailnet_scope",QString(64, QLatin1Char('b'))}});
    server.acceptGrant(clientCert.digest(QCryptographicHash::Sha256), QByteArray(64, 'b'), QDeadlineTimer(30000));
    QSslSocket revoked;
    configure(revoked, "other");
    until([&]{ return revoked.isEncrypted(); }, "renewed lease handshake");
    check(call(revoked,"ping").contains("result"), "renewed lease ping");
    state({{"cert",QString::fromLatin1(clientPem)},{"aurora_tailnet_scope",QString(64, QLatin1Char('c'))}});
    check(call(revoked,"ping")["error"].toObject()["code"] == -32001, "lease followed reassigned scope");
    state({{"cert",QString::fromLatin1(clientPem)},{"aurora_tailnet_scope",QString(64, QLatin1Char('b'))}});
    QSslSocket cleared;
    configure(cleared, "other");
    until([&]{ return cleared.isEncrypted(); }, "clear fixture handshake");
    check(call(cleared,"ping").contains("result"), "clear fixture ping");
    server.clearGrants();
    until([&]{ return cleared.state() == QAbstractSocket::UnconnectedState; }, "clearGrants left socket connected");
    denied("other");
    state(device);
    {
        HostCompanionServer service(QDir(layout.profileDirectory()));
        check(!service.start(error, QHostAddress::LocalHost, 0, QByteArray(32, 'x')), "service ignored admin pin");
        check(service.start(error, QHostAddress::LocalHost, 0, serverCert.digest(QCryptographicHash::Sha256)),
              "readable service profile rejected");
        QSslSocket peer;
        configure(peer, "other", service.serverPort());
        until([&]{ return peer.isEncrypted(); }, "service handshake");
        check(call(peer,"ping").contains("result"), "service pairing state");
    }
    {
        HostCompanionServer limited(layout, share, platform, {200, 1500});
        check(limited.start(error, QHostAddress::LocalHost, 0), "timeout listener");
        QTcpSocket stalled;
        stalled.connectToHost(QHostAddress::LocalHost, limited.serverPort());
        until([&]{ return stalled.state() == QAbstractSocket::UnconnectedState; }, "handshake timeout");
        QSslSocket slow;
        configure(slow, "other", limited.serverPort());
        until([&]{ return slow.isEncrypted(); }, "timeout fixture handshake");
        slow.write("{");
        until([&]{ return slow.state() == QAbstractSocket::UnconnectedState; }, "partial request timeout");
        QSslSocket idle;
        configure(idle, "other", limited.serverPort());
        until([&]{ return idle.isEncrypted(); }, "idle fixture handshake");
        until([&]{ return idle.state() == QAbstractSocket::UnconnectedState; }, "idle timeout");
    }
    {
        HostCompanionServer capped(layout, share, platform);
        check(capped.start(error, QHostAddress::LocalHost, 0), "connection limit listener");
        std::vector<std::unique_ptr<QTcpSocket>> held;
        for (int i = 0; i < 32; ++i) {
            held.push_back(std::make_unique<QTcpSocket>());
            held.back()->connectToHost(QHostAddress::LocalHost, capped.serverPort());
            until([&]{ return held.back()->state() == QAbstractSocket::ConnectedState; }, "connection limit fixture");
        }
        QTcpSocket excess;
        excess.connectToHost(QHostAddress::LocalHost, capped.serverPort());
        until([&]{ return excess.state() == QAbstractSocket::UnconnectedState; }, "accepted excess connections");
    }
    {
        QSslSocket large;
        configure(large, "other");
        until([&]{ return large.isEncrypted(); }, "large line handshake");
        large.write(QByteArray(4 * 1024 * 1024 + 1, ' '));
        check(parse(large)["error"].toObject()["code"] == -32600, "oversized line");
        until([&]{ return large.state() == QAbstractSocket::UnconnectedState; }, "oversized line stayed open");
    }
    for (const auto &line : QList<QByteArray>{"GET / HTTP/1.1\r\n","{bad}\n","[]\n","{}\n",R"({"jsonrpc":"2.0","method":"ping","id":"\q"})" "\n",
                                             R"({"jsonrpc":"2.0","method":"ping","id":1.})" "\n", QByteArray("\xff\n")}) {
        QSslSocket bad;
        configure(bad, "other");
        until([&]{ return bad.isEncrypted(); }, "paired handshake");
        bad.write(line + "{\"jsonrpc\":\"2.0\",\"method\":\"ping\",\"id\":1}\n");
        check(parse(bad).contains("error"), "malformed request");
        until([&]{ return bad.state() == QAbstractSocket::UnconnectedState; }, "bad frame stayed open");
        check(!bad.canReadLine(), "processed frame after error");
    }
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    try {
        check(argc == 2 || argc == 3, "TLS fixture path required");
#if QT_VERSION >= QT_VERSION_CHECK(6, 1, 0)
        if (argc == 3) check(QSslSocket::setActiveBackend(QString::fromLatin1(argv[2])), "TLS backend unavailable");
#endif
        run(QDir(QString::fromLocal8Bit(argv[1])));
    } catch (const std::exception &e) {
        fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    return 0;
}
