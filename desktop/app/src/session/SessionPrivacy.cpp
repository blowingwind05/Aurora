// SPDX-License-Identifier: GPL-3.0-only
#include "SessionSupervisor.h"

namespace Aurora::Session {
namespace {

using Discovery::Endpoint;

bool sameEndpoint(const Endpoint &a, const Endpoint &b)
{
    return a.port == b.port && a.address.protocol() == b.address.protocol() &&
        a.address.scopeId() == b.address.scopeId() && a.address == b.address;
}

} // namespace

bool SessionSupervisor::matchesControlRoute(const SessionControlRoute &route) const
{
    const auto &checked = route.revalidated;
    const auto &selected = route.selected;
    if (selected.viaEmbeddedTailnet != resolved_.viaEmbeddedTailnet ||
        !Discovery::sameHostIdentity(selected.id, resolved_.hostId)) {
        return false;
    }

    const Endpoint workerEndpoint{resolved_.address, quint16(resolved_.port)};
    if (!checked && route.pinnedPlayback) {
        if (!verifiesHostIdentity_ || resolved_.certificateSha256.size() != 32)
            return false;
        if (const auto *embedded = std::get_if<EmbeddedRoute>(&candidate_.route)) {
            return lease_ && lease_->isValid() && route.checkedRelay &&
                sameEndpoint(*route.checkedRelay, workerEndpoint) &&
                sameEndpoint(selected.endpoint, {embedded->address, Discovery::BundledSunshinePort});
        }
        return !route.checkedRelay && sameEndpoint(selected.endpoint, workerEndpoint);
    }
    if (!checked) {
        return selected.publicIpv6 && !selected.viaEmbeddedTailnet && !route.checkedRelay &&
            workerEndpoint.address.protocol() == QAbstractSocket::IPv6Protocol &&
            resolved_.certificateSha256.size() == 32 && sameEndpoint(selected.endpoint, workerEndpoint);
    }
    if (checked->status != Discovery::ServerInfo::Status::Complete || !checked->current ||
        checked->current->viaEmbeddedTailnet != selected.viaEmbeddedTailnet ||
        !Discovery::sameHostIdentity(selected.id, checked->current->id) ||
        !sameEndpoint(selected.endpoint, checked->current->endpoint)) {
        return false;
    }
    if (const auto *embedded = std::get_if<EmbeddedRoute>(&candidate_.route)) {
        return lease_ && lease_->isValid() && route.checkedRelay &&
            sameEndpoint(*route.checkedRelay, workerEndpoint) &&
            sameEndpoint(selected.endpoint, {embedded->address, Discovery::BundledSunshinePort});
    }
    return !route.checkedRelay && sameEndpoint(selected.endpoint, workerEndpoint);
}

bool SessionSupervisor::canUseSessionControls() const
{
    return controlRoute_ && (controlRoute_->revalidated || pinnedControlAvailable_);
}

bool SessionSupervisor::canQueryPrivacy() const
{
    return canUseSessionControls() && (!controlRoute_->revalidated ||
        controlRoute_->revalidated->current->supportsSessionPrivacy);
}

bool SessionSupervisor::canTurnOffPrivacyDisplay() const
{
    if (!controlRoute_)
        return false;
    const auto &check = controlRoute_->revalidated;
    return (check && check->current ? *check->current : controlRoute_->selected).supportsSessionPrivacyDisplayOff;
}

QVariant SessionSupervisor::privacyScreen() const
{
    return controls_.privacy().state();
}

QString SessionSupervisor::privacyScreenMessage() const
{
    return controls_.privacy().message();
}

QVariantMap SessionSupervisor::privacyAppearance() const
{
    return controls_.privacy().appearance();
}

void SessionSupervisor::refreshPrivacyScreen()
{
    controls_.privacy().refresh();
}

void SessionSupervisor::setPrivacyScreen(bool enabled)
{
    setPrivacyMode(enabled ? QStringLiteral("screensaver") : QStringLiteral("off"));
}

void SessionSupervisor::setPrivacyMode(const QString &mode)
{
    controls_.privacy().setMode(mode);
}

bool SessionSupervisor::requestPrivacyAppearance(const QString &action, const QUrl &image)
{
    return controls_.privacy().requestAppearance(action, image);
}

} // namespace Aurora::Session
