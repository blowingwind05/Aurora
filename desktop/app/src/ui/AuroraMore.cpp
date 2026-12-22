// SPDX-License-Identifier: GPL-3.0-only
#include "AuroraMore.h"
#include "../desktop/DesktopLog.h"
#include "aurora_session.h"

#include <QHash>
#include <QDir>
#include <QRegularExpression>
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

QString releaseMessage(const QByteArray &body, const Version &current, QString &next, bool &upToDate)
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
        next = displayVersion(latest);
        return {};
    case AURORA_UPDATE_CURRENT:
        upToDate = true;
        return QStringLiteral("当前已是最新版本");
    case AURORA_UPDATE_AHEAD:
        upToDate = true;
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
        if (progress >= 0) return failedDownload(QStringLiteral("下载更新超时，请重试。"));
        finish(QStringLiteral("检查更新超时，请重试。"));
    });
}

AuroraMore::~AuroraMore()
{
    clearReply();
    file.close();
}

void AuroraMore::nativeUpdateAvailable()
{
    nativeAvailable = true;
    emit updateChanged();
}

void AuroraMore::watchSessions(std::function<bool()> probe)
{
    sessionProbe = std::move(probe);
    connect(&idle, &QTimer::timeout, this, &AuroraMore::refreshBusy);
    idle.setInterval(1500);
}

void AuroraMore::refreshBusy()
{
    const bool active = sessionProbe && sessionProbe();
    if (active != busy) {
        busy = active;
        emit updateChanged();
    }
    if (!busy && progress == 101)
        handoff();
}

void AuroraMore::startChecks(const QByteArray &retryFullDigest, int initialDelayMs)
{
    retryDigest = retryFullDigest;
    connect(&periodic, &QTimer::timeout, this, [this] { checkUpdates(false); });
    periodic.start(6 * 60 * 60 * 1000);
    QTimer::singleShot(retryDigest.isEmpty() ? initialDelayMs : 0, this, [this] { checkUpdates(false); });
}

