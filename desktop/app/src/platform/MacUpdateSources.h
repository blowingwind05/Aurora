// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QXmlStreamReader>
#include <functional>
#include <utility>

namespace MacUpdate {
constexpr int maxFeed = 256 * 1024;

inline QString feed(const QString &arch, bool cnb)
{
    const QString base = cnb ? "https://cnb.cool/Aurora_CNB/Aurora/-/git/raw/main/updates/"
                             : "https://raw.githubusercontent.com/blowingwind05/Aurora/main/updates/";
    return base + "macos-" + arch + ".xml";
}

inline bool trustedRedirect(const QUrl &url, bool cnb)
{
    if (!url.isValid() || url.scheme() != "https" || url.authority() != url.host())
        return false;
    return cnb ? url.host() == "cnb.cool" || url.host() == "asset.cnb.cool"
               : url.host() == "raw.githubusercontent.com";
}

inline QString releaseBase(bool cnb)
{
    return cnb ? "https://cnb.cool/Aurora_CNB/Aurora/-/releases/download/"
               : "https://github.com/blowingwind05/Aurora/releases/download/";
}

using Report = std::function<void(const char *, const char *, const char *, qint64, const char *, qint64)>;
inline const char *source(bool cnb) { return cnb ? "cnb" : "github"; }
inline const char *stage(bool delta) { return delta ? "delta" : "full"; }

// Only a reachability/format check. Sparkle fetches the selected HTTPS feed
// itself and verifies the signed archive before extraction.
inline bool usable(const QByteArray &xml, const QString &arch, bool cnb)
{
    if (xml.size() > maxFeed || (arch != "arm64" && arch != "x64"))
        return false;
    const QString base = releaseBase(cnb);
    const QString ns = "http://www.andymatuschak.org/xml-namespaces/sparkle";
    static const QRegularExpression semver(R"(\A[0-9]+\.[0-9]+\.[0-9]+\z)");
    QXmlStreamReader reader(xml);
    QString version, path;
    bool item = false, full = false;
    QSet<QString> baselines;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isDTD() || reader.isEntityReference())
            return false;
        if (reader.isEndElement()) {
            path.truncate(path.lastIndexOf('/'));
            continue;
        }
        if (!reader.isStartElement())
            continue;
        if (reader.name().toString() == "version" && reader.namespaceUri().toString() == ns) {
            if (!version.isEmpty() || path != "/rss/channel/item")
                return false;
            version = reader.readElementText();
            if (!semver.match(version).hasMatch())
                return false;
            continue;
        }
        const auto name = reader.name().toString();
        path += "/" + name;
        if (name == "item") {
            if (item || path != "/rss/channel/item")
                return false;
            item = true;
        }
        if (name == "deltas" && reader.namespaceUri().toString() != ns)
            return false;
        if (name != "enclosure")
            continue;
        if (!reader.namespaceUri().isEmpty())
            return false;
        const auto attrs = reader.attributes();
        const auto url = attrs.value("url").toString();
        const auto from = attrs.value(ns, "deltaFrom").toString();
        const auto length = attrs.value("length").toLongLong();
        const auto signature = attrs.value(ns, "edSignature").toLatin1();
        if (version.isEmpty() || length <= 0 || length > 1024LL * 1024 * 1024 ||
            QByteArray::fromBase64(signature, QByteArray::AbortOnBase64DecodingErrors).size() != 64)
            return false;
        const auto prefix = base + "v" + version + "/Aurora-";
        const auto suffix = version + "-macOS-" + arch;
        if (!attrs.hasAttribute(ns, "deltaFrom")) {
            if (full || path != "/rss/channel/item/enclosure" ||
                (url != prefix + suffix + ".dmg" && url != prefix + suffix + ".zip"))
                return false;
            full = true;
        } else {
            if (!semver.match(from).hasMatch() || baselines.size() >= 3 || baselines.contains(from) ||
                path != "/rss/channel/item/deltas/enclosure" ||
                url != prefix + from + "-to-" + suffix + ".delta")
                return false;
            baselines.insert(from);
        }
    }
    return item && full && !reader.hasError();
}

inline QNetworkRequest publicRequest(const QString &source)
{
    QNetworkRequest request{QUrl(source)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::UserVerifiedRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setMaximumRedirectsAllowed(4);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    return request;
}

inline QNetworkReply *requestFeed(QNetworkAccessManager &network, const QString &arch, bool cnb)
{
    auto *reply = network.get(publicRequest(feed(arch, cnb)));
    reply->setReadBufferSize(maxFeed + 1);
    QObject::connect(reply, &QNetworkReply::redirected, reply, [reply, cnb](const QUrl &url) {
        if (trustedRedirect(url, cnb))
            reply->redirectAllowed();
        else
            reply->abort();
    });
    QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > maxFeed)
            reply->abort();
    });
    return reply;
}

