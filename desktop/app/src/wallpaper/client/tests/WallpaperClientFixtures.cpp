// SPDX-License-Identifier: GPL-3.0-only
#include "WallpaperClient.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QNetworkProxy>
#include <QSettings>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QUrl>
#include <QUrlQuery>
#include <QThread>

#include <cstdio>
#include <memory>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

using namespace Aurora;
using namespace Aurora::Wallpaper;

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "Check failed at line %d: %s\n", __LINE__, #test); return false; \
} } while (false)

namespace {

const QString HostId = QStringLiteral("2706b864-5702-482e-a17b-34ebdb7db967");
const QHostAddress DirectAddress(QStringLiteral("192.0.2.8"));
const QHostAddress TailnetAddress(QStringLiteral("100.65.12.10"));

QByteArray image(const char *format, int width = 64, int height = 32, QRgb color = qRgb(18, 84, 137))
{
    QImage frame(width, height, QImage::Format_RGB32);
    frame.fill(color);
    QByteArray encoded;
    QBuffer output(&encoded);
    output.open(QIODevice::WriteOnly);
    return frame.save(&output, format) ? encoded : QByteArray{};
}

QByteArray atLimit(const QByteArray &jpeg, int size)
{
    // Add legal JPEG comment segments after SOI to exercise the exact protocol byte limits.
    const int maxComment = 65530;
    QByteArray padded = jpeg.left(2);
    int remaining = size - jpeg.size();
    while (remaining > 0) {
        const auto segment = remaining > maxComment ? qMin(maxComment, remaining - 4) : remaining;
        const auto length = segment - 2;
        padded += "\xff\xfe";
        padded += char(length >> 8);
        padded += char(length & 0xff);
        padded += QByteArray(segment - 4, 'A');
        remaining -= segment;
    }
    return padded + jpeg.mid(2);
}

QByteArray revision(const QByteArray &bytes)
{
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toUpper();
}

bool writeFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

template <typename Predicate>
bool waitUntil(Predicate ready, int timeoutMs = 4000)
{
    QElapsedTimer clock;
    clock.start();
    while (!ready() && clock.elapsed() < timeoutMs) {
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QThread::msleep(4);
    }
    return ready();
}

class Fixture : public QTcpServer
{
public:
    explicit Fixture(const QString &certificates, bool direct = false)
        : tls(certificates), client(dataPath(), data.filePath("AuroraStream.exe"))
    {
        setProxy(QNetworkProxy::NoProxy);
        do {
            close();
            if (!listen(QHostAddress::LocalHost, direct ? 48984 : 0))
                return;
        } while (serverPort() > 65535 - 26);
        if (!data.isValid() || !writeFile(data.filePath("portable.dat"), {}))
            qFatal("Cannot create portable profile");
#ifdef Q_OS_MACOS
        settingsPath = data.filePath("moonlight-stream.com/Moonlight.ini");
#else
        settingsPath = data.filePath("Moonlight Game Streaming Project/Moonlight.ini");
#endif
        QSettings settings(settingsPath, QSettings::IniFormat);
        settings.setValue("certificate", pem("other-cert.pem"));
        settings.setValue("key", pem("other-key.pem"));
        settings.setValue("hosts/size", 1);
        settings.setValue("hosts/1/uuid", HostId);
        settings.setValue("hosts/1/srvcert", pem("pinned-cert.pem"));
        settings.sync();
        if (settings.status() != QSettings::NoError)
            qFatal("Cannot save portable profile");
        device.id = QStringLiteral("lan:72db403b5c29410292caa2f146b23a70");
        device.lan.emplace();
        device.lan->endpoint = {DirectAddress, Discovery::BundledSunshinePort};
        device.lan->id = HostId;
        request.pinnedRoute = {DirectAddress, Discovery::BundledSunshinePort, HostId, false};
        if (direct) {
            device.lan->endpoint.address = QHostAddress::LocalHost;
            request.pinnedRoute.address = QHostAddress::LocalHost;
        } else {
            device.tailnet.emplace();
            device.tailnet->endpoint = {TailnetAddress, Discovery::BundledSunshinePort};
            device.tailnet->id = HostId;
            device.tailnet->viaEmbeddedTailnet = true;
            request.pinnedRoute = {QHostAddress::LocalHost, serverPort() + 5, HostId, true};
            request.routeLifetime = this;
        }
        QObject::connect(&client, &PreviewClient::finished, &client, [this](quint64 id, FetchResult result) {
            results.append({id, result});
        });
        request.authorization = client.setContext(1, true);
    }

