// SPDX-License-Identifier: GPL-3.0-only
#include "HostCompanionServer.h"
#include "../../ClipboardEndpoint.h"
#include "../../../../../runtime/host/aurora_ws.h"
#include <QGuiApplication>
#include <QImage>
#include <QRandomGenerator>
#include <QUuid>
#include <QTimer>
#include <QUrl>
#include <exception>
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

namespace ws = aurora::ws;

ws::Http header(QSslSocket &socket)
{
    ws::Http h;
    size_t used = 0;
    until([&]{return ws::parseHttp(socket.peek(16384).toStdString(),h,used) == ws::Status::Ready;},
          "missing HTTP header");
    socket.read(qint64(used));
    return h;
}

std::string handshake(QSslSocket &socket)
{
    QByteArray nonce(16,Qt::Uninitialized);
    for (auto &c : nonce) c = char(QRandomGenerator::system()->generate());
    const auto key = nonce.toBase64().toStdString();
    const auto request = ws::upgradeRequest("localhost",key);
    socket.write(request.data(),2);
    socket.write(QByteArray::fromStdString(request.substr(2)));
    return key;
}

void upgrade(QSslSocket &socket)
{
    const auto key = handshake(socket);
    const auto switching = header(socket);
    check(switching.status == 101 && switching.key == ws::acceptKey(key),"WebSocket upgrade");
}

QByteArray masked(const QByteArray &message)
{
    return QByteArray::fromStdString(ws::frame(1,message.toStdString(),QRandomGenerator::system()->generate()));
}

QJsonObject parse(QSslSocket &socket)
{
    ws::Reader reader(false);
    size_t used = 0;
    int opcode = 0;
    std::string payload;
    until([&]{return reader.next(socket.peek(4194320).toStdString(),used,opcode,payload)
                    == ws::Status::Ready;},"missing WebSocket message");
    socket.read(qint64(used));
    check(opcode == 1 && payload.find('\n') == std::string::npos,"text message expected");
    auto value = QJsonDocument::fromJson(QByteArray::fromStdString(payload)).object();
    check(value["jsonrpc"] == QStringLiteral("2.0"), "invalid response");
    return value;
}

QJsonObject call(QSslSocket &socket, const QString &method, QJsonObject params = {})
{
    const QJsonObject request{{"id", 1}, {"jsonrpc", "2.0"}, {"method", method}, {"params", params}};
    socket.write(masked(QJsonDocument(request).toJson(QJsonDocument::Compact)));
    return parse(socket);
}

