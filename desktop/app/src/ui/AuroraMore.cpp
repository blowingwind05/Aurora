// SPDX-License-Identifier: GPL-3.0-only
#include "AuroraMore.h"
#include "aurora_session.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

#include <array>
#include <optional>

namespace {

constexpr int responseLimit = 1024 * 1024;
constexpr int timeoutMs = 8000;
const auto networkError = QStringLiteral("无法连接 GitHub，请检查网络后重试。");
const auto feedbackEmail = QStringLiteral("blowingwind05@mail.ustc.edu.cn");
const auto repository = QStringLiteral("https://github.com/blowingwind05/Aurora");

const QHash<QString, QUrl> &projectLinks()
{
    static const QHash<QString, QUrl> links{
        {QStringLiteral("source"), QUrl(repository)},
        {QStringLiteral("help"), QUrl(repository + QStringLiteral("#开始使用"))},
        {QStringLiteral("mail"), QUrl(QStringLiteral("mailto:") + feedbackEmail)},
        {QStringLiteral("issues"), QUrl(repository + QStringLiteral("/issues/new/choose"))},
        {QStringLiteral("author"), QUrl(QStringLiteral("https://github.com/blowingwind05"))},
        {QStringLiteral("license"), QUrl(repository + QStringLiteral("/blob/main/LICENSE"))},
        {QStringLiteral("moonlight"), QUrl(QStringLiteral("https://github.com/moonlight-stream/moonlight-qt"))},
        {QStringLiteral("sunshine"), QUrl(QStringLiteral("https://github.com/SunshineStream/Sunshine"))},
        {QStringLiteral("tailscale"), QUrl(QStringLiteral("https://github.com/tailscale/tailscale"))}
    };
    return links;
}

using Version = std::array<int32_t, 4>;

std::optional<Version> parseVersion(const QString &text)
{
    const auto bytes = text.toUtf8();
    Version version;
    if (!aurora_version_parse(bytes.constData(), bytes.size(), false, version.data()))
        return std::nullopt;
    return version;
}

QString displayVersion(const Version &version)
{
    auto text = QStringLiteral("%1.%2.%3").arg(version[0]).arg(version[1]).arg(version[2]);
    if (version[3] > 0)
        text += QStringLiteral(".%1").arg(version[3]);
    return text;
}

QString releaseMessage(const QByteArray &body, const Version &current)
{
    const auto document = QJsonDocument::fromJson(body);
    if (document.isNull()) {
        // QJsonDocument only accepts objects and arrays at the root.
        const auto wrapped = QJsonDocument::fromJson('[' + body + ']');
        if (!wrapped.isArray() || wrapped.array().size() != 1)
            return QStringLiteral("无法读取 GitHub 的版本信息。");
    }

    const auto info = document.object();
    const auto flag = [](const QJsonValue &value) { return value.isBool() ? int(value.toBool()) : -1; };
    const auto tag = info.value(QStringLiteral("tag_name"));
    const auto bytes = tag.toString().toUtf8();
    Version latest;
    switch (aurora_update_release(current.data(), flag(info.value(QStringLiteral("draft"))),
            flag(info.value(QStringLiteral("prerelease"))), tag.isString() ? bytes.constData() : nullptr,
            bytes.size(), latest.data())) {
    case AURORA_UPDATE_INVALID_TAG:
        return QStringLiteral("无法识别 GitHub 的正式版本号。");
    case AURORA_UPDATE_AVAILABLE:
        return QStringLiteral("发现新版本 %1。").arg(displayVersion(latest));
    case AURORA_UPDATE_CURRENT:
        return QStringLiteral("当前已是最新版本");
    case AURORA_UPDATE_AHEAD:
        return QStringLiteral("当前版本高于已发布的正式版本 %1。").arg(displayVersion(latest));
    default:
        return QStringLiteral("GitHub 未返回可用的正式版本。");
    }
}

} // namespace