    QString dataPath() const { return data.filePath(QStringLiteral("Aurora")); }
    QString cachePath(const Discovery::NetworkSnapshot *network = nullptr) const
    {
        return previewCachePath(dataPath(), device, network);
    }

    QByteArray pem(const QString &name) const { return readFile(tls.filePath(name)); }

    bool reply(const QByteArray &body, const QByteArray &expected, const QByteArray &mode = {})
    {
        requested = false;
        expectedRevision = expected;
        hold = mode == "hold";
        QByteArray status = "200 OK";
        if (mode == "unchanged") status = "204 No Content";
        if (mode == "fail") status = "403 Forbidden";
        if (mode == "redirect") status = "302 Found\r\nLocation: /other";
        response = "HTTP/1.1 " + status + "\r\nConnection: close\r\n";
        response += mode == "mime" ? "Content-Type: text/plain\r\n" : "Content-Type: image/jpeg\r\n";
        if (mode != "overflow")
            response += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
        response += "\r\n" + body;
        return isListening();
    }

    void incomingConnection(qintptr descriptor) override
    {
        auto *socket = new QSslSocket(this);
        if (!socket->setSocketDescriptor(descriptor))
            qFatal("Cannot accept connection");
        socket->setLocalCertificate(QSslCertificate(pem("pinned-cert.pem")));
        socket->setPrivateKey(QSslKey(pem("pinned-key.pem"), QSsl::Rsa));
        socket->setPeerVerifyMode(QSslSocket::QueryPeer);
        connect(socket, &QSslSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QSslSocket::readyRead, this, [this, socket, input = QByteArray()]() mutable {
            input += socket->readAll();
            if (!input.contains("\r\n\r\n"))
                return;
            const auto line = input.left(input.indexOf("\r\n")).split(' ');
            const QUrl url = QUrl::fromEncoded(line.value(1));
            const QUrlQuery query(url);
            if (!socket->isEncrypted() || socket->peerCertificate() != QSslCertificate(pem("other-cert.pem"))
                || line.value(0) != "GET" || url.path() != "/aurora-wallpaper"
                || !query.hasQueryItem("revision") || query.queryItemValue("revision").toLatin1() != expectedRevision)
                qFatal("Unexpected HTTPS request or controller identity");
            requested = true;
            if (!removePath.isEmpty())
                QFile::remove(removePath);
            if (!hold) {
                socket->write(response);
                socket->disconnectFromHost();
            }
        });
        socket->startServerEncryption();
    }

    bool received(quint64 id, FetchResult result, int timeoutMs = 4000)
    {
        return id && waitUntil([this, id] { return !results.isEmpty() && results.last().first == id; }, timeoutMs)
            && results.last().second == result;
    }

