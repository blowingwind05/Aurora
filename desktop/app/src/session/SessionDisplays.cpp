// SPDX-License-Identifier: GPL-3.0-only
#include "SessionSupervisor.h"

namespace Aurora::Session {

QVariantMap SessionSupervisor::displayState() const
{
    return controls_.display().state();
}

bool SessionSupervisor::requestDisplay(const QString &operation, const QString &id)
{
    return controls_.display().requestDisplay(operation, id);
}

} // namespace Aurora::Session
