// SPDX-License-Identifier: GPL-3.0-only
#include "WallpaperClient.h"

#include "StreamIdentity.h"
#include "../../platform/DirectHttp.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QSslError>
#include <QSslSocket>
#include <QTemporaryFile>
#include <QUrl>
#include <QUuid>
#include <QThread>
#include <QTimer>

#include <utility>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <cstdio>
#include <sys/stat.h>
#endif

namespace Aurora::Wallpaper {
namespace {

constexpr int TimeoutMs = 5000;

QString localDataDirectory(const QString &path)
{
    const auto normalized = QDir::fromNativeSeparators(path);
    if (normalized.contains(QChar::Null))
        return {};
#ifdef Q_OS_WIN
    if (normalized.size() < 3 || normalized.mid(1, 2) != QLatin1String(":/"))
        return {};
    const auto drive = normalized.at(0).toUpper();
    if (drive < QLatin1Char('A') || drive > QLatin1Char('Z'))
        return {};
#else
    if (!normalized.startsWith(QLatin1Char('/')) || normalized.startsWith(QLatin1String("//")))
        return {};
#endif
    return QDir::cleanPath(normalized);
}

QString digest(const QByteArray &bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toUpper());
}

bool redirected(const QFileInfo &entry)
{
#ifdef Q_OS_WIN
    return entry.isSymLink() || entry.isJunction();
#else
    return entry.isSymLink();
#endif
}

bool usableDirectory(const QString &path)
{
    const QFileInfo entry(path);
    return entry.isDir() && !redirected(entry);
}

bool usableEntry(const QString &dataDirectory, const QString &path)
{
    const QFileInfo entry(path);
    return !path.isEmpty() && usableDirectory(dataDirectory) && usableDirectory(entry.absolutePath()) &&
        entry.isFile() && !redirected(entry) && entry.size() > 0 && entry.size() <= MaxPreviewBytes;
}

bool prepareCacheDirectory(const QString &dataDirectory, const QString &cacheDirectory)
{
    if (redirected(QFileInfo(dataDirectory)) || !QDir().mkpath(dataDirectory) ||
        !usableDirectory(dataDirectory) || redirected(QFileInfo(cacheDirectory))) {
        return false;
    }
#ifdef Q_OS_WIN
    QDir().mkdir(cacheDirectory);
#else
    // Keep new preview directories private. An existing legacy directory keeps its permissions.
    ::mkdir(QFile::encodeName(cacheDirectory).constData(), S_IRWXU);
#endif
    return usableDirectory(cacheDirectory);
}

bool safeDestination(const QString &path)
{
    const QFileInfo entry(path);
    return !redirected(entry) && (!entry.exists() || entry.isFile());
}

bool replaceFile(const QString &temporary, const QString &path)
{
#ifdef Q_OS_WIN
    const auto from = QDir::toNativeSeparators(temporary);
    const auto to = QDir::toNativeSeparators(path);
    return MoveFileExW(reinterpret_cast<LPCWSTR>(from.utf16()), reinterpret_cast<LPCWSTR>(to.utf16()),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return std::rename(QFile::encodeName(temporary).constData(), QFile::encodeName(path).constData()) == 0;
#endif
}

bool savePreview(const QString &dataDirectory, const QString &path, const QByteArray &jpeg,
                 const QDeadlineTimer &deadline)
{
    const auto directory = QFileInfo(path).absolutePath();
    if (!prepareCacheDirectory(dataDirectory, directory) || !safeDestination(path))
        return false;

    QString temporary;
    {
        QTemporaryFile file(path + QStringLiteral(".XXXXXX"));
        if (!file.open() || file.write(jpeg) != jpeg.size() || !file.flush())
            return false;
        temporary = file.fileName();
        file.setAutoRemove(false);
    }

    // Replace the exact cache entry without opening an existing file or following a file link.
    if (!deadline.hasExpired() && usableDirectory(dataDirectory) && usableDirectory(directory)
        && safeDestination(path) && replaceFile(temporary, path)) {
        return true;
    }
    QFile::remove(temporary);
    return false;
}

bool validJpeg(const QByteArray &bytes)
{
    if (bytes.isEmpty() || bytes.size() > MaxPreviewBytes)
        return false;

    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer, "jpeg");
    reader.setAutoDetectImageFormat(false);
    const auto size = reader.size();
    return aurora_wallpaper_valid(reinterpret_cast<const uint8_t *>(bytes.constData()), bytes.size(),
                                  size.width(), size.height()) && !reader.read().isNull();
}

bool matchesDevice(const Discovery::Device &device, const Stream::Route &route)
{
    const auto &address = route.address;
    if (route.hostId.trimmed().isEmpty() || route.hostId.size() > 128 || route.hostId.contains(QChar::Null)
        || address.isNull() || !address.scopeId().isEmpty() || address.isMulticast() || address.isBroadcast()
        || address == QHostAddress::AnyIPv4 || address == QHostAddress::AnyIPv6 || address == QHostAddress::Any)
        return false;
    if (route.viaEmbeddedTailnet) {
        // The GameStream lease reserves loopback ports base - 5 through base + 21.
        if (address.protocol() != QAbstractSocket::IPv4Protocol || address != QHostAddress::LocalHost
            || route.port <= 5 || route.port > 65535 - 21)
            return false;
    } else if (route.port != Discovery::BundledSunshinePort) {
        return false;
    }

    for (const auto *candidate : {&device.lan, &device.tailnet}) {
        if (!*candidate)
            continue;
        const auto &host = **candidate;
        if (host.viaEmbeddedTailnet == route.viaEmbeddedTailnet && Discovery::sameHostIdentity(host.id, route.hostId)
            && (route.viaEmbeddedTailnet || (host.endpoint.address == route.address && host.endpoint.port == route.port))) {
            return true;
        }
    }
    return false;
}

} // namespace

