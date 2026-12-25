// SPDX-License-Identifier: GPL-3.0-only
#include "AuroraMore.h"
#include "../desktop/DesktopLog.h"
#include "aurora_session.h"

#include <QHash>
#include <QSettings>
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
constexpr int primaryTimeoutMs = 3000;
const auto githubManifest = QUrl(QStringLiteral("https://raw.githubusercontent.com/blowingwind05/Aurora/main/updates/latest.json"));
const auto cnbManifest = QUrl(QStringLiteral("https://cnb.cool/Aurora_CNB/Aurora/-/git/raw/main/updates/latest.json"));
const auto cnbRepository = QStringLiteral("https://cnb.cool/Aurora_CNB/Aurora/-");
const auto networkError = QStringLiteral("无法连接更新服务器，请检查网络后重试。");
const auto feedbackEmail = QStringLiteral("blowingwind05@mail.ustc.edu.cn");
const auto repository = QStringLiteral("https://github.com/blowingwind05/Aurora");

const QHash<QString, QUrl> &projectLinks()
{
    static const QHash<QString, QUrl> links{
        {QStringLiteral("manage-tailnet-devices"), QUrl(QStringLiteral("https://login.tailscale.com/admin/machines"))},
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
            return QStringLiteral("无法读取版本信息。");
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
        return QStringLiteral("无法识别正式版本号。");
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
        return QStringLiteral("更新服务器未返回可用的正式版本。");
    }
}

} // namespace

AuroraMore::AuroraMore(QNetworkAccessManager &network, OpenUrl openUrl)
    : network(network), openUrl(openUrl)
{
    periodic.setSingleShot(true);
    periodic.setTimerType(Qt::PreciseTimer);
    connect(&periodic, &QTimer::timeout, this, [this] {
        if (sessionProbe && sessionProbe()) {
            periodic.start(5000);
            return;
        }
        periodic.start(60 * 60 * 1000);
        if (nativeBackgroundCheck) {
            if (!nativeBackgroundCheck()) periodic.start(60000);
        } else {
            checkUpdates(false);
        }
    });
    connect(&idle, &QTimer::timeout, this, &AuroraMore::refreshBusy);
    idle.setInterval(1500);
    for (int i : {0, 1}) {
        sources[i].timer.setSingleShot(true);
        connect(&sources[i].timer, &QTimer::timeout, this, [this, i] {
            sourceFailed(i, checking() ? QStringLiteral("检查更新超时，请重试。")
                                       : QStringLiteral("下载更新超时，请重试。"), "timeout");
        });
    }
}

AuroraMore::~AuroraMore()
{
    clearReply();
    file.close();
}

void AuroraMore::setReminderContext(const QString &settingsFile, std::function<bool()> ready)
{
    reminderSettings = settingsFile;
    canPresent = std::move(ready);
}

void AuroraMore::nativeUpdateAvailable(const QString &version, bool presented)
{
    latest = version;
    nativeAvailable = !version.isEmpty();
    emit updateChanged();
    if (presented) markPresented();
    else scheduleReminder();
}

void AuroraMore::markPresented()
{
    reminderPending = false;
    if (!latest.isEmpty() && !reminderSettings.isEmpty())
        QSettings(reminderSettings, QSettings::IniFormat).setValue("shown/" + latest, true);
}

void AuroraMore::showDetails()
{
    if (nativeAvailable) {
        // Sparkle confirms presentation separately, after its interactive check.
        if (nativeUpdateCheck && nativeUpdateCheck()) reminderPending = false;
        return;
    }
    emit showUpdateDetails();
    markPresented();
}

void AuroraMore::scheduleReminder()
{
    reminderPending = !latest.isEmpty() && canPresent && !reminderSettings.isEmpty() &&
        !QSettings(reminderSettings, QSettings::IniFormat).value("shown/" + latest).toBool();
    if (reminderPending) {
        idle.start();
        refreshBusy();
    }
}

void AuroraMore::tryReminder()
{
    if (!reminderPending || busy || progress >= 0 || checking() || !canPresent()) return;
    showDetails();
}

void AuroraMore::watchSessions(std::function<bool()> probe)
{
    sessionProbe = std::move(probe);
}