// Both feeds share the previous 3 s + 6 s selection budget.
constexpr int selectionTimeoutMs = 9000;

class FeedSelection final : public QObject {
    Report report;
    QElapsedTimer clock;
    QList<QNetworkReply *> pending;
    std::function<void(QString)> done;

    void finish(const QString &url)
    {
        // abort() can synchronously emit finished, including on timeout.
        auto callback = std::exchange(done, {});
        deleteLater();
        for (auto *reply : std::as_const(pending)) {
            reply->disconnect(this);
            reply->abort();
            reply->deleteLater();
        }
        if (report)
            report("manifest", url.isEmpty() ? "none" : source(url.startsWith("https://cnb.cool/")),
                   url.isEmpty() ? "failed" : "selected", clock.elapsed(), url.isEmpty() ? "unavailable" : "valid", -1);
        callback(url);
    }

public:
    FeedSelection(QNetworkAccessManager &network, const QString &arch,
                  std::function<void(QString)> callback, int timeoutMs, Report logger)
        : QObject(&network), report(std::move(logger)), done(std::move(callback))
    {
        clock.start();
        QTimer::singleShot(timeoutMs, Qt::PreciseTimer, this, [this] {
            if (done)
                finish({});
        });
        for (bool cnb : {false, true}) {
            auto *reply = requestFeed(network, arch, cnb);
            pending.append(reply);
            connect(reply, &QNetworkReply::finished, this, [this, reply, arch, cnb] {
                if (!done || !pending.removeOne(reply))
                    return;
                reply->deleteLater();
                if (reply->error() == QNetworkReply::NoError &&
                    reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 &&
                    trustedRedirect(reply->url(), cnb) && usable(reply->read(maxFeed + 1), arch, cnb))
                    finish(feed(arch, cnb));
                else if (pending.isEmpty())
                    finish({});
            });
        }
    }
};

inline void selectFeed(QNetworkAccessManager &network, const QString &arch,
                       std::function<void(QString)> done, int timeoutMs = selectionTimeoutMs, Report logger = {})
{
    new FeedSelection(network, arch, std::move(done), timeoutMs, std::move(logger));
}

// Use the item Sparkle actually offered. Its delta eligibility checks include
// the installed Sparkle executable and locales, not just CFBundleVersion.
struct Package {
    QString path;
    qint64 length = 0;
    bool delta = false;
    bool cnb = false;
    QString url(bool mirror) const { return releaseBase(mirror) + path; }
    explicit operator bool() const { return !path.isEmpty(); }
};

inline Package package(const QString &url, const QString &arch, const QString &version,
                       const QString &installed, quint64 length, bool delta)
{
    static const QRegularExpression semver(R"(\A[0-9]+\.[0-9]+\.[0-9]+\z)");
    if (!length || length > 1024ULL * 1024 * 1024 || (arch != "arm64" && arch != "x64") ||
        !semver.match(version).hasMatch() || (delta && !semver.match(installed).hasMatch()))
        return {};
    const QString stem = "v" + version + "/Aurora-" + (delta ? installed + "-to-" : QString())
                         + version + "-macOS-" + arch;
    const bool cnb = url.startsWith(releaseBase(true));
    const QString path = stem + (delta ? ".delta" : url.endsWith(".zip") ? ".zip" : ".dmg");
    if (url != releaseBase(cnb) + path)
        return {};
    return {path, qint64(length), delta, cnb};
}

// One Sparkle check may attempt a delta and then a full package. Keep the
// first route per check so both packages switch sides on the single retry.
struct DownloadPlan {
    Package offered;
    Package active;
    bool firstCNB = false;
    bool retrying = false;
    bool pending = false;
    QElapsedTimer total; // Spans Sparkle fallback and the approved retry, excluding the offer dialog.

    bool cnb() const { return active && offered.delta && !active.delta ? !firstCNB : firstCNB; }

    bool begin(const Package &next)
    {
        if (!next || !offered)
            return false;
        const bool fallback = active.delta && !next.delta &&
                              active.path.section('/', 0, 0) == next.path.section('/', 0, 0);
        if (!fallback && (next.path != offered.path || next.length != offered.length))
            return false;
        if (!total.isValid()) total.start();
        active = next;
        return true;
    }