    QDir tls;
    QString settingsPath;
    QByteArray expectedRevision;
    QByteArray response;
    QString removePath;
    bool requested = false;
    bool hold = false;
    QTemporaryDir data;
    PreviewClient client;
    Discovery::Device device;
    FetchRequest request;
    QList<QPair<quint64, FetchResult>> results;
};

bool cache(const QString &certificates)
{
    Fixture test(certificates);
    CHECK(test.data.isValid());
    const auto lanPath = test.cachePath();
    CHECK(QFileInfo(lanPath).fileName() == "C463B1A5377EC27A87C09590C31F38FC904592594648D8B83EA70A07FBF639B1.jpg");

    // Merged tailnet IDs keep their account-scoped filenames even when using a LAN route.
    test.device.tailnetVisible = true;
    test.device.id = QString::fromStdU16String(u"n\u0153ud-\u8bbe\u5907");
    Discovery::NetworkSnapshot network{TailnetAddress, 42, QStringLiteral("node-local"), {}};
    const auto path = test.cachePath(&network);
    CHECK(QFileInfo(path).fileName() == "2459AD8D77AD0A36B566711BB1810071443FE771158354C3A63A47BE5E1EACD1.jpg");
    CHECK(test.cachePath().isEmpty());
    CHECK(existingPreviewPath(test.dataPath(), test.device, &network).isEmpty());
    auto otherAccount = network;
    ++otherAccount.owner;
    CHECK(test.cachePath(&otherAccount) != path);
    otherAccount = network;
    otherAccount.localId = QStringLiteral("other-node");
    CHECK(test.cachePath(&otherAccount) != path);

    const auto legacy = image("jpeg");
    CHECK(!legacy.isEmpty());
    CHECK(QDir().mkpath(QFileInfo(path).absolutePath()));
    CHECK(writeFile(path, legacy));
    const auto modified = QFileInfo(path).lastModified();
    CHECK(existingPreviewPath(test.dataPath(), test.device, &network) == path);
    CHECK(existingPreviewPath(test.dataPath(), test.device, &otherAccount).isEmpty());
    CHECK(cachedRevision(test.dataPath(), path) == revision(legacy).toLower());
    PreviewSchedule previews;
    CHECK(previews.matches(test.dataPath(), path, revision(legacy).left(16).toLower()));
    CHECK(!previews.matches(test.dataPath(), path, "1111111111111111"));
    CHECK(!previews.matches(test.dataPath(), path, {}));
    CHECK(test.reply({}, revision(legacy), "unchanged"));
    CHECK(test.received(test.client.start(test.device, &network, test.request), FetchResult::Unchanged));
    CHECK(readFile(path) == legacy && QFileInfo(path).lastModified() == modified);

    const auto updated = image("jpeg", MaxPreviewEdge, 32, qRgb(31, 92, 170));
    CHECK(!updated.isEmpty() && updated != legacy);
    CHECK(test.reply(updated, revision(legacy)));
    CHECK(test.received(test.client.start(test.device, &network, test.request), FetchResult::Updated));
    CHECK(readFile(path) == updated);
    CHECK(!QFile::exists(lanPath));

    // A 204 cannot validate a cache file removed while the GET was in flight.
    test.removePath = path;
    CHECK(test.reply({}, revision(updated), "unchanged"));
    CHECK(test.received(test.client.start(test.device, &network, test.request), FetchResult::InvalidResponse));
    CHECK(!QFile::exists(path));
    return true;
}

bool protocol(const QString &certificates)
{
    Fixture test(certificates);
    const auto jpeg = image("jpeg");
    CHECK(!jpeg.isEmpty());
    const auto limit = atLimit(jpeg, MaxPreviewBytes);
    CHECK(limit.size() == MaxPreviewBytes);
    CHECK(test.reply(limit, ""));
    CHECK(test.received(test.client.start(test.device, nullptr, test.request), FetchResult::Updated));
    CHECK(readFile(test.cachePath()) == limit);

    const auto rev = revision(limit);
    const auto invalid = {
        QByteArray{},
        QByteArray("not a jpeg\n"),
        image("png"),
        image("jpeg", MaxPreviewEdge + 1),
        jpeg.chopped(2),
        (jpeg.left(2) + QByteArray("\xff\xd9", 2)),
        atLimit(jpeg, MaxPreviewBytes + 1)
    };
    for (const auto &output : invalid) {
        CHECK(test.reply(output, rev));
        CHECK(test.received(test.client.start(test.device, nullptr, test.request), FetchResult::InvalidResponse));
        CHECK(readFile(test.cachePath()) == limit);
    }
    CHECK(test.reply(atLimit(jpeg, MaxPreviewBytes + 1), rev, "overflow"));
    CHECK(test.received(test.client.start(test.device, nullptr, test.request), FetchResult::InvalidResponse));
    CHECK(test.reply(jpeg, rev, "mime"));
    CHECK(test.received(test.client.start(test.device, nullptr, test.request), FetchResult::InvalidResponse));
    CHECK(test.reply(jpeg, rev, "redirect"));
    CHECK(test.received(test.client.start(test.device, nullptr, test.request), FetchResult::Unavailable));
    CHECK(test.reply(jpeg, rev, "fail"));
    CHECK(test.received(test.client.start(test.device, nullptr, test.request), FetchResult::Unavailable));
    CHECK(readFile(test.cachePath()) == limit);
    return true;
}

bool storage(const QString &certificates)
{
    Fixture test(certificates);
    const auto path = test.cachePath();
    const auto directory = QFileInfo(path).absolutePath();
    const auto jpeg = image("jpeg");
    CHECK(!jpeg.isEmpty());

    // A failed fetch must leave an empty profile untouched.
    CHECK(test.reply({}, "", "unchanged"));
    CHECK(test.received(test.client.start(test.device, nullptr, test.request), FetchResult::InvalidResponse));
    CHECK(!QFileInfo::exists(test.dataPath()));

    CHECK(QDir().mkpath(path));
    CHECK(test.reply(jpeg, ""));
    CHECK(test.received(test.client.start(test.device, nullptr, test.request), FetchResult::CacheWriteFailed));
    CHECK(QFileInfo(path).isDir());
    CHECK(QDir(directory).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).size() == 1);
    CHECK(QDir().rmdir(path));