void AuroraMore::download(bool delta)
{
    usePatch = delta;
    const Package &package = delta ? patch : full;
    progress = 0;
    emit updateChanged();
    staging = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/Aurora-update-XXXXXX"));
    if (!staging->isValid())
        return failedDownload(QStringLiteral("无法创建更新目录。"));
    file.setFileName(staging->filePath(QStringLiteral("AuroraSetup.exe")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return failedDownload(QStringLiteral("无法写入更新文件。"));
    hash.reset();
    QNetworkRequest request(package.url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setRawHeader("Accept-Encoding", "identity");
    request.setMaximumRedirectsAllowed(5);
    activeReply = network.get(request);
    activeReply->setReadBufferSize(512 * 1024);
    connect(activeReply, &QIODevice::readyRead, this, [this] {
        if (!consumeDownload())
            failedDownload(QStringLiteral("更新文件大小不符或磁盘空间不足。"));
    });
    connect(activeReply, &QNetworkReply::finished, this, [this] {
        const auto &expected = usePatch ? patch : full;
        if (activeReply->error() != QNetworkReply::NoError ||
            activeReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 ||
            !consumeDownload() || !file.flush() || file.pos() != expected.size ||
            hash.result().toHex() != expected.digest) {
            return failedDownload(QStringLiteral("更新包下载或校验失败，请重试。"));
        }
        file.close();
        clearReply();
        progress = 101;
        emit updateChanged();
        refreshBusy();
    });
    deadline.start(60000);
}

bool AuroraMore::consumeDownload()
{
    const auto size = (usePatch ? patch : full).size;
    while (activeReply->bytesAvailable() > 0) {
        const auto chunk = activeReply->read(128 * 1024);
        if (chunk.isEmpty() || chunk.size() > size - file.pos() || file.write(chunk) != chunk.size())
            return false;
        hash.addData(chunk);
        deadline.start(60000);
    }
    const int percent = int(file.pos() * 100 / size);
    if (percent != progress) {
        progress = percent;
        emit updateChanged();
    }
    return true;
}

void AuroraMore::failedDownload(const QString &message)
{
    clearReply();
    file.close();
    staging.reset();
    if (usePatch && !full.digest.isEmpty())
        return download(false);
    progress = -1;
    emit updateChanged();
    emit notice(message);
}

void AuroraMore::handoff()
{
    progress = 102;
    emit updateChanged();
    if (installer && installer(file.fileName(), (usePatch ? patch : full).digest,
                               usePatch ? full.digest : QByteArray{})) {
        staging->setAutoRemove(false);
        return;
    }
    usePatch = false;
    failedDownload(QStringLiteral("无法启动更新程序，请重试。"));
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

void AuroraMore::setLogExport(DesktopLog &log, SaveDialog chooseDestination)
{
    desktopLog = &log;
    saveDialog = std::move(chooseDestination);
}

void AuroraMore::request(const QString &action)
{
    if (action == QStringLiteral("exportLogs")) {
        if (!desktopLog || !saveDialog) return;
        const auto path = saveDialog(DesktopLog::suggestedName(QDateTime::currentDateTime()));
        if (path.isEmpty()) return;
        emit notice(desktopLog->save(path) ? QStringLiteral("日志已导出")
                                          : QStringLiteral("日志导出失败，请检查保存位置后重试。"));
        return;
    }
    if (action == QStringLiteral("checkUpdates")) {
        checkUpdates();
        return;
    }

    if (action == "openUpdate") {
        if (progress >= 0 || !updateAvailable()) return;
        if (nativeAvailable && nativeUpdateCheck && nativeUpdateCheck()) return;
        if (!latest.isEmpty()) {
            refreshBusy();
            emit showUpdateDetails();
        }
        return;
    }
    if (action == "installUpdate") {
        if (progress >= 0 || latest.isEmpty()) return;
        // A background refresh must not swallow an explicit click on the displayed release.
        if (checking()) finish({});
        if (canInstallUpdate()) download(!patch.digest.isEmpty() && patch.size < full.size);
        else if (!openUrl(QUrl(repository + "/releases/latest")))
            emit notice(QStringLiteral("无法打开发布页。"));
        return;
    }
    const auto &links = projectLinks();
    const auto target = links.constFind(action);
    if (target != links.cend() && !openUrl(target.value())) {
        emit notice(action == QStringLiteral("mail")
            ? QStringLiteral("无法打开系统邮件应用。") : QStringLiteral("无法打开链接。"));
    }
}

void AuroraMore::checkUpdates(bool manual)
{
    if (progress >= 0) {
        if (manual) emit notice(progress == 101 ? QStringLiteral("远控结束后更新并重启") :
            progress == 102 ? QStringLiteral("正在安装更新…") : QStringLiteral("正在下载更新 %1%").arg(progress));
        return;
    }
    interactive = manual || (checking() && interactive);
    if (checking() || !hasSnapshot)
        return;
    if (manual && nativeUpdateCheck && nativeUpdateCheck())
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
    QString next;
    bool upToDate = false;
    const QString message = version ? releaseMessage(response, *version, next, upToDate) : QStringLiteral("无法读取当前版本。");
    if (next.isEmpty()) {
        if (upToDate) {
            idle.stop();
            latest.clear();
            notes.clear();
            patch = full = {};
            emit updateChanged();
        }
        return finish(message);
    }

    const auto info = QJsonDocument::fromJson(response).object();
    const auto from = displayVersion(*version);
    const auto tag = info.value("tag_name").toString();
    latest = next;
    if (sessionProbe) {
        idle.start();
        refreshBusy();
    }
    notes = info.value("body").toString().trimmed().left(8192);
    const auto asset = [&](const QString &name) -> Package {
        if (tag != next && tag != "v" + next && tag != "V" + next)
            return {};
        // Only fetch an exact asset from this repository. Never run a URL from release notes.
        for (const auto &item : info.value("assets").toArray()) {
            const auto object = item.toObject();
            if (object.value("name").toString() != name)
                continue;
            const auto digest = object.value("digest").toString();
            const double size = object.value("size").toDouble();
            if (!QRegularExpression(QStringLiteral("^sha256:[0-9a-f]{64}$")).match(digest).hasMatch() ||
                size < 1 || size > 1024.0 * 1024 * 1024 || size != qint64(size))
                return {};
            return {QUrl(repository + "/releases/download/" + tag + "/" + name),
                    digest.mid(7).toLatin1(), qint64(size)};
        }
        return {};
    };
    full = asset(QStringLiteral("Aurora-%1-Setup.exe").arg(next));
    patch = asset(QStringLiteral("Aurora-%1-to-%2-Patch.exe").arg(from, next));
    const bool manual = interactive;
    const bool retry = !retryDigest.isEmpty();
    const bool sameRelease = retry && canInstallUpdate() && retryDigest == full.digest;
    retryDigest.clear();
    finish({});
    emit updateChanged();
    if (sameRelease)
        download(false);
    else if (retry)
        emit notice(QStringLiteral("自动更新未完成，请重新检查版本。"));
    else if (manual)
        emit showUpdateDetails();
}

void AuroraMore::clearReply()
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
}

void AuroraMore::finish(const QString &message)
{
    clearReply();
    response.clear();
    updateInProgress = false;
    emit checkingChanged();
    if (!message.isEmpty()) {
        const bool shouldNotify = interactive || !retryDigest.isEmpty();
        retryDigest.clear();
        if (shouldNotify) emit notice(message);
    }
}
