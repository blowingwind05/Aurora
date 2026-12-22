// SPDX-License-Identifier: GPL-3.0-only
#include "WindowsClipboardPipeClient.h"

#include "ClipboardEndpoint.h"
#include <QGuiApplication>
#include <QImage>
#include <QRandomGenerator>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QThread>
#include <QUuid>
#include <windows.h>

using namespace Aurora::Host;

namespace {
void require(bool condition, const char *message)
{
    if (!condition)
        qFatal("%s", message);
}

template<typename Predicate>
void await(Predicate predicate, const char *message)
{
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 7000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        QThread::msleep(1);
    }
    require(predicate(), message);
}

class PipeFixture {
public:
    QString name = QStringLiteral("AuroraClipboardTest-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    QLocalServer server;
    std::unique_ptr<QLocalSocket> peer;

    PipeFixture() { require(server.listen(name), "Cannot create test pipe"); }

    void accept()
    {
        await([&] { return server.hasPendingConnections(); }, "Client did not connect");
        peer.reset(server.nextPendingConnection());
    }

    QJsonObject reply(int id)
    {
        await([&] { return peer->canReadLine(); }, "Missing clipboard response");
        const auto response = QJsonDocument::fromJson(peer->readLine()).object();
        require(response.value("id").toInt() == id && response.value("ok").isBool(), "Invalid response envelope");
        return response;
    }

    QJsonObject request(QJsonObject request)
    {
        peer->write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
        return reply(request.value("id").toInt());
    }
};

void stopPromptly(WindowsClipboardPipeClient &client)
{
    QElapsedTimer timer;
    timer.start();
    client.stop();
    require(timer.elapsed() < 500, "Stopping the clipboard client blocked");
}

bool systemAccount()
{
    HANDLE token = nullptr;
    require(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token), "Cannot query fixture token");
    alignas(TOKEN_USER) BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD size = 0;
    require(GetTokenInformation(token, TokenUser, user, sizeof(user), &size), "Cannot identify fixture token");
    CloseHandle(token);
    return IsWellKnownSid(reinterpret_cast<TOKEN_USER *>(user)->User.Sid, WinLocalSystemSid);
}
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    PipeFixture pipe;
    bool concealed = false;
    int reads = 0, writes = 0;
    QString clipboard;
    CompanionPlatform platform;
    bool screenLocked = true;
    int imageWrites = 0;
    qint64 revision = 1;
    auto imageBoard = std::make_unique<QMimeData>();
    platform.clipboardEndpoint = [&] {
        return std::make_shared<Aurora::ClipboardEndpoint>(Aurora::ClipboardAccess{
            [&] { return revision; }, [&] { return imageBoard.get(); },
            [&](QMimeData *value) { ++imageWrites; ++revision; imageBoard.reset(value); },
            [](const QMimeData *) { return false; }, {}});
    };
    platform.lockState = [&](bool &locked, bool &supported) {
        locked = screenLocked;
        supported = true;
        return QString{};
    };
    platform.readClipboard = [&](QString &out) {
        require(QThread::currentThread() == app.thread(), "Clipboard read on wrong thread");
        ++reads;
        return readClipboardText(out, [&](const QString &name) {
            return concealed && name == QLatin1String("ExcludeClipboardContentFromMonitorProcessing");
        }, [&](QString &text) { text = clipboard; return QString{}; });
    };
    platform.writeClipboard = [&](const QString &text) {
        require(QThread::currentThread() == app.thread(), "Clipboard write on wrong thread");
        clipboard = text;
        ++writes;
        return QString{};
    };

    if (!systemAccount()) {
        WindowsClipboardPipeClient strict(pipe.name, platform, false);
        strict.start();
        pipe.accept();
        pipe.peer->write("{\"id\":1,\"method\":\"clipboard.get\"}\n");
        await([&] { return pipe.peer->state() == QLocalSocket::UnconnectedState; }, "Non-SYSTEM server was trusted");
        require(reads == 0 && writes == 0 && pipe.peer->bytesAvailable() == 0, "Untrusted pipe received clipboard data");
        stopPromptly(strict);
        pipe.peer.reset();
    }

    WindowsClipboardPipeClient client(pipe.name, platform, true);
    client.start();
    pipe.accept();
    const auto text = QString::fromUtf8("one\n\"two\" \xe9\x9b\xaa");
    const QJsonObject get{{"id", 1}, {"method", "clipboard.get"}};
    QJsonObject sync{{"id", 4}, {"method", "clipboard.sync"}, {"params", QJsonObject{{"scope", "peer"}}}};
    require(!pipe.request(sync)["ok"].toBool(), "Peer parameters supplied a service scope");
    sync.insert("scope", "123");
    const auto blocked = pipe.request(sync);
    require(blocked["ok"].toBool() && blocked["result"].toObject() == QJsonObject{{"ok", false}},
            "Locked sync response lost its endpoint envelope");
    // A single pipe exchange carries a full PNG, including embedded newlines.
    screenLocked = false;
    sync.insert("binary", true);
    sync.insert("length", 0);
    sync.insert("params", QJsonObject{});
    require(pipe.request(sync)["result"].toObject()["ok"].toBool(), "No binary session");
    QImage photo(1200, 900, QImage::Format_RGBA8888);
    QRandomGenerator random(771);
    for (int y=0; y<photo.height(); ++y)
        random.fillRange(reinterpret_cast<quint32 *>(photo.scanLine(y)), photo.width());
    imageBoard = std::make_unique<QMimeData>();
    imageBoard->setImageData(photo);
    ++revision;
    QJsonObject offer;
    for (int i=0; i<100 && offer.isEmpty(); ++i) {
        offer = pipe.request(sync)["result"].toObject()["offer"].toObject();
        if (offer.isEmpty()) QThread::msleep(10);
    }
    require(offer["size"].toInt() > 3*1024*1024 && !offer.contains("inline"), "Expected PNG metadata only");
    sync.insert("params",QJsonObject{{"pull",offer["id"]}});
    const auto download = pipe.request(sync);
    const int size = download["length"].toInt();
    require(size == offer["size"].toInt() && !download["result"].toObject()["chunk"].toObject().contains("data"),
            "PNG was split or embedded in JSON");
    await([&]{ return pipe.peer->bytesAvailable() >= size; }, "No PNG body");
    const auto bytes = pipe.peer->read(size);
    require(QImage::fromData(bytes).convertToFormat(photo.format())==photo, "Incorrect PNG");
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    offer.insert("id",id);
    sync.insert("params",QJsonObject{{"offer",offer}});
    require(pipe.request(sync)["result"].toObject()["pull"]==id, "No upload request");
    sync.insert("params",QJsonObject{{"chunk",QJsonObject{{"id",id},{"offset",0}}}});
    sync.insert("length",size);
    pipe.peer->write(QJsonDocument(sync).toJson(QJsonDocument::Compact)+'\n'+bytes.left(71));
    pipe.peer->write(bytes.mid(71));
    auto uploaded = pipe.reply(4);
    require(uploaded["length"].toInt(-1)==0 && uploaded["result"].toObject()["applied"]==id,
            "Binary upload not acknowledged");
    require(imageWrites==1 && imageBoard->imageData().value<QImage>().convertToFormat(photo.format())==photo,
            "Binary upload changed image");
    screenLocked = true;
    require(pipe.request({{"id", 5}, {"method", "clipboard.close"}, {"scope", "123"}})["ok"].toBool(),
            "Pipe scope teardown failed");
    const QJsonObject set{{"id", 2}, {"method", "clipboard.set"}, {"text", text}};
    const auto frame = QJsonDocument(set).toJson(QJsonDocument::Compact);
    pipe.peer->write(frame.left(6));
    pipe.peer->flush();
    pipe.peer->write(frame.mid(6) + '\n' + QJsonDocument(get).toJson(QJsonDocument::Compact) + '\n');
    require(pipe.reply(2).value("ok").toBool() && writes == 1, "Fragmented set failed");
    const auto result = pipe.reply(1);
    require(result.value("ok").toBool() && result.value("text").toString() == text, "Clipboard round-trip failed");

    concealed = true;
    const auto hidden = pipe.request(get);
    require(hidden.value("ok").toBool() && hidden.value("text").isString() && hidden.value("text").toString().isEmpty(),
            "Concealed clipboard exposed");
    concealed = false;
    clipboard = QString(CompanionChunkLimit / 2 + 1, QChar(0x00e9));
    require(!pipe.request(get).value("ok").toBool(), "Oversized UTF-8 read accepted");
    auto large = set;
    large.insert("text", clipboard);
    const auto rejected = pipe.request(large);
    require(!rejected.value("ok").toBool() && !rejected.value("error").toString().isEmpty() && writes == 1,
            "Oversized UTF-8 write accepted");
    large.insert("text", QString(CompanionChunkLimit, QLatin1Char('x')));
    require(pipe.request(large).value("ok").toBool() && pipe.request(get).value("text").toString() == clipboard,
            "Boundary-sized clipboard failed");

    pipe.peer.reset();
    pipe.server.close();
    require(pipe.server.listen(pipe.name), "Cannot restart fixture server");
    pipe.accept();
    require(pipe.request(set).value("ok").toBool(), "Client failed to reconnect");
    pipe.peer->write(QByteArray(Aurora::Host::ClipboardFrameLimit, 'x'));
    await([&] { return pipe.peer->state() == QLocalSocket::UnconnectedState; }, "Unterminated oversized frame accepted");
    pipe.accept();
    // Hold the GUI event loop while a complete request is waiting for clipboard dispatch.
    const auto readsBeforeStop = reads;
    pipe.peer->write("{\"id\":3,\"method\":\"clipboard.get\"}\n");
    pipe.peer->flush();
    QThread::msleep(50);
    stopPromptly(client);
    QCoreApplication::processEvents();
    require(reads == readsBeforeStop, "Stopped request accessed the clipboard");
    pipe.peer.reset();
    pipe.server.close();
    client.start();
    QThread::msleep(40);
    stopPromptly(client);
    return 0;
}