    const QByteArray oversized(MaxPreviewBytes + 1, 'A');
    CHECK(writeFile(path, oversized));
    CHECK(cachedRevision(test.dataPath(), path).isEmpty());
    CHECK(existingPreviewPath(test.dataPath(), test.device).isEmpty());
    CHECK(test.reply(jpeg, ""));
    CHECK(test.received(test.client.start(test.device, nullptr, test.request), FetchResult::Updated));
    CHECK(readFile(path) == jpeg);

#ifdef Q_OS_WIN
    const auto replacement = image("jpeg", 32, 64);
    CHECK(!replacement.isEmpty() && test.reply(replacement, revision(jpeg)));
    const auto nativePath = QDir::toNativeSeparators(path);
    const auto held = CreateFileW(reinterpret_cast<LPCWSTR>(nativePath.utf16()), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE);
    const bool replaceBlocked = test.received(test.client.start(test.device, nullptr, test.request),
                                               FetchResult::CacheWriteFailed);
    CloseHandle(held);
    CHECK(replaceBlocked);
    CHECK(readFile(path) == jpeg);
    CHECK(QDir(directory).entryList(QDir::Files).size() == 1);
#endif

#ifdef Q_OS_UNIX
    const auto outside = test.data.filePath(QStringLiteral("outside"));
    CHECK(writeFile(outside, "untouched"));
    CHECK(QFile::remove(path));
    CHECK(QFile::link(outside, path));
    CHECK(existingPreviewPath(test.dataPath(), test.device).isEmpty());
    CHECK(test.reply(jpeg, ""));
    CHECK(test.received(test.client.start(test.device, nullptr, test.request), FetchResult::CacheWriteFailed));
    CHECK(QFileInfo(path).isSymLink() && readFile(outside) == "untouched");
    CHECK(QFile::remove(path));
    CHECK(QDir().rmdir(directory));

    const auto redirected = test.data.filePath(QStringLiteral("redirected"));
    CHECK(QDir().mkdir(redirected));
    CHECK(QFile::link(redirected, directory));
    CHECK(test.reply(jpeg, ""));
    CHECK(test.received(test.client.start(test.device, nullptr, test.request), FetchResult::CacheWriteFailed));
    CHECK(QDir(redirected).isEmpty());
#endif
    return true;
}