QByteArray cachedRevision(const QString &directory, const QString &path)
{
    const auto root = localDataDirectory(directory);
    if (root.isEmpty() || QFileInfo(path).absolutePath() != QDir(root).filePath(QStringLiteral("Wallpapers"))
        || !usableEntry(root, path))
        return {};

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const auto bytes = file.read(MaxPreviewBytes + 1);
    return bytes.isEmpty() || bytes.size() > MaxPreviewBytes || file.error() != QFileDevice::NoError
        ? QByteArray() : QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

QString previewCachePath(const QString &dataDirectory, const Discovery::Device &device,
                         const Discovery::NetworkSnapshot *network)
{
    const auto root = localDataDirectory(dataDirectory);
    if (root.isEmpty() || device.id.isEmpty())
        return {};

    auto identity = device.id;
    if (device.tailnetVisible) {
        if (!network || !network->isAuthenticated())
            return {};
        identity = QStringLiteral("tailnet:%1:%2:%3").arg(QString::number(network->owner), network->localId, device.id);
    }
    return QDir(root).filePath(QStringLiteral("Wallpapers/") + digest(identity.toUtf8()) + QStringLiteral(".jpg"));
}

QString existingPreviewPath(const QString &dataDirectory, const Discovery::Device &device,
                            const Discovery::NetworkSnapshot *network)
{
    const auto path = previewCachePath(dataDirectory, device, network);
    return usableEntry(localDataDirectory(dataDirectory), path) ? path : QString();
}

struct PreviewClient::Attempt : QObject
{
    Attempt(PreviewClient *owner, quint64 requestId, QString cachePath)
        : QObject(owner), id(requestId), path(std::move(cachePath))
    {
        timer.setSingleShot(true);
        timer.setTimerType(Qt::PreciseTimer);
    }

    ~Attempt() override
    {
        if (reply)
            disconnect(reply, nullptr, this, nullptr);
    }

    bool sessionGrant = false;
    const quint64 id;
    const QString path;
    QDeadlineTimer deadline{TimeoutMs, Qt::PreciseTimer};
    QTimer timer;
    // Never reuse a TLS connection across hosts, pins or relay leases.
    DirectNetwork::DirectHttp transport;
    QNetworkAccessManager network;
    QPointer<QNetworkReply> reply;
    QUrl url;
    QByteArray pin;
    QByteArray revision;
    bool authenticated = false;
    QByteArray output;
    QMetaObject::Connection leaseClosed;

    bool verifiedPeer() const
    {
        return reply->url() == url
            && reply->sslConfiguration().peerCertificate().digest(QCryptographicHash::Sha256) == pin;
    }
};

PreviewClient::PreviewClient(QString dataDirectory, QString streamProgram, QObject *parent)
    : QObject(parent), dataDirectory_(localDataDirectory(dataDirectory)), streamProgram_(std::move(streamProgram))
{
}

quint64 PreviewClient::setContext(quint64 epoch, bool enabled)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (epoch == epoch_ && enabled == enabled_)
        return enabled ? authorization_ : 0;

    epoch_ = epoch;
    enabled_ = enabled;
    const auto authorization = ++authorization_;
    if (active_)
        complete(active_, FetchResult::Cancelled);
    return enabled ? authorization : 0;
}