void run(const QDir &tls, bool webTests)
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
    Aurora::Materialize materialize;
    qint64 revision = 1;
    auto mime = std::make_unique<QMimeData>();
    mime->setText("preexisting");
    if (webTests) platform.clipboardEndpoint = [&] {
        return std::make_shared<Aurora::ClipboardEndpoint>(Aurora::ClipboardAccess{
            [&]{return revision;}, [&]{return mime.get();},
            [&](QMimeData *m){mime.reset(m); ++revision;}, [](const QMimeData *){return false;},
            [&](const QList<Aurora::ClipboardEntry> &,const QByteArray &,Aurora::Materialize get) {
                materialize = std::move(get);
                return true;
            }
        });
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
            handshake(client);
        });
        configure(client, identity);
        until([&]{ return client.state() == QAbstractSocket::UnconnectedState; }, "untrusted connection stayed open");
        check(!client.readAll().contains("101 Switching"), "untrusted upgrade succeeded");
    };
    auto state = [&](QJsonObject device) {
        write(layout.stateFile(), QJsonDocument(QJsonObject{{"root", QJsonObject{{"named_devices", QJsonArray{device}}}}}).toJson());
    };
    denied("other");
    write(layout.stateFile(), {});
    denied("other");
    const QJsonObject device{{"certificate", QString::fromLatin1(clientPem)}};
    state(device);
    if (webTests) {
        locked = false;
        QSslSocket invalid;
        configure(invalid,"other");
        until([&]{return invalid.isEncrypted();},"invalid HTTP fixture");
        invalid.write("GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");
        until([&]{return invalid.state() == QAbstractSocket::UnconnectedState;},"invalid HTTP path");
        QSslSocket control;
        configure(control,"other");
        until([&]{return control.isEncrypted();},"WSS TLS");
        upgrade(control);
        auto rpc = [&](QString method, QJsonObject params = {}) {
            auto response = call(control,method,params);
            check(response["id"] == 1 && response["result"].isObject(),"WSS RPC result");
            return response["result"].toObject();
        };
        // An interleaved control frame must not break a fragmented text RPC.
        auto fragment = ws::frame(1,R"({"jsonrpc":"2.0",)",QRandomGenerator::system()->generate());
        fragment[0] = 1;
        const auto ping = ws::frame(9,"probe",QRandomGenerator::system()->generate());
        const auto tail = ws::frame(0,R"("method":"ping","id":7})",QRandomGenerator::system()->generate());
        control.write(QByteArray::fromStdString(fragment+ping+tail));
        const auto pong = QByteArray::fromStdString(ws::frame(10,"probe"));
        until([&]{return control.bytesAvailable() >= pong.size();},"missing pong");
        check(control.read(pong.size()) == pong && parse(control).value("id") == 7,"fragment or pong");
        check(rpc("system.capabilities")["features"].toArray().contains("clipboardV3"),"missing V3");
        check(!rpc("clipboard.sync")["ok"].toBool(),"unsubscribed sync");
        const auto subscription = rpc("clipboard.subscribe");
        const auto session = subscription["session"].toString().toStdString();
        check(subscription.size() == 2 && subscription["ok"].toBool() && ws::uuid(session),"subscribe");
        QElapsedTimer quiet;
        quiet.start();
        until([&]{return quiet.elapsed() >= 350;},"baseline");
        check(!control.bytesAvailable(),"initial clipboard leaked");
        auto changed = [&] {
            const auto notification = parse(control);
            check(notification.value("method") == "clipboard.changed" && !notification.contains("id"),
                  "missing clipboard notification");
            return notification.value("params").toObject();
        };
        mime->setText(QString(QChar(0x6c34)));
        ++revision;
        auto offer = changed()["offer"].toObject();
        check(offer["text"] == mime->text() && offer["size"] == 3 && !offer.contains("inline"),"UTF-8 offer");
        const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        check(!rpc("clipboard.sync",{{"chunk",QJsonObject{}}})["ok"].toBool(),"remote chunk accepted");
        check(rpc("clipboard.sync",{{"offer",QJsonObject{{"kind","text"},{"id",id},{"text","hello"},{"size",5}}}})
              ["applied"] == id && mime->text() == "hello","text upload");

        auto openBulk = [&](QSslSocket &s, const char *method, QString uuid, std::string token, int length) {
            configure(s,"other");
            until([&]{return s.isEncrypted();},"bulk TLS");
            s.write(QByteArray::fromStdString(ws::request(method,"localhost",uuid.toStdString(),token,length)));
        };
        auto body = [&](QSslSocket &s) {
            const auto h = header(s);
            check(h.status == 200,"bulk response");
            until([&]{return s.bytesAvailable() >= qint64(h.length);},"incomplete body");
            return s.read(qint64(h.length));
        };
        QImage image(1400,900,QImage::Format_RGB32);
        QRandomGenerator noise(42);
        for (int y = 0; y < image.height(); ++y) {
            auto *row = reinterpret_cast<QRgb *>(image.scanLine(y));
            for (int x = 0; x < image.width(); ++x) row[x] = noise.generate() | 0xff000000;
        }
        mime.reset(new QMimeData);
        mime->setImageData(image);
        ++revision;
        auto photo = changed();
        if (!photo.contains("offer")) photo = changed();
        offer = photo["offer"].toObject();
        const auto png = offer.value("id").toString();
        check(offer["kind"] == "png" && offer.size() == 3,"inline image leaked");
        check(rpc("clipboard.sync",{{"pull",png}})["ok"].toBool(),"download intent");
        check(!rpc("clipboard.sync",{{"applied",png}})["ok"].toBool(),"premature ack");
        const QJsonObject secondPeer{{"certificate", QString::fromLatin1(hostPem)}};
        const QJsonObject both{{"named_devices",QJsonArray{device,secondPeer}}};
        write(layout.stateFile(),QJsonDocument(QJsonObject{{"root",both}}).toJson());
        QSslSocket outsider;
        configure(outsider,"pinned");
        until([&]{return outsider.isEncrypted();},"second paired client");
        outsider.write(QByteArray::fromStdString(ws::request("GET","localhost",png.toStdString(),session,0)));
        check(header(outsider).status == 403,"other paired client claimed content");
        state(device);
        QSslSocket wrong, get, replay;
        openBulk(wrong,"GET",png,id.toStdString(),0);
        check(header(wrong).status == 403,"wrong session accepted");
        openBulk(get,"GET",png,session,0);
        const auto bytes = body(get);
        check(bytes.size() > 2*1024*1024 && bytes.size() == offer["size"].toInt() && QImage::fromData(bytes).pixel(0,0) == image.pixel(0,0),
              "raw PNG download");
        openBulk(replay,"GET",png,session,0);
        check(header(replay).status == 403,"download replay");
        check(rpc("clipboard.sync",{{"applied",png}})["ok"].toBool(),"download ack");

        auto upload = QUuid::createUuid().toString(QUuid::WithoutBraces);
        offer = {{"kind","png"},{"id",upload},{"size",bytes.size()}};
        offer.insert("inline","AA==");
        check(!rpc("clipboard.sync",{{"offer",offer}})["ok"].toBool(),"inline PNG accepted");
        offer.remove("inline");
        check(rpc("clipboard.sync",{{"offer",offer}})["pull"] == upload,"PNG pull");
        QSslSocket badLength, put;
        openBulk(badLength,"PUT",upload,session,bytes.size()+1);
        check(header(badLength).status == 403,"wrong PUT length");
        openBulk(put,"PUT",upload,session,bytes.size());
        put.write(bytes.left(1));
        check(rpc("ping").contains("protocol"),"control blocked by pending PUT");
        put.write(bytes.mid(1));
        check(QJsonDocument::fromJson(body(put)).object().value("applied") == upload && mime->hasImage(),
              "PNG upload failed");
        const QByteArray first(2200000,'a'), second("tail");
        const auto a = temp.filePath("a.bin"), b = temp.filePath("b.bin");
        write(a,first);
        write(b,second);
        mime.reset(new QMimeData);
        mime->setUrls({QUrl::fromLocalFile(a),QUrl::fromLocalFile(b)});
        ++revision;
        const auto manifest = changed().value("offer").toObject();
        check(manifest.value("kind") == "files" && manifest.value("entries").toArray().size() == 2 &&
              manifest.value("size").toInt() == first.size()+second.size(),"files manifest");
        QSslSocket files;
        openBulk(files,"GET",manifest.value("id").toString(),session,0);
        check(body(files) == first+second,"file download order");
        check(rpc("clipboard.sync",{{"applied",manifest.value("id")}})["ok"].toBool(),"files ack");
        const auto fileId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        auto incoming = manifest;
        incoming.insert("id",fileId);
        check(rpc("clipboard.sync",{{"offer",incoming}})["offered"] == fileId && materialize,
              "delayed file offer");
        QSslSocket early;
        openBulk(early,"PUT",fileId,session,first.size()+second.size());
        check(header(early).status == 403,"premature upload accepted");
        QSslSocket filePut;
        std::exception_ptr failure;
        QTimer::singleShot(0,[&] {
            try {
                check(changed().value("pull") == fileId,"missing delayed pull");
                openBulk(filePut,"PUT",fileId,session,first.size()+second.size());
                filePut.write(first+second);
            } catch (...) {
                failure = std::current_exception();
                control.abort();
            }
        });
        const auto paths = materialize();
        if (failure) std::rethrow_exception(failure);
        check(paths.size() == 2 && read(paths.first()) == first && read(paths.last()) == second,
              "file upload order");
        check(QJsonDocument::fromJson(body(filePut)).object().value("applied") == fileId,"file ack");
        const auto interrupted = QUuid::createUuid().toString(QUuid::WithoutBraces);
        offer.insert("id",interrupted);
        check(rpc("clipboard.sync",{{"offer",offer}})["pull"] == interrupted,"cancel fixture");
        QSslSocket partial;
        openBulk(partial,"PUT",interrupted,session,bytes.size());
        partial.write(bytes.left(1));
        check(rpc("clipboard.sync",{{"cancel",true}})["ok"].toBool(),"cancel");
        until([&]{return partial.state() == QAbstractSocket::UnconnectedState;},"cancel left body connected");
        check(rpc("ping").contains("protocol"),"cancel closed control");
        const auto corrupt = QUuid::createUuid().toString(QUuid::WithoutBraces);
        offer.insert("id",corrupt);
        offer.insert("size",4);
        check(rpc("clipboard.sync",{{"offer",offer}})["pull"] == corrupt,"invalid PNG fixture");
        QSslSocket invalidPng;
        openBulk(invalidPng,"PUT",corrupt,session,4);
        invalidPng.write("oops");
        check(QJsonDocument::fromJson(body(invalidPng)).object() == QJsonObject{{"ok",false}},
              "invalid image was acknowledged");
        check(changed().value("reject") == corrupt,"missing invalid PNG reject");
        check(rpc("clipboard.sync",{{"stop",true}})["ok"].toBool(),"stop");
        check(!rpc("clipboard.sync")["ok"].toBool(),"sync after stop");
        control.write(QByteArray::fromStdString(ws::frame(1,"{}")));
        until([&]{return control.state() == QAbstractSocket::UnconnectedState;},"unmasked frame accepted");
        return;
    }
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
    upgrade(client);
    auto result = [&](const QString &method, const QJsonObject &params = QJsonObject{}) {
        const auto reply = call(client, method, params);
        if (!reply["result"].isObject())
            throw std::runtime_error((method + ": " + reply["error"].toObject()["message"].toString()).toStdString());
        return reply["result"].toObject();
    };
    check(result("ping")["protocol"] == QStringLiteral("AURORA/AGENT/1"), "authenticated ping");
    check(result("system.capabilities")["features"] == QJsonArray{"clipboard","files","power","lockState","clipboardV3"}, "capabilities");
    const QJsonObject unavailable{{"ok", false}};
    {
        bool queried = false, completed = false;
        auto stale = platform;
        stale.lockState = [&](bool &, bool &) { queried = true; return QString{}; };
        {
            ClipboardSession session;
            check(session.submit(stale, {}, [&](const QJsonObject &reply) {
                completed = reply == unavailable;
            }), "queue stale sync");
        }
        until([&] { return completed; }, "stopped sync failed to complete");
        check(!queried, "queued sync accessed a stopped session");
    }
    check(result("clipboard.subscribe") == unavailable, "locked sync");
    check(call(client, "clipboard.close").contains("error"), "peer closed a clipboard scope");
    {
        QSslSocket oversized;
        configure(oversized, "other");
        until([&]{ return oversized.isEncrypted(); }, "clipboard frame handshake");
        upgrade(oversized);
        check(call(oversized, "clipboard.sync", {{"pad", QString(ClipboardFrameLimit, 'x')}})
                  ["error"].toObject()["code"] == -32600, "oversized sync");
    }
    check(result("system.lockState") == QJsonObject{{"locked",true},{"supported",true},{"sessionStateKnown",true}}, "locked state");
    for (bool focused : {false, true}) {
        passwordFocus = focused;
        check(result("system.lockState") == QJsonObject{{"locked",true},{"supported",true},{"sessionStateKnown",true},
            {"focusSupported",true},{"passwordFocused",focused}}, "locked state with password focus");
    }
    locked = false;
    // This QCoreApplication has no GUI clipboard. The endpoint's negative result
    // must be delivered unchanged, ahead of a pipelined non-clipboard request.
    client.write(masked(R"({"jsonrpc":"2.0","id":2,"method":"clipboard.subscribe","params":{}})") +
                 masked(R"({"jsonrpc":"2.0","id":3,"method":"ping"})"));
    const auto sync = parse(client);
    check(sync["id"] == 2 && sync["result"].toObject() == unavailable && parse(client)["id"] == 3,
          "sync reply envelope or order");
    check(result("system.lockState") == QJsonObject{{"locked",false},{"supported",true},{"sessionStateKnown",true}}, "unlocked state");
    supported = false;
    check(result("clipboard.subscribe") == unavailable, "unknown lock state allowed sync");
    check(result("system.lockState") == QJsonObject{{"locked",false},{"supported",false},{"sessionStateKnown",false}}, "unsupported state");
    queryError = "query failed";
    check(result("clipboard.subscribe") == unavailable, "lock query failure allowed sync");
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
    upgrade(scoped);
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
    upgrade(revoked);
    check(call(revoked,"ping").contains("result"), "renewed lease ping");
    state({{"cert",QString::fromLatin1(clientPem)},{"aurora_tailnet_scope",QString(64, QLatin1Char('c'))}});
    check(call(revoked,"ping")["error"].toObject()["code"] == -32001, "lease followed reassigned scope");
    state({{"cert",QString::fromLatin1(clientPem)},{"aurora_tailnet_scope",QString(64, QLatin1Char('b'))}});
    QSslSocket cleared;
    configure(cleared, "other");
    until([&]{ return cleared.isEncrypted(); }, "clear fixture handshake");
    upgrade(cleared);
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
        upgrade(peer);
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
        upgrade(slow);
        slow.write(masked("{}").left(1));
        until([&]{ return slow.state() == QAbstractSocket::UnconnectedState; }, "partial request timeout");
        QSslSocket idle;
        configure(idle, "other", limited.serverPort());
        until([&]{ return idle.isEncrypted(); }, "idle fixture handshake");
        upgrade(idle);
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
        until([&]{ return large.isEncrypted(); }, "large frame handshake");
        upgrade(large);
        // The frame header alone must be enough to reject an oversized message.
        large.write(masked(QByteArray(4 * 1024 * 1024 + 1, ' ')).left(14));
        until([&]{ return large.state() == QAbstractSocket::UnconnectedState; }, "oversized frame stayed open");
    }
    const QByteArray ping = R"({"jsonrpc":"2.0","method":"ping","id":1})";
    {
        QSslSocket raw;
        configure(raw,"other");
        until([&]{return raw.isEncrypted();},"raw TLS fixture");
        raw.write(ping + '\n');
        until([&]{return raw.state() == QAbstractSocket::UnconnectedState;},"accepted raw JSON RPC");
        check(raw.readAll().isEmpty(),"raw RPC returned data");
    }
    for (const auto &message : QList<QByteArray>{"{bad}","[]","{}",R"({"jsonrpc":"2.0","method":"ping","id":"\q"})",
                                                R"({"jsonrpc":"2.0","method":"ping","id":1.})", QByteArray("\xff"),ping + '\n'}) {
        QSslSocket bad;
        configure(bad, "other");
        until([&]{ return bad.isEncrypted(); }, "paired handshake");
        upgrade(bad);
        bad.write(masked(message) + masked(ping));
        check(parse(bad).contains("error"), "malformed request");
        until([&]{ return bad.state() == QAbstractSocket::UnconnectedState; }, "bad frame stayed open");
        check(!bad.bytesAvailable(), "processed frame after error");
    }
}
}

int main(int argc, char **argv)
{
    const bool webTests = argc == 3 && QByteArray(argv[2]) == "websocket";
    std::unique_ptr<QCoreApplication> app;
    if (webTests) app = std::make_unique<QGuiApplication>(argc,argv);
    else app = std::make_unique<QCoreApplication>(argc,argv);
    try {
        check(argc == 2 || argc == 3, "TLS fixture path required");
#if QT_VERSION >= QT_VERSION_CHECK(6, 1, 0)
        if (argc == 3 && !webTests) check(QSslSocket::setActiveBackend(QString::fromLatin1(argv[2])), "TLS backend unavailable");
#endif
        run(QDir(QString::fromLocal8Bit(argv[1])), webTests);
    } catch (const std::exception &e) {
        fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    return 0;
}
