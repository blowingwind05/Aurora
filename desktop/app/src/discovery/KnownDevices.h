// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "Discovery.h"

namespace Aurora::Discovery {

// Read the existing account- and node-scoped presence identities.
KnownIdentities readKnownDevices(const QString &dataDirectory, const NetworkSnapshot &network);

// Call after validating live presence against the current account and node.
KnownIdentities rememberKnownDevices(const QString &dataDirectory, const NetworkSnapshot &network,
                                    const QList<PresentDevice> &live);

// Forget local discovery history only. Include aliases missing from the current roster.
bool forgetKnownDevice(const QString &dataDirectory, const NetworkSnapshot &network,
                       const QString &peerId, const QUuid &expected, const QSet<QUuid> &online);

QUuid readOrCreatePresenceIdentity(const QString &dataDirectory);

}
