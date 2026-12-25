// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "../host/LifecycleController.h"
#include "../tailscale/Status.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QMap>
#include <QQueue>
#include <QVariantMap>

namespace Aurora::Presence { enum class ScanStatus; }
namespace Aurora::Discovery::ServerInfo { enum class Status; }
namespace Aurora::Stream::Control { struct Diagnostic; }

// Owned by the desktop coordinator's event loop. Do not feed Qt messages,
// worker output, UI feedback, identifiers or request payloads into this log.
class DesktopLog final
{
public:
    static constexpr qint64 fileLimit = 2 * 1024 * 1024;
    static QString suggestedName(const QDateTime &time);
    void start(const QString &dataDirectory, const QString &version);
    ~DesktopLog();
    bool save(const QString &destination);
    void presenceListener(bool ipv4, bool ipv6);
    void incomingProbe(const QByteArray &trace, bool allowed, bool built, bool sent, int error, bool hosting);
    void beginPoll(const QString &stage);
    void exchange(quint64 id, int attempt, const char *kind, bool embedded, const char *status,
                  int code, qint64 channel, qint64 offer, qint64 reply, qint64 elapsed, qint64 total, int retry);
    // Fixed labels only, never URLs, headers or error strings.
    void updateSource(const char *stage, const char *source, const char *event,
                      qint64 elapsedMs, const char *reason, qint64 offset = 0, qint64 totalMs = -1);
    void performance(const QVariantMap &metrics, bool poor);

    void account(bool embedded, const aurora::tailscale::StatusResult &result);
    void profiles(aurora::tailscale::StatusError error, int count);
    void devices(bool lan, Aurora::Presence::ScanStatus status, int count);
    void embeddedDevices(aurora::tailscale::StatusError error, int errors, int count);
    void routes(Aurora::Discovery::ServerInfo::Status status, int count);
    void refresh(bool devices, const char *failure);
    void host(const Aurora::Host::LifecycleController::State &state, bool available);
    void stream(const char *stage, const char *result, std::optional<int> code = {});
    void sessionEnd(const char *reason, std::optional<int> exitCode, bool forced,
                    int commandError, aurora::tailscale::StatusError relayError);
    void control(const Aurora::Stream::Control::Diagnostic &result);

private:
    void poll(const QString &stage, const QString &details, bool failed);
    void append(const QString &event);
    QString path(int index) const;
    bool rotate();

    QString directory, version, lastHost;
    QByteArray startup;
    struct Summary {
        QString details;
        qint64 first = 0, last = 0, sum = 0, maximum = 0;
        int repeats = 0, measured = 0;
    };
    QElapsedTimer clock, connection, phaseTime, perfTime;
    QMap<QString, qint64> starts, failures;
    QMap<QString, Summary> summaries;
    QQueue<QPair<qint64, QString>> context;
    bool poorNetwork = false;
    int listenerState = -1, probeRows = 0, suppressedProbes = 0;
    qint64 probeWindow = 0;
    void flush(const QString &stage);
    void remember(const QString &line);
    void expand();
    void flushAll();
};