bool authorization(const QString &certificates)
{
    Fixture test(certificates);
    const auto jpeg = image("jpeg");
    CHECK(!jpeg.isEmpty());
    CHECK(test.reply(jpeg, ""));

    auto wrongRoute = test.request;
    wrongRoute.pinnedRoute.hostId = "unexpected-host";
    CHECK(!test.client.start(test.device, nullptr, wrongRoute));
    wrongRoute = test.request;
    wrongRoute.pinnedRoute.address = TailnetAddress;
    CHECK(!test.client.start(test.device, nullptr, wrongRoute));

    wrongRoute = test.request;
    wrongRoute.pinnedRoute.port = 5;
    CHECK(!test.client.start(test.device, nullptr, wrongRoute));
    wrongRoute.pinnedRoute.port = 65535 - 20;
    CHECK(!test.client.start(test.device, nullptr, wrongRoute));
    wrongRoute.pinnedRoute = {DirectAddress, 48984, HostId, false};
    test.device.lan->endpoint.port = 48984;
    CHECK(!test.client.start(test.device, nullptr, wrongRoute));
    test.device.lan->endpoint.port = Discovery::BundledSunshinePort;

    const auto queued = test.client.start(test.device, nullptr, test.request);
    CHECK(queued && !test.client.start(test.device, nullptr, test.request));
    CHECK(!test.client.setContext(1, false));
    CHECK(test.received(queued, FetchResult::Cancelled));
    const auto newAuthorization = test.client.setContext(1, true);
    CHECK(!test.client.start(test.device, nullptr, test.request));
    CHECK(!waitUntil([&test] { return test.requested; }, 150));
    CHECK(!QFileInfo::exists(test.dataPath()));

    test.request.authorization = newAuthorization;
    const auto path = test.cachePath();
    CHECK(QDir().mkpath(QFileInfo(path).absolutePath()));
    const auto cached = image("jpeg", 32, 64);
    CHECK(!cached.isEmpty() && writeFile(path, cached));
    CHECK(test.reply(jpeg, revision(cached), "hold"));
    const auto running = test.client.start(test.device, nullptr, test.request);
    CHECK(running && waitUntil([&test] { return test.requested; }));
    test.client.setContext(2, false);
    CHECK(test.received(running, FetchResult::Cancelled));
    CHECK(!waitUntil([&test, &path, &cached] { return test.results.size() != 2 || readFile(path) != cached; }, 150));
    CHECK(QDir(QFileInfo(path).absolutePath()).entryList(QDir::Files) == QStringList{QFileInfo(path).fileName()});

    test.request.authorization = test.client.setContext(2, true);
    test.request.routeLifetime.clear();
    CHECK(!test.client.start(test.device, nullptr, test.request));
    auto lease = std::make_unique<QObject>();
    test.request.routeLifetime = lease.get();
    CHECK(test.reply(jpeg, revision(cached), "hold"));
    const auto relay = test.client.start(test.device, nullptr, test.request);
    CHECK(relay && waitUntil([&test] { return test.requested; }));
    lease.reset();
    CHECK(test.received(relay, FetchResult::Cancelled));
    CHECK(!waitUntil([&test, &path, &cached] { return test.results.size() != 3 || readFile(path) != cached; }, 150));

    lease = std::make_unique<QObject>();
    test.request.routeLifetime = lease.get();
    CHECK(test.reply(jpeg, revision(cached)));
    CHECK(test.received(test.client.start(test.device, nullptr, test.request), FetchResult::Updated));
    CHECK(readFile(path) == jpeg);

    CHECK(test.reply({}, revision(jpeg), "unchanged"));
    const auto pending = test.client.start(test.device, nullptr, test.request);
    CHECK(pending);
    CHECK(test.client.setContext(3, true) != test.request.authorization);
    CHECK(test.received(pending, FetchResult::Cancelled));
    CHECK(!test.client.start(test.device, nullptr, test.request));
    CHECK(!waitUntil([&test] { return test.requested; }, 150));
    return true;
}

bool timeout(const QString &certificates)
{
    Fixture test(certificates);
    CHECK(test.reply({}, "", "hold"));
    const auto id = test.client.start(test.device, nullptr, test.request);
    CHECK(test.received(id, FetchResult::TimedOut, 6500));
    CHECK(test.requested);
    CHECK(!QFileInfo::exists(test.dataPath()));
    CHECK(test.reply(image("jpeg"), ""));
    CHECK(test.received(test.client.start(test.device, nullptr, test.request), FetchResult::Updated));
    return true;
}

