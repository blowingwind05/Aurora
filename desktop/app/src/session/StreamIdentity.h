// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "StreamCommand.h"

#include <QSslConfiguration>
#include <functional>

namespace Aurora::Stream {

std::optional<QSslConfiguration> readControllerIdentity(const QString &executable);
QByteArray readPin(const QString &executable, const QString &hostId);
QByteArray readClientFingerprint(const QString &executable);

enum class HostTrust { Trusted, NeedsPairing, Mismatch, Unverified, StartFailed };
HostTrust hostTrust(const QString &executable, const QString &hostId, const QByteArray &expected);

class StreamProcess;
bool startLegacyTrustCheck(StreamProcess &worker, const QString &executable, const Route &route,
                           QObject *context, std::function<void(HostTrust)> done);

} // namespace Aurora::Stream
