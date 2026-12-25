// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopLog.h"
#include "../discovery/serverinfo/ServerInfoClient.h"
#include "../presence/UdpPresenceTransport.h"
#include "../session/control/ControlDiagnostic.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSysInfo>
#include <QVersionNumber>
#ifdef Q_OS_WIN
#include <QSettings>
#elif defined(Q_OS_MACOS)
#include <sys/types.h>
#include <sys/sysctl.h>
#endif

namespace {
using aurora::tailscale::BackendState;
using aurora::tailscale::StatusError;
constexpr int oldest = 2;

QString deviceModel()
{
    QString model;
#ifdef Q_OS_WIN
    // SMBIOS product model, never ComputerName, serial number or asset tag.
    const QSettings bios(QStringLiteral("HKEY_LOCAL_MACHINE\\HARDWARE\\DESCRIPTION\\System\\BIOS"),
                         QSettings::NativeFormat);
    model = bios.value(QStringLiteral("SystemProductName")).toString();
#elif defined(Q_OS_MACOS)
    char product[128] = {};
    size_t length = sizeof(product);
    if (sysctlbyname("hw.model", product, &length, nullptr, 0) == 0 && length > 1)
        model = QString::fromLatin1(product, int(length - 1));
#endif
    model = model.simplified().left(96);
    return model.isEmpty() ? QStringLiteral("未知") : model;
}

QString timestamp()
{
    const auto now = QDateTime::currentDateTime();
    return now.toOffsetFromUtc(now.offsetFromUtc()).toString(Qt::ISODateWithMs);
}

QString errorLabel(StatusError error)
{
    switch (error) {
    case StatusError::None: return {};
    case StatusError::Unavailable: return "Unavailable";
    case StatusError::InvalidStateDirectory: return "InvalidStateDirectory";
    case StatusError::StartFailed: return "StartFailed";
    case StatusError::Transport: return "Transport";
    case StatusError::Timeout: return "Timeout";
    case StatusError::ResponseTooLarge: return "ResponseTooLarge";
    case StatusError::InvalidResponse: return "InvalidResponse";
    case StatusError::HelperRejected: return "HelperRejected";
    case StatusError::Cancelled: return "Cancelled";
    }
    return "Unknown";
}

QString statusReason(StatusError error)
{
    return error == StatusError::None ? QString{} :
        QStringLiteral(" reason=%1 code=%2").arg(errorLabel(error)).arg(int(error));
}

QString hostReason(const QString &error)
{
    // Host feedback can contain a log path or process output. Copy only a
    // recognized numeric OS error, never the feedback itself.
    if (error.isEmpty()) return {};
    static const QRegularExpression windows(QStringLiteral("（Windows 错误 ([0-9]{1,10})）。$"));
    const auto match = windows.match(error);
    if (match.hasMatch()) return "WindowsError code=" + match.captured(1);
    if (error.contains(QStringLiteral("无权"))) return "AccessDenied";
    if (error.contains(QStringLiteral("端口已被"))) return "PortOccupied";
    if (error.contains(QStringLiteral("启动期限"))) return "StartupTimeout";
    if (error.contains(QStringLiteral("已退出"))) return "HostExited";
    if (error.contains(QStringLiteral("授权接口")) || error.contains(QStringLiteral("管理接口"))) return "AdminUnavailable";
    if (error.contains(QStringLiteral("尚未就绪"))) return "NotReady";
    if (error.contains(QStringLiteral("没有可用的被控组件"))) return "MissingComponent";
    return "HostError";
}
} // namespace

QString DesktopLog::suggestedName(const QDateTime &time)
{
    return QStringLiteral("Aurora-%1.txt").arg(time.toString(QStringLiteral("yyyyMMdd-HHmmss")));
}

void DesktopLog::start(const QString &dataDirectory, const QString &applicationVersion)
{
    if (!QDir::isAbsolutePath(dataDirectory)) return;
    clock.start();
    directory = QDir(dataDirectory).filePath(QStringLiteral("Logs"));
    const auto parsed = QVersionNumber::fromString(applicationVersion);
    version = parsed.isNull() ? QStringLiteral("未知") : parsed.toString();
    append("app.start version=" + version);
}