bool trust(const QString &certificates)
{
    Fixture test(certificates);
    CHECK(test.reply(image("jpeg"), ""));
    QSettings settings(test.settingsPath, QSettings::IniFormat);
    for (const auto &pin : {test.pem("other-cert.pem"), QByteArray{}}) {
        settings.setValue("hosts/1/srvcert", pin);
        settings.sync();
        CHECK(test.received(test.client.start(test.device, nullptr, test.request), FetchResult::Unavailable));
        CHECK(!test.requested);
    }
    auto granted = test.request;
    granted.pinnedRoute.certificateSha256 = QSslCertificate(test.pem("pinned-cert.pem")).digest(QCryptographicHash::Sha256);
    CHECK(test.received(test.client.start(test.device, nullptr, granted), FetchResult::Unavailable));
    CHECK(!test.requested);
    granted.sessionGrant = true;
    settings.setValue("hosts/1/srvcert", test.pem("other-cert.pem"));
    settings.sync();
    CHECK(test.received(test.client.start(test.device, nullptr, granted), FetchResult::Unavailable));
    CHECK(!test.requested);
    settings.remove("hosts/1/srvcert");
    settings.sync();
    CHECK(test.received(test.client.start(test.device, nullptr, granted), FetchResult::Updated));
    CHECK(test.requested && QFile::remove(test.cachePath()));
    CHECK(test.reply(image("jpeg"), ""));
    settings.setValue("hosts/1/srvcert", test.pem("pinned-cert.pem"));
    settings.remove("key");
    settings.sync();
    CHECK(test.received(test.client.start(test.device, nullptr, test.request), FetchResult::Unavailable));
    CHECK(!test.requested && !QFileInfo::exists(test.cachePath()));
    return true;
}

bool refresh(const QString &certificates)
{
    PreviewSchedule schedule;
    schedule.started("tagged", 0, "0123456789abcdef");
    CHECK(schedule.due("tagged", "0123456789abcdef") == 120000);
    CHECK(schedule.due("tagged", "1111111111111111") == 0);
    schedule.cancel("tagged");
    CHECK(schedule.due("tagged") == 0);
    CHECK(schedule.due("a") == 0);
    schedule.started("cold", 100, "0123456789abcdef", true);
    CHECK(schedule.due("cold") == 15100);
    schedule.succeeded("cold");
    CHECK(schedule.due("cold") == 120100);
    schedule.started("a", 150);
    schedule.expire(15150);
    CHECK(schedule.due("a") == 120150);
    CHECK(schedule.due("b") == 0);
    schedule.started("b", 30000);
    schedule.expire(120149);
    CHECK(schedule.due("a") == 120150);
    schedule.expire(120150);
    CHECK(schedule.due("a") == 0 && schedule.due("b") == 150000);
    schedule.expire(600000);
    CHECK(schedule.due("b") == 0);

    Fixture test(certificates);
    CHECK(test.reply(image("JPEG"), ""));
    const auto first = test.client.start(test.device, nullptr, test.request);
    CHECK(first);
    CHECK(!test.client.start(test.device, nullptr, test.request));
    CHECK(!test.client.setContext(8, false));
    CHECK(test.received(first, FetchResult::Cancelled));
    test.request.authorization = test.client.setContext(8, true);
    const auto retry = test.client.start(test.device, nullptr, test.request);
    CHECK(retry && retry != first);
    test.client.cancel(first);
    CHECK(test.received(retry, FetchResult::Updated));
    return true;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() != 3)
        return 2;
    if (Stream::currentPlatform() == Stream::RuntimePlatform::Unsupported)
        return 77;

    const auto name = args.at(1);
    const auto certificates = args.at(2);
    if (name == "direct") {
        Fixture test(certificates, true);
        if (!test.isListening()) return 77; // Local Sunshine may own 48984.
        if (!test.reply(image("jpeg"), "")) return 1;
        return test.received(test.client.start(test.device, nullptr, test.request), FetchResult::Updated) ? 0 : 1;
    }
    if (name == "trust")
        return trust(certificates) ? 0 : 1;
    if (name == "cache")
        return cache(certificates) ? 0 : 1;
    if (name == "protocol")
        return protocol(certificates) ? 0 : 1;
    if (name == "storage")
        return storage(certificates) ? 0 : 1;
    if (name == "authorization")
        return authorization(certificates) ? 0 : 1;
    if (name == "timeout")
        return timeout(certificates) ? 0 : 1;
    if (name == "refresh")
        return refresh(certificates) ? 0 : 1;
    return 2;
}
