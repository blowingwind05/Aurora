#pragma once

#include "../AuroraStreamSessionProtocol.h"
#include <QByteArray>
#include <QDeadlineTimer>
#include <QStringList>
#include <functional>
#include <atomic>
#include <memory>
#include <QSet>
#include <QUuid>

// Created and armed by the media session, never by a CLI invocation.
// Activation and admission run on the owning SDL/Cocoa thread. Teardown
// may concurrently revoke the binding while a worker is authenticating.
class AuroraManualSafety
{
public:
    void activate(const QString& endpoint, const QString& uuid, const QString& sessionId, bool controllable)
    {
        if (!controllable || qgetenv(Aurora::StreamSession::SasAllowed) != "1" ||
            endpoint.isEmpty() || uuid.isEmpty() || sessionId.isEmpty() || !endpoint_.isEmpty()) return;
        endpoint_ = endpoint;
        uuid_ = uuid;
        session_ = sessionId;
    }

    bool active() const { return !ended_.load() && !endpoint_.isEmpty(); }
    void revoke() { ended_.store(true); }

    bool matches(const QStringList& args) const
    {
        return active() && args.size() == 5 && args[0] == "session-safety" && args[4] == "sas" &&
            args[1] == endpoint_ && args[2].compare(uuid_, Qt::CaseInsensitive) == 0 && args[3] == session_;
    }

    bool admit(const QUuid& token)
    {
        if (!active() || token.isNull() || consumed_.contains(token)) return false;
        consumed_.insert(token);
        return true;
    }

private:
    QString endpoint_, uuid_, session_;
    QSet<QUuid> consumed_;
    std::atomic_bool ended_{false};
};

struct AuroraPairedControlResult
{
    int exitCode;
    QByteArray output;
};

// Arguments start with the operation name, followed by the existing CLI arguments.
// Call synchronously on a Qt thread with an event dispatcher in the running AuroraStream app.
// Output is the payload or an optional diagnostic, without a CLI line terminator.
// Opting in for privacy-appearance read returns the "png\n" prefix and raw bytes for a PNG.
// The deadline covers all requests. The predicate runs on the calling thread and stays true once cancelled.
AuroraPairedControlResult runAuroraPairedControl(const QStringList& arguments, bool binaryImage = false,
    QDeadlineTimer deadline = QDeadlineTimer::Forever, std::function<bool()> cancelled = {},
    const AuroraManualSafety* manual = nullptr);