QString DesktopLog::path(int index) const
{
    return QDir(directory).filePath(QStringLiteral("desktop-%1.log").arg(index));
}

bool DesktopLog::rotate()
{
    if (QFile::exists(path(oldest)) && !QFile::remove(path(oldest))) return false;
    for (int i = oldest - 1; i >= 0; --i) {
        if (QFile::exists(path(i)) && !QFile::rename(path(i), path(i + 1))) return false;
    }
    return true;
}

void DesktopLog::append(const QString &event)
{
    if (directory.isEmpty()) return;
    const auto line = (timestamp() + ' ' + event + '\n').toUtf8();
    if (startup.isEmpty()) startup = line;
    if (!QDir().mkpath(directory) || QFileInfo(directory).isSymLink()) return;
    const QFileInfo current(path(0));
    if (current.isSymLink() || (current.exists() && !current.isFile())) return;
    if (current.size() + line.size() > fileLimit && !rotate()) return;
    QFile file(current.filePath());
    if (file.open(QIODevice::WriteOnly | QIODevice::Append))
        file.write(line);
}

bool DesktopLog::save(const QString &destination)
{
    flushAll();
    if (directory.isEmpty() || QFileInfo(directory).isSymLink() ||
        !destination.endsWith(QStringLiteral(".txt"), Qt::CaseInsensitive)) return false;
    QByteArray body;
    for (int i = oldest; i >= 0; --i) {
        const QFileInfo info(path(i));
        if (info.isSymLink()) return false;
        if (!info.exists()) continue;
        if (info == QFileInfo(destination)) return false;
        QFile input(info.filePath());
        if (!info.isFile() || !input.open(QIODevice::ReadOnly)) return false;
        const auto data = input.read(fileLimit + 1);
        if (input.error() != QFileDevice::NoError || data.size() > fileLimit || !input.atEnd())
            return false;
        body += data;
    }
    if (body.isEmpty()) return false;
    // A long-running session can outlive all three files.
    if (!body.contains(startup)) body.prepend(startup);
    auto system = QSysInfo::prettyProductName();
#ifdef Q_OS_WIN
    system += QStringLiteral(" (%1)").arg(QSysInfo::kernelVersion());
#endif
    const auto header = QStringLiteral("导出时间：%1\nAurora 版本：%2\n设备型号：%3\n系统版本：%4\n架构：%5\n\n")
        .arg(timestamp(), version, deviceModel(), system, QSysInfo::currentCpuArchitecture())
        .toUtf8();
    QSaveFile output(destination);
    return output.open(QIODevice::WriteOnly) && output.write(header) == header.size() &&
           output.write(body) == body.size() && output.commit();
}

DesktopLog::~DesktopLog() { flushAll(); }

void DesktopLog::presenceListener(bool ipv4, bool ipv6)
{
    const int state = int(ipv4) + 2 * int(ipv6);
    if (state == listenerState) return;
    listenerState = state;
    append(QStringLiteral("presence.listener ipv4=%1 ipv6=%2").arg(ipv4).arg(ipv6));
}

void DesktopLog::incomingProbe(const QByteArray &trace, bool allowed, bool built, bool sent, int error, bool hosting)
{
    if (!clock.isValid()) return;
    // Do not turn arbitrary incoming UDP traffic into unlimited disk writes.
    const auto now = clock.elapsed();
    if (now - probeWindow >= 1000) {
        probeWindow = now;
        probeRows = 0;
        if (suppressedProbes) append(QStringLiteral("presence.suppressed count=%1").arg(suppressedProbes));
        suppressedProbes = 0;
    }
    if (++probeRows > 32) { ++suppressedProbes; return; }
    const char *result = !allowed ? "source_rejected" : !built ? "no_announcement" : sent ? "sent" : "send_failed";
    append(QStringLiteral("presence.rx trace=%1 result=%2 hosting=%3 code=%4")
        .arg(QString::fromLatin1(trace), QLatin1String(result)).arg(hosting).arg(error));
}

void DesktopLog::beginPoll(const QString &stage)
{
    if (clock.isValid()) starts[stage] = clock.elapsed();
}