quint64 PreviewClient::start(const Discovery::Device &device, const Discovery::NetworkSnapshot *network,
                             const FetchRequest &request)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (!enabled_ || request.authorization != authorization_ || active_
        || !matchesDevice(device, request.pinnedRoute)
        || (request.pinnedRoute.viaEmbeddedTailnet && !request.routeLifetime)
        || (request.routeLifetime && request.routeLifetime->thread() != thread())) {
        return 0;
    }

    const auto path = previewCachePath(dataDirectory_, device, network);
    if (path.isEmpty())
        return 0;

    const auto id = ++nextRequest_;
    auto *attempt = new Attempt(this, id, path);
    active_ = attempt;
    attempt->sessionGrant = request.sessionGrant && request.routeLifetime && request.pinnedRoute.certificateSha256.size() == 32;
    if (request.routeLifetime) {
        attempt->leaseClosed = connect(request.routeLifetime, &QObject::destroyed, this, [this, attempt] {
            complete(attempt, FetchResult::Cancelled);
        });
    }

    connect(&attempt->timer, &QTimer::timeout, this, [this, attempt] { complete(attempt, FetchResult::TimedOut); });
    attempt->timer.start(TimeoutMs);
    QTimer::singleShot(0, attempt, [this, attempt, route = request.pinnedRoute] { launch(attempt, route); });
    return id;
}

void PreviewClient::cancel(quint64 request)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (active_ && active_->id == request)
        complete(active_, FetchResult::Cancelled);
}

void PreviewClient::launch(Attempt *attempt, const Stream::Route &route)
{
    if (active_ != attempt)
        return;

    auto tls = Stream::readControllerIdentity(streamProgram_);
    attempt->pin = Stream::readPin(streamProgram_, route.hostId);
    if (attempt->sessionGrant && attempt->pin.isEmpty())
        attempt->pin = route.certificateSha256;
    if (!tls || attempt->pin.size() != 32
        || (!route.certificateSha256.isEmpty() && route.certificateSha256 != attempt->pin)) {
        complete(attempt, FetchResult::Unavailable);
        return;
    }

    attempt->revision = cachedRevision(dataDirectory_, attempt->path);
    char query[AURORA_WALLPAPER_QUERY_SIZE];
    if (!aurora_wallpaper_query(attempt->revision.toUpper().constData(), query, sizeof(query))) {
        complete(attempt, FetchResult::Unavailable);
        return;
    }
    auto &url = attempt->url;
    url.setScheme(QStringLiteral("https"));
    url.setHost(route.address.toString());
    url.setPort(route.port - 5);
    url.setPath(QStringLiteral("/aurora-wallpaper"));
    url.setQuery(QStringLiteral("uniqueid=0123456789ABCDEF&uuid=%1&%2")
                     .arg(QString::fromLatin1(QUuid::createUuid().toRfc4122().toHex()), QString::fromLatin1(query)));

    tls->setProtocol(QSsl::TlsV1_2OrLater);
    tls->setPeerVerifyMode(QSslSocket::VerifyPeer);
    tls->setCaCertificates({});
    tls->setSessionTicket({});
    tls->setSslOption(QSsl::SslOptionDisableSessionSharing, true);
    tls->setSslOption(QSsl::SslOptionDisableSessionPersistence, true);
    tls->setSslOption(QSsl::SslOptionDisableSessionTickets, true);
    QNetworkRequest request(url);
    request.setSslConfiguration(*tls);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    request.setRawHeader("Accept-Encoding", "identity");
    request.setRawHeader("Connection", "close");
    attempt->network.setProxy(QNetworkProxy::NoProxy);
    if (attempt->deadline.hasExpired()) {
        complete(attempt, FetchResult::TimedOut);
        return;
    }
    attempt->timer.start(qMin<int>(AURORA_WALLPAPER_TIMEOUT_MS, int(attempt->deadline.remainingTime())));
    if (!attempt->transport.prepare(request)) {
        complete(attempt, FetchResult::Unavailable);
        return;
    }
    attempt->url = request.url();
    auto *reply = attempt->network.get(request);
    attempt->reply = reply;
    reply->setReadBufferSize(MaxPreviewBytes + 1);
    connect(reply, &QNetworkReply::sslErrors, attempt, [this, attempt](const QList<QSslError> &errors) {
        if (attempt->verifiedPeer())
            attempt->reply->ignoreSslErrors(errors);
        else
            complete(attempt, FetchResult::Unavailable);
    });
    connect(reply, &QNetworkReply::encrypted, attempt, [this, attempt] {
        // Check even a CA-valid peer before Qt sends any HTTP data.
        attempt->authenticated = attempt->verifiedPeer();
        if (!attempt->authenticated)
            complete(attempt, FetchResult::Unavailable);
    });
    connect(reply, &QNetworkReply::metaDataChanged, attempt, [this, attempt] {
        if (attempt->reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > MaxPreviewBytes)
            complete(attempt, FetchResult::InvalidResponse);
    });
    connect(reply, &QIODevice::readyRead, attempt, [this, attempt] { collect(attempt); });
    connect(reply, &QNetworkReply::finished, attempt, [this, attempt] { responseFinished(attempt); });
}