AuroraMore::AuroraMore(QNetworkAccessManager &network, OpenUrl openUrl)
    : network(network), openUrl(openUrl)
{
    deadline.setSingleShot(true);
    deadline.setTimerType(Qt::PreciseTimer);
    connect(&deadline, &QTimer::timeout, this, [this] {
        finish(QStringLiteral("检查更新超时，请重试。"));
    });
}

void AuroraMore::setApplicationVersion(const QString &version)
{
    if (hasSnapshot && currentVersion == version)
        return;
    currentVersion = version;
    hasSnapshot = true;
    emit versionLabelChanged();
}

QString AuroraMore::versionLabel() const
{
    if (!hasSnapshot)
        return {};
    const auto version = parseVersion(currentVersion);
    return version ? QStringLiteral("版本 %1").arg(displayVersion(*version)) : QStringLiteral("版本未知");
}

QString AuroraMore::feedbackAddress() const
{
    return feedbackEmail;
}

void AuroraMore::request(const QString &action)
{
    if (action == QStringLiteral("checkUpdates")) {
        checkUpdates();
        return;
    }

    const auto &links = projectLinks();
    const auto target = links.constFind(action);
    if (target != links.cend() && !openUrl(target.value())) {
        emit notice(action == QStringLiteral("mail")
            ? QStringLiteral("无法打开系统邮件应用。") : QStringLiteral("无法打开链接。"));
    }
}

void AuroraMore::checkUpdates()
{
    if (checking() || !hasSnapshot)
        return;
    if (nativeUpdateCheck && nativeUpdateCheck())
        return;
    updateInProgress = true;
    emit checkingChanged();
    const auto version = parseVersion(currentVersion);
    if (!version)
        return finish(QStringLiteral("无法读取当前版本。"));

    QNetworkRequest request(QUrl(QStringLiteral("https://api.github.com/repos/blowingwind05/Aurora/releases/latest")));
    const auto userAgent = QStringLiteral("Aurora/%1.%2.%3.%4")
        .arg((*version)[0]).arg((*version)[1]).arg((*version)[2]).arg((*version)[3]);
    request.setRawHeader("User-Agent", userAgent.toLatin1());
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
    request.setRawHeader("Accept-Encoding", "identity");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);

    activeReply = network.get(request);
    activeReply->setReadBufferSize(responseLimit + 1);
    connect(activeReply, &QNetworkReply::metaDataChanged, this, [this] {
        if (activeReply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > responseLimit)
            finish(networkError);
    });
    connect(activeReply, &QIODevice::readyRead, this, [this] {
        if (!readResponse())
            finish(networkError);
    });
    connect(activeReply, &QNetworkReply::finished, this, &AuroraMore::replyFinished);
    deadline.start(timeoutMs);
}

bool AuroraMore::readResponse()
{
    response += activeReply->read(responseLimit + 1 - response.size());
    return response.size() <= responseLimit;
}

void AuroraMore::replyFinished()
{
    const int status = activeReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (!readResponse() || status == 0)
        return finish(networkError);
    if (status == 404)
        return finish(QStringLiteral("GitHub 未返回可用的正式版本（HTTP 404）。"));
    if (status < 200 || status >= 300)
        return finish(QStringLiteral("无法检查更新。GitHub 返回 HTTP %1。").arg(status));
    if (activeReply->error() != QNetworkReply::NoError)
        return finish(networkError);

    const auto version = parseVersion(currentVersion);
    finish(version ? releaseMessage(response, *version) : QStringLiteral("无法读取当前版本。"));
}

void AuroraMore::finish(const QString &message)
{
    deadline.stop();
    if (activeReply) {
        auto reply = activeReply;
        activeReply = nullptr;
        disconnect(reply, nullptr, this, nullptr);
        if (reply->isRunning())
            reply->abort();
        reply->deleteLater();
    }
    response.clear();
    updateInProgress = false;
    emit checkingChanged();
    emit notice(message);
}