void DesktopLog::remember(const QString &line)
{
    const auto now = clock.elapsed();
    while (!context.isEmpty() && (context.size() >= 256 || now - context.head().first > 60000))
        context.dequeue();
    context.enqueue({now, line});
}

void DesktopLog::expand()
{
    const auto now = clock.elapsed();
    while (!context.isEmpty()) {
        const auto item = context.dequeue();
        if (now - item.first <= 60000)
            append(QStringLiteral("context ageMs=%1 ").arg(now - item.first) + item.second);
    }
}

void DesktopLog::flush(const QString &stage)
{
    const auto group = summaries.take(stage);
    if (!group.repeats) return;
    auto line = stage + " result=summary" + group.details +
        QStringLiteral(" repeats=%1 spanMs=%2").arg(group.repeats).arg(group.last - group.first);
    if (group.measured)
        line += QStringLiteral(" avgMs=%1 maxMs=%2").arg(group.sum / group.measured).arg(group.maximum);
    append(line);
}

void DesktopLog::flushAll()
{
    for (const auto &stage : summaries.keys()) flush(stage);
}

void DesktopLog::poll(const QString &stage, const QString &details, bool failed)
{
    if (!clock.isValid()) return;
    const auto now = clock.elapsed();
    const auto ms = starts.contains(stage) ? now - starts.take(stage) : -1;
    const bool recovered = !failed && failures.contains(stage);
    const bool slow = ms >= 2000;
    const auto timing = ms < 0 ? QString() : QStringLiteral(" ms=%1").arg(ms);
    if (!failed && !recovered && !slow && summaries.contains(stage) && summaries[stage].details == details) {
        auto &group = summaries[stage];
        if (!group.repeats) group.first = now;
        ++group.repeats;
        group.last = now;
        if (ms >= 0) {
            ++group.measured;
            group.sum += ms;
            group.maximum = qMax(group.maximum, ms);
        }
        remember(stage + details + timing);
        if (now - group.first >= 30000) flush(stage);
        return;
    }
    flush(stage);
    if (failed || slow) expand();
    const auto result = failed ? "failed" : recovered ? "recovered" : "ok";
    auto line = stage + " result=" + result + details + timing;
    if (failed && !failures.contains(stage)) failures[stage] = now;
    if (recovered) line += QStringLiteral(" outageMs=%1").arg(now - failures.take(stage));
    if (slow) line += " slow=1";
    append(line);
    if (!failed && !slow) summaries[stage].details = details;
}

void DesktopLog::exchange(quint64 id, int attempt, const char *kind, bool embedded, const char *status,
                          int code, qint64 channel, qint64 offer, qint64 reply, qint64 elapsed, qint64 total, int retry)
{
    if (!clock.isValid()) return;
    auto line = QStringLiteral("exchange=%1 attempt=%2 stage=%3 provider=%4 result=%5 totalMs=%6")
        .arg(id).arg(attempt).arg(kind, embedded ? "embedded" : "system", status).arg(total);
    if (code >= 0) {
        line += QStringLiteral(" code=%1 ms=%2").arg(code).arg(elapsed);
        if (channel >= 0) line += QStringLiteral(" channelMs=%1").arg(channel);
        if (offer >= 0) line += QStringLiteral(" offerMs=%1").arg(offer);
        if (reply >= 0) line += QStringLiteral(" grantReplyMs=%1").arg(reply);
        if (retry) line += QStringLiteral(" retryInMs=%1").arg(retry);
        const auto ok = qstrcmp(status, "HostIdentityVerified") == 0 || qstrcmp(status, "ClientGranted") == 0 ||
                        qstrcmp(status, "Paired") == 0;
        if (ok && attempt > 1) line += " recovered=1";
        if (!ok || elapsed >= 1500) expand();
    }
    append(line);
}

