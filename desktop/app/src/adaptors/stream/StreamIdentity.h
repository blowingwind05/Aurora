// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "StreamCommand.h"

#include <QSslConfiguration>

namespace Aurora::Stream {

std::optional<QSslConfiguration> readControllerIdentity(const QString &executable);
QByteArray readPin(const Command &command, const QString &hostId);
QByteArray readClientFingerprint(const QString &executable);

} // namespace Aurora::Stream