void AuroraMore::refreshBusy()
{
    const bool active = sessionProbe && sessionProbe();
    if (active != busy) {
        busy = active;
        emit updateChanged();
    }
    if (!busy && progress == 101) handoff();
    else tryReminder();
    if (!reminderPending && progress != 101 && (nativeAvailable || !updateAvailable())) idle.stop();
}

void AuroraMore::startChecks(const QByteArray &retryFullDigest, int initialDelayMs)
{
    retryDigest = retryFullDigest;
    periodic.start(retryDigest.isEmpty() ? initialDelayMs : 0);
}

void AuroraMore::download(bool delta)
{
    downloadClock.start();
    usePatch = delta;
    progress = 0;
    emit updateChanged();
    staging = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/Aurora-update-XXXXXX"));
    if (!staging->isValid())
        return failedDownload(QStringLiteral("无法创建更新目录。"));
    file.setFileName(staging->filePath(QStringLiteral("AuroraSetup.exe")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return failedDownload(QStringLiteral("无法写入更新文件。"));
    hash.reset();
    winner = -1;
    retryOther = false;
    startSource(0);
    startSource(1);
}

void AuroraMore::startSource(int i)
{
    sources[i].elapsed.start();
    sources[i].offset = checking() ? 0 : file.pos();
    sources[i].validated = false;
    sources[i].redirects = 0;
    sources[i].timer.start(checking() ? (i ? 5000 : primaryTimeoutMs) : 6000);
    const auto &package = usePatch ? patch : full;
    startRequest(i, checking() ? (i ? cnbManifest : githubManifest)
                               : QUrl((i ? cnbRepository : repository) + package.path));
}

void AuroraMore::logSource(int i, const char *event, const char *reason)
{
    if (desktopLog)
        desktopLog->updateSource(checking() ? "manifest" : (usePatch ? "patch" : "setup"),
                                 i ? "cnb" : "github", event, sources[i].elapsed.elapsed(),
                                 reason, checking() ? 0 : file.pos(), checking() ? -1 : downloadClock.elapsed());
}

void AuroraMore::sourceFailed(int i, const QString &message, const char *reason)
{
    logSource(i, sources[1-i].reply || (!checking() && retryOther) ? "switch" : "failed", reason);
    stopSource(i);
    if (sources[1-i].reply) return;
    if (checking()) return finish(message);
    if (!retryOther) return failedDownload(message);
    retryOther = false;
    winner = -1;
    // A failed transfer with every byte already written has no remaining range.
    if (file.pos() == (usePatch ? patch : full).size && !resetDownload()) return;
    startSource(1-i);
}

bool AuroraMore::resetDownload()
{
    if (!file.resize(0) || !file.seek(0)) {
        failedDownload(QStringLiteral("无法写入更新文件。"));
        return false;
    }
    hash.reset();
    progress = 0;
    emit updateChanged();
    return true;
}

void AuroraMore::startRequest(int i, const QUrl &url)
{
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    if (checking()) {
        const auto version = parseVersion(currentVersion);
        if (!version) return finish(QStringLiteral("无法读取当前版本。"));
        const auto userAgent = QStringLiteral("Aurora/%1.%2.%3.%4")
            .arg((*version)[0]).arg((*version)[1]).arg((*version)[2]).arg((*version)[3]);
        request.setRawHeader("User-Agent", userAgent.toLatin1());
        request.setRawHeader("Accept", "application/json");
    }
    if (sources[i].offset)
        request.setRawHeader("Range", "bytes=" + QByteArray::number(sources[i].offset) + "-");
    request.setRawHeader("Accept-Encoding", "identity");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);

    auto *reply = sources[i].reply = network.get(request);
    reply->setReadBufferSize(checking() ? responseLimit + 1 : 64 * 1024);
    connect(reply, &QNetworkReply::metaDataChanged, this, [this, i, reply] {
        if (checking() && reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > responseLimit)
            sourceFailed(i, networkError);
    });
    connect(reply, &QIODevice::readyRead, this, [this, i, reply] {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status && (status < 200 || status >= 300)) {
            reply->readAll();
            return;
        }
        if (checking()) {
            if (reply->bytesAvailable() > responseLimit) sourceFailed(i, networkError);
        } else if (status && validateDownload(i) && !consumeDownload(i)) {
            logSource(i, "failed", "write-or-size");
            failedDownload(QStringLiteral("更新文件大小不符或磁盘空间不足。"));
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, i, reply] {
        if (followRedirect(i)) return;
        if (checking()) return replyFinished(i);
        const auto &expected = usePatch ? patch : full;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto failure = QStringLiteral("更新包下载失败，请重试。");
        if (status && status != 200 && status != 206)
            return sourceFailed(i, failure, "http");
        if (!status || reply->error() != QNetworkReply::NoError)
            return sourceFailed(i, failure, "network");
        if (!validateDownload(i)) return;
        if (file.pos() + reply->bytesAvailable() != expected.size)
            return sourceFailed(i, failure, "size");
        const bool written = consumeDownload(i) && file.flush() && file.pos() == expected.size;
        if (!written || hash.result().toHex() != expected.digest) {
            logSource(i, "failed", written ? "digest" : "write-or-size");
            return failedDownload(QStringLiteral("更新包下载或校验失败，请重试。"));
        }
        logSource(i, "downloaded", "verified");
        file.close();
        clearReply();
        progress = 101;
        emit updateChanged();
        refreshBusy();
    });
}

bool AuroraMore::followRedirect(int i)
{
    auto *activeReply = sources[i].reply;
    auto &redirects = sources[i].redirects;
    const int status = activeReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308)
        return false;
    const auto location = activeReply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
    if (location.isEmpty() || !location.isValid() || redirects >= 5 ||
        activeReply->error() != QNetworkReply::NoError) return false;
    const auto target = activeReply->url().resolved(location);
    if (!target.isValid() || target.scheme() != "https" || target.port(443) != 443 ||
        target.authority().contains('@') || target.hasFragment()) return false;
    const auto host = target.host();
    if (i == 1) {
        if (host != "asset.cnb.cool" && host != "cnb.cool") return false;
        if (host == "cnb.cool" && !target.path(QUrl::FullyEncoded).startsWith("/Aurora_CNB/Aurora/-/"))
            return false;
    } else if (checking() || (host != "release-assets.githubusercontent.com" &&
                              host != "objects.githubusercontent.com")) {
        return false;
    }
    // All hops share the same deadline.
    ++redirects;
    disconnect(activeReply, nullptr, this, nullptr);
    activeReply->deleteLater();
    startRequest(i, target);
    return true;
}