void DesktopLog::performance(const QVariantMap &metrics, bool poor)
{
    if (!clock.isValid() || metrics.isEmpty()) return;
    const bool changed = poorNetwork != poor;
    const bool due = !perfTime.isValid() || perfTime.elapsed() >= 30000;
    const auto result = poor ? "poor" : changed ? "recovered" : "ok";
    QString line = QStringLiteral("stream.metrics result=") + result;
    static const QRegularExpression numeric(QStringLiteral("^[0-9]{1,8}(?:[.][0-9]{1,3})?(?: FPS| Mbps| ms|%)?$"));
    for (const auto key : {"latency", "frameRate", "bitrate", "networkLoss", "decodeTime"}) {
        const auto value = metrics.value(key).toString();
        if (numeric.match(value).hasMatch()) line += QStringLiteral(" %1=%2").arg(key, value);
    }
    if (!due && !changed) {
        remember(line);
        return;
    }
    if (poor) expand();
    poorNetwork = poor;
    perfTime.start();
    append(line);
}

void DesktopLog::account(bool embedded, const aurora::tailscale::StatusResult &result)
{
    const auto &status = result.status;
    const auto state = status ? status->state : BackendState::Unknown;
    QString label;
    switch (state) {
    case BackendState::Starting: label = "Starting"; break;
    case BackendState::Stopped: label = "Stopped"; break;
    case BackendState::NeedsLogin: label = "NeedsLogin"; break;
    case BackendState::NeedsApproval: label = "NeedsApproval"; break;
    case BackendState::Connected: label = "Connected"; break;
    case BackendState::Unknown: label = "Unknown"; break;
    }
    auto reason = statusReason(result.error);
    if (reason.isEmpty() && state == BackendState::Unknown) reason = " reason=UnknownState";
    if (reason.isEmpty() && state == BackendState::Connected && !status->account)
        reason = " reason=MissingIdentity";
    poll(embedded ? "account.poll.embedded" : "account.poll.system",
         " state=" + label + " peers=" + QString::number(status ? status->peers.size() : 0) + reason, !reason.isEmpty());
}

void DesktopLog::profiles(StatusError error, int count)
{
    poll("account.profiles", " count=" + QString::number(count) + statusReason(error), error != StatusError::None);
}

void DesktopLog::devices(bool lan, Aurora::Presence::ScanStatus status, int count)
{
    using Aurora::Presence::ScanStatus;
    QString reason;
    switch (status) {
    case ScanStatus::Complete: break;
    case ScanStatus::Cancelled: reason = "Cancelled"; break;
    case ScanStatus::AccessChanged: reason = "AccessChanged"; break;
    case ScanStatus::SocketError: reason = "SocketError"; break;
    }
    poll(lan ? "devices.poll.lan" : "devices.poll.system", " count=" + QString::number(count) +
         (reason.isEmpty() ? QString{} : QStringLiteral(" reason=%1 code=%2").arg(reason).arg(int(status))),
         !reason.isEmpty());
}

void DesktopLog::embeddedDevices(StatusError error, int errors, int count)
{
    poll("devices.poll.embedded", QStringLiteral(" count=%1 errors=%2").arg(count).arg(errors) + statusReason(error),
         error != StatusError::None);
}

void DesktopLog::routes(Aurora::Discovery::ServerInfo::Status status, int count)
{
    using Aurora::Discovery::ServerInfo::Status;
    QString reason;
    switch (status) {
    case Status::Complete: break;
    case Status::RejectedTarget: reason = "RejectedTarget"; break;
    case Status::Unavailable: reason = "Unavailable"; break;
    case Status::Timeout: reason = "Timeout"; break;
    case Status::IdentityChanged: reason = "IdentityChanged"; break;
    case Status::PowerUnavailable: reason = "PowerUnavailable"; break;
    case Status::Cancelled: reason = "Cancelled"; break;
    case Status::AccessChanged: reason = "AccessChanged"; break;
    }
    poll("devices.routes", " hosts=" + QString::number(count) +
         (reason.isEmpty() ? QString{} : QStringLiteral(" reason=%1 code=%2").arg(reason).arg(int(status))),
         !reason.isEmpty());
}

void DesktopLog::refresh(bool devices, const char *failure)
{
    poll(devices ? "devices.refresh" : "account.refresh",
         failure ? QStringLiteral(" reason=%1").arg(failure) : QString{}, failure != nullptr);
}