    bool failed(const Package &item, bool transport, bool consent)
    {
        return pending = transport && consent && !retrying && active && !active.delta &&
                         item.path == active.path && item.length == active.length;
    }

    bool retry()
    {
        if (!std::exchange(pending, false))
            return false;
        firstCNB = !firstCNB;
        active = {};
        retrying = true;
        return true;
    }
};

inline bool trustedAsset(const QUrl &url, bool cnb)
{
    if (!url.isValid() || url.scheme() != "https" || url.authority() != url.host())
        return false;
    return cnb ? trustedRedirect(url, true)
               : url.host() == "github.com" || url.host() == "release-assets.githubusercontent.com" ||
                 url.host() == "objects.githubusercontent.com";
}

constexpr int prefixSize = 64 * 1024;

class PackageRace final : public QObject {
    Report report;
    QElapsedTimer clock;
    QList<QNetworkReply *> pending;
    std::function<void(bool)> done;
    Package target;

    void finish(bool cnb, const char *reason)
    {
        if (!done)
            return;
        auto callback = std::exchange(done, {});
        for (auto *reply : std::as_const(pending)) {
            reply->disconnect(this);
            if (!reply->isFinished())
                reply->abort();
            reply->deleteLater();
        }
        pending.clear();
        deleteLater();
        if (!reason)
            return;
        if (report)
            report(stage(target.delta), source(cnb), "selected", clock.elapsed(), reason, -1);
        callback(cnb);
    }

public:
    void cancel() { finish(false, nullptr); }

    PackageRace(QNetworkAccessManager &network, const Package &item, std::function<void(bool)> callback,
                int timeoutMs = 4500, Report logger = {})
        : QObject(&network), report(std::move(logger)), done(std::move(callback)), target(item)
    {
        clock.start();
        QTimer::singleShot(timeoutMs, Qt::PreciseTimer, this, [this] { finish(target.cnb, "timeout"); });
        const int count = int(qMin<qint64>(item.length, prefixSize));
        const QByteArray range = "0-" + QByteArray::number(count - 1);
        const QByteArray expected = "bytes " + range + "/" + QByteArray::number(item.length);
        for (bool cnb : {false, true}) {
            auto request = publicRequest(item.url(cnb));
            request.setRawHeader("Range", "bytes=" + range);
            request.setRawHeader("Accept-Encoding", "identity");
            auto *reply = network.get(request);
            pending.append(reply);
            reply->setReadBufferSize(count + 1);
            connect(reply, &QNetworkReply::redirected, this, [reply, cnb](const QUrl &url) {
                if (trustedAsset(url, cnb))
                    reply->redirectAllowed();
                else
                    reply->abort();
            });
            auto inspect = [this, reply, cnb, count, expected](bool ended) {
                if (!done || !pending.contains(reply))
                    return;
                const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                const auto encoding = reply->rawHeader("Content-Encoding").toLower();
                const auto type = reply->rawHeader("Content-Type").toLower();
                const auto size = reply->rawHeader("Content-Length");
                const bool valid = trustedAsset(reply->url(), cnb) &&
                    reply->error() == QNetworkReply::NoError && (encoding.isEmpty() || encoding == "identity") &&
                    !type.startsWith("text/") && !type.contains("json") && !type.contains("xml") &&
                    ((status == 206 && reply->rawHeader("Content-Range") == expected &&
                      (size.isEmpty() || size.toLongLong() == count)) ||
                     (status == 200 && size.toLongLong() == target.length && !reply->hasRawHeader("Content-Range")));
                if (valid && reply->bytesAvailable() >= count) {
                    finish(cnb, status == 206 ? "range" : "bounded-200");
                    return;
                }
                if (valid && !ended)
                    return;
                if (report)
                    report(stage(target.delta), source(cnb), "rejected", clock.elapsed(),
                           reply->error() != QNetworkReply::NoError ? "network" : valid ? "short" : "response", -1);
                pending.removeOne(reply);
                reply->disconnect(this);
                if (!ended && !reply->isFinished())
                    reply->abort();
                reply->deleteLater();
                if (pending.isEmpty())
                    finish(target.cnb, "no-valid-prefix");
            };
            connect(reply, &QNetworkReply::readyRead, this, [inspect] { inspect(false); });
            connect(reply, &QNetworkReply::finished, this, [inspect] { inspect(true); });
        }
    }
};
} // namespace MacUpdate