bool PreviewClient::collect(Attempt *attempt)
{
    if (active_ != attempt)
        return false;
    const auto remaining = MaxPreviewBytes - attempt->output.size();
    if (attempt->reply->bytesAvailable() > remaining) {
        complete(attempt, FetchResult::InvalidResponse);
        return false;
    }
    if (attempt->reply->bytesAvailable())
        attempt->output += attempt->reply->read(remaining);
    return true;
}

void PreviewClient::responseFinished(Attempt *attempt)
{
    if (!collect(attempt))
        return;
    if (attempt->deadline.hasExpired()) {
        complete(attempt, FetchResult::TimedOut);
        return;
    }
    const auto *reply = attempt->reply.data();
    const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (reply->error() != QNetworkReply::NoError || !attempt->authenticated || !attempt->verifiedPeer()
        || (status != 200 && status != 204)) {
        complete(attempt, FetchResult::Unavailable);
        return;
    }

    const auto &jpeg = attempt->output;
    const auto length = reply->header(QNetworkRequest::ContentLengthHeader);
    if (length.isValid() && length.toLongLong() != jpeg.size()) {
        complete(attempt, FetchResult::InvalidResponse);
        return;
    }
    if (status == 204) {
        const bool unchanged = jpeg.isEmpty() && !attempt->revision.isEmpty()
            && cachedRevision(dataDirectory_, attempt->path) == attempt->revision;
        complete(attempt, unchanged ? FetchResult::Unchanged : FetchResult::InvalidResponse);
        return;
    }
    if (reply->rawHeader("Content-Type") != "image/jpeg" || !validJpeg(jpeg)) {
        complete(attempt, FetchResult::InvalidResponse);
        return;
    }
    if (attempt->deadline.hasExpired()) {
        complete(attempt, FetchResult::TimedOut);
        return;
    }
    const bool saved = savePreview(dataDirectory_, attempt->path, jpeg, attempt->deadline);
    if (saved)
        complete(attempt, FetchResult::Updated);
    else
        complete(attempt, attempt->deadline.hasExpired() ? FetchResult::TimedOut : FetchResult::CacheWriteFailed);
}

void PreviewClient::complete(Attempt *attempt, FetchResult result)
{
    if (active_ != attempt)
        return;
    active_ = nullptr;
    disconnect(attempt->leaseClosed);
    attempt->timer.stop();
    if (auto *reply = attempt->reply.data()) {
        disconnect(reply, nullptr, attempt, nullptr);
        if (reply->isRunning())
            reply->abort();
    }
    attempt->deleteLater();
    emit finished(attempt->id, result);
}

} // namespace Aurora::Wallpaper
