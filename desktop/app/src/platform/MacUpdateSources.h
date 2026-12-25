// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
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

// Only a reachability/format check. Sparkle fetches the selected HTTPS feed
// itself and verifies the signed archive before extraction.
inline bool usable(const QByteArray &xml, const QString &arch, bool cnb)
{
    if (xml.size() > maxFeed || (arch != "arm64" && arch != "x64"))
        return false;
    const QString base = cnb ? "https://cnb.cool/Aurora_CNB/Aurora/-/releases/download/"
                             : "https://github.com/blowingwind05/Aurora/releases/download/";
    const QString ns = "http://www.andymatuschak.org/xml-namespaces/sparkle";
    static const QRegularExpression semver(R"(\A[0-9]+\.[0-9]+\.[0-9]+\z)");
    QXmlStreamReader reader(xml);
    QString version, path;
    bool item = false, full = false, delta = false;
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
            QByteArray::fromBase64(signature, QByteArray::AbortOnBase64DecodingErrors).size() != 64 ||
            (!from.isEmpty() && !semver.match(from).hasMatch()))
            return false;
        const auto prefix = base + "v" + version + "/Aurora-";
        const auto suffix = version + "-macOS-" + arch;
        if (from.isEmpty()) {
            if (full || path != "/rss/channel/item/enclosure" ||
                (url != prefix + suffix + ".dmg" && url != prefix + suffix + ".zip"))
                return false;
            full = true;
        } else {
            if (delta || path != "/rss/channel/item/deltas/enclosure" ||
                url != prefix + from + "-to-" + suffix + ".delta")
                return false;
            delta = true;
        }
    }
    return item && full && !reader.hasError();
}

inline QNetworkReply *requestFeed(QNetworkAccessManager &network, const QString &arch, bool cnb)
{
    const auto source = feed(arch, cnb);
    QNetworkRequest request{QUrl(source)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::UserVerifiedRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setMaximumRedirectsAllowed(4);
    auto *reply = network.get(request);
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
        callback(url);
    }

public:
    FeedSelection(QNetworkAccessManager &network, const QString &arch,
                  std::function<void(QString)> callback, int timeoutMs)
        : QObject(&network), done(std::move(callback))
    {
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
                       std::function<void(QString)> done, int timeoutMs = selectionTimeoutMs)
{
    new FeedSelection(network, arch, std::move(done), timeoutMs);
}
} // namespace MacUpdate
