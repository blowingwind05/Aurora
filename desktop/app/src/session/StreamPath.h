// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QString>
#include <QUuid>
#include "aurora_route.h"

namespace Aurora::Session {

// Diagnostic state belongs to one playback attempt. Times use a monotonic clock.
struct StreamPath {
    QUuid attempt;
    bool embedded = false;
    quint64 pending = 0;
    qint64 requestedAt = 0;
    aurora_path_history_t history{};

    void reset(const QUuid &next, bool provider) {
        *this = {};
        attempt = next;
        embedded = provider;
    }

    enum class Observation { Ignored, Unchanged, Changed };
    Observation accept(const QUuid &active, bool provider, quint64 id, const QString &value, qint64 now) {
        if (active.isNull() || active != attempt || embedded != provider || !id || pending != id)
            return Observation::Ignored;
        pending = 0;
        const auto path = value.toLatin1();
        return aurora_path_observe(&history, path.constData(), path.size(), requestedAt, now)
            ? Observation::Changed : Observation::Unchanged;
    }

    bool expire(qint64 now) { return aurora_path_expire(&history, now); }
};

} // namespace Aurora::Session