void DesktopLog::host(const Aurora::Host::LifecycleController::State &state, bool available)
{
    using Controller = Aurora::Host::LifecycleController;
    using Phase = Controller::Phase;
    QString phase;
    switch (state.phase) {
    case Phase::Starting: phase = "Starting"; break;
    case Phase::Ready: phase = "Ready"; break;
    case Phase::Restarting: phase = "Restarting"; break;
    case Phase::Stopping: phase = "Stopping"; break;
    case Phase::Stopped: phase = "Stopped"; break;
    case Phase::Failed: phase = "Failed"; break;
    }
    const auto backend = state.backend == Controller::Backend::Detecting ? "Detecting" :
        state.backend == Controller::Backend::WindowsService ? "WindowsService" : "Portable";
    auto details = QStringLiteral("host.state phase=%1 backend=%2 available=%3").arg(phase, backend).arg(available);
    if (state.backend == Controller::Backend::WindowsService) {
        details += QStringLiteral(" installed=%1 active=%2 known=%3 upgrade=%4")
            .arg(state.serviceInstalled).arg(state.serviceActive).arg(state.serviceStatusKnown).arg(state.serviceUpgradeNeeded());
        using Companion = Aurora::Host::InstalledHostService::Companion;
        switch (state.serviceCompanion) {
        case Companion::Unknown: details += " companion=Unknown"; break;
        case Companion::Missing: details += " companion=Missing"; break;
        case Companion::Starting: details += " companion=Starting"; break;
        case Companion::Ready: details += " companion=Ready"; break;
        }
    }
    if (!state.error.isEmpty()) details += " reason=" + hostReason(state.error);
    if (lastHost == details) return;
    lastHost = details;
    append(details);
}

void DesktopLog::updateSource(const char *stage, const char *source, const char *event,
                              qint64 elapsedMs, const char *reason, qint64 offset, qint64 totalMs)
{
    auto line = QStringLiteral("update stage=%1 source=%2 event=%3 elapsedMs=%4 reason=%5 offset=%6")
               .arg(stage, source, event).arg(elapsedMs).arg(reason).arg(offset);
    if (totalMs >= 0) line += " totalMs=" + QString::number(totalMs);
    append(line);
}

void DesktopLog::stream(const char *stage, const char *result, std::optional<int> code)
{
    auto line = QStringLiteral("stream stage=%1 result=%2").arg(stage, result);
    if (qstrcmp(stage, "CheckAccount") == 0 && qstrcmp(result, "started") == 0) {
        connection.start();
        phaseTime.start();
        perfTime.invalidate();
        poorNetwork = false;
    } else if (connection.isValid()) {
        line += QStringLiteral(" totalMs=%1").arg(connection.elapsed());
        if (qstrcmp(result, "entered") == 0) {
            line += QStringLiteral(" previousPhaseMs=%1").arg(phaseTime.restart());
            if (qstrcmp(stage, "Streaming") == 0) connection.invalidate();
        }
    }
    if (clock.isValid() && (qstrcmp(result, "Failed") == 0 || qstrcmp(result, "Timeout") == 0)) expand();
    if (code) line += " code=" + QString::number(*code);
    append(line);
}

void DesktopLog::sessionEnd(const char *reason, std::optional<int> exitCode, bool forced,
                            int commandError, StatusError relayError)
{
    auto line = QStringLiteral("stream.end reason=%1 forced=%2").arg(reason).arg(forced);
    if (exitCode) line += " exitCode=" + QString::number(*exitCode);
    if (commandError) line += " commandError=" + QString::number(commandError);
    if (relayError != StatusError::None)
        line += QStringLiteral(" relayError=%1 relayCode=%2").arg(errorLabel(relayError)).arg(int(relayError));
    append(line);
}

void DesktopLog::control(const Aurora::Stream::Control::Diagnostic &result)
{
    auto line = QStringLiteral("control operation=%1 status=%2 viaPlayback=%3")
        .arg(result.operation, result.status).arg(result.viaPlayback);
    if (result.exitCode) line += " exitCode=" + QString::number(*result.exitCode);
    if (result.detail) line += QStringLiteral(" detail=%1").arg(result.detail);
    append(line);
}