bool AuroraMore::validateDownload(int i)
{
    auto &source = sources[i];
    if (source.validated) return true;
    auto *reply = source.reply;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto size = (usePatch ? patch : full).size;
    const auto offset = status == 206 ? source.offset : 0;
    const auto expectedRange = "bytes " + QByteArray::number(offset) + "-" +
                               QByteArray::number(size - 1) + "/" + QByteArray::number(size);
    const bool validRange = status == 206
        ? offset > 0 && reply->rawHeader("Content-Range").trimmed().toLower() == expectedRange
        : status == 200 && !reply->hasRawHeader("Content-Range");
    if (!validRange || (reply->hasRawHeader("Content-Length") &&
                        reply->rawHeader("Content-Length").trimmed() != QByteArray::number(size - offset))) {
        sourceFailed(i, QStringLiteral("更新文件大小不符。"), validRange ? "size" : "range");
        return false;
    }
    if (source.offset && status == 200) {
        logSource(i, "restart", "range-ignored");
        if (!resetDownload()) return false;
    }
    source.validated = true;
    return true;
}

bool AuroraMore::consumeDownload(int i)
{
    auto *activeReply = sources[i].reply;
    const auto size = (usePatch ? patch : full).size;
    if (winner < 0) {
        // Compare the same prefix on both connections. Keep the winning response.
        if (sources[1-i].reply && activeReply->bytesAvailable() < qMin<qint64>(size, 64 * 1024)) {
            sources[i].timer.start(4000);
            return true;
        }
        logSource(i, "selected", sources[1-i].reply ? "prefix" : (file.pos() ? "resume" : "available"));
        winner = i;
        retryOther = sources[1-i].reply != nullptr;
        stopSource(1-i);
        activeReply->setReadBufferSize(512 * 1024);
    }
    while (activeReply->bytesAvailable() > 0) {
        const auto chunk = activeReply->read(128 * 1024);
        if (chunk.isEmpty() || chunk.size() > size - file.pos() || file.write(chunk) != chunk.size())
            return false;
        hash.addData(chunk);
        sources[i].timer.start(retryOther ? 4000 : 15000);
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
        reminderPending = false;
        refreshBusy();
        showDetails();
        return;
    }
    if (action == "installUpdate") {
        if (progress >= 0 || latest.isEmpty()) return;
        // A background refresh must not swallow an explicit click on the displayed release.
        if (checking()) finish({});
        if (canInstallUpdate()) download(!patch.digest.isEmpty() && patch.size < full.size);
        else if (!openUrl(QUrl(releaseFromCnb ? cnbRepository + "/releases" : repository + "/releases/latest")))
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
    if (manual && nativeBackgroundCheck) {
        emit notice(QStringLiteral("正在检查更新，请稍后重试。"));
        return;
    }
    updateInProgress = true;
    emit checkingChanged();
    const auto version = parseVersion(currentVersion);
    if (!version)
        return finish(QStringLiteral("无法读取当前版本。"));

    startSource(0);
    startSource(1);
}

void AuroraMore::replyFinished(int i)
{
    auto *activeReply = sources[i].reply;
    const int status = activeReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto response = activeReply->read(responseLimit + 1);
    if (response.size() > responseLimit || status == 0)
        return sourceFailed(i, networkError, "network");
    if (status == 403 || status == 429) {
        qWarning("Update HTTP %d host=%s remaining=%s reset=%s retry-after=%s",
                 status, qPrintable(activeReply->url().host()),
                 activeReply->rawHeader("X-RateLimit-Remaining").constData(),
                 activeReply->rawHeader("X-RateLimit-Reset").constData(),
                 activeReply->rawHeader("Retry-After").constData());
    }
    if (status == 404)
        return sourceFailed(i, QStringLiteral("更新服务器未返回可用的正式版本（HTTP 404）。"), "http");
    if (status < 200 || status >= 300)
        return sourceFailed(i, QStringLiteral("无法检查更新。更新服务器返回 HTTP %1。").arg(status), "http");
    if (activeReply->error() != QNetworkReply::NoError)
        return sourceFailed(i, networkError, "network");

    const auto version = parseVersion(currentVersion);
    QString next;
    bool upToDate = false;
    const QString message = version ? releaseMessage(response, *version, next, upToDate) : QStringLiteral("无法读取当前版本。");
    if (next.isEmpty()) {
        if (upToDate) {
            logSource(i, "selected", "current");
            idle.stop();
            reminderPending = false;
            latest.clear();
            notes.clear();
            patch = full = {};
            emit updateChanged();
        }
        return upToDate ? finish(message) : sourceFailed(i, message);
    }

    const auto info = QJsonDocument::fromJson(response).object();
    const auto from = displayVersion(*version);
    const auto tag = info.value("tag_name").toString();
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
            if (!QRegularExpression(QStringLiteral("^sha256:[0-9a-f]{64}\\z")).match(digest).hasMatch() ||
                size < 1 || size > 1024.0 * 1024 * 1024 || size != qint64(size))
                return {};
            return {"/releases/download/" + tag + "/" + name,
                    digest.mid(7).toLatin1(), qint64(size)};
        }
        return {};
    };
    const auto package = asset(QStringLiteral("Aurora-%1-Setup.exe").arg(next));
    if (installer && package.digest.isEmpty()) {
        return sourceFailed(i, QStringLiteral("该版本暂未提供可用的 Windows 安装包。"));
    }
    reminderPending = false;
    logSource(i, "selected", "release");
    releaseFromCnb = i == 1;
    full = package;
    latest = next;
    notes = info.value("body").toString().trimmed().left(8192);
    if (sessionProbe) {
        idle.start();
        refreshBusy();
    }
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
        showDetails();
    else
        scheduleReminder();
}

void AuroraMore::clearReply()
{
    stopSource(0);
    stopSource(1);
}

void AuroraMore::stopSource(int i)
{
    sources[i].timer.stop();
    auto &activeReply = sources[i].reply;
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
    updateInProgress = false;
    emit checkingChanged();
    if (!message.isEmpty()) {
        const bool shouldNotify = interactive || !retryDigest.isEmpty();
        retryDigest.clear();
        if (shouldNotify) emit notice(message);
    }
}
