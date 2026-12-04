// SPDX-License-Identifier: GPL-3.0-only
#include "NativeDesktop.h"

#include <QRegularExpression>

#include <algorithm>
#include <utility>

namespace {
using Aurora::Pairing::EmbeddedHostContext;
using Aurora::Pairing::EmbeddedPairingHost;
using Aurora::Pairing::EnrollmentResult;
using Aurora::Pairing::Provider;
using Aurora::Host::LifecycleController;
using aurora::tailscale::BackendState;

bool hasValidHostIdentity(const LifecycleController::State &state)
{
    return state.phase == LifecycleController::Phase::Ready && !state.settingsSession.isEmpty() &&
        state.adminIdentity.port && state.adminIdentity.certificateSha256.size() == 32;
}

bool isManual(const Aurora::Host::PendingPairing &row)
{
    static const QRegularExpression automatic(QStringLiteral(R"(\Aaurora-[0-9a-f]{32}\z)"));
    return !automatic.match(row.name).hasMatch();
}

bool samePending(const Aurora::Host::PendingPairing &a, const Aurora::Host::PendingPairing &b)
{
    return a.id == b.id && a.name == b.name && a.address == b.address &&
        a.sourceIpv4 == b.sourceIpv4 && a.sourcePort == b.sourcePort;
}

template <class Host>
void startPairingHostWhenReady(Host &listener, QElapsedTimer &retry, bool forceRetry)
{
    using Phase = typename Host::Phase;
    if (listener.phase() == Phase::Failed && (forceRetry || retry.hasExpired(15000)))
        listener.stop();
    if (listener.phase() == Phase::Stopped) {
        retry.start();
        listener.start();
    }
}
}

void NativeDesktop::initializePairingHost()
{
    if (!host)
        return;
    hostGrantExpirationRetry.setSingleShot(true);
    connect(&hostGrantExpirationRetry, &QTimer::timeout, this, &NativeDesktop::expireHostClientGrants);
    if (tailnet && tailnet->isAvailable()) {
        embeddedPairingHost = std::make_unique<EmbeddedPairingHost>(*tailnet, *host, [this] {
            return embeddedSelected ? pairingHostContext : std::nullopt;
        });
        connect(embeddedPairingHost.get(), &EmbeddedPairingHost::stateChanged, this,
                &NativeDesktop::publishHostState, Qt::QueuedConnection);
    }
#ifdef Q_OS_WIN
    if (hasSystemRuntime) {
        using Aurora::Pairing::SystemPairingContext;
        using Aurora::Pairing::SystemPairingCoordinator;
        systemPairingHost = std::make_unique<SystemPairingCoordinator>(*host, [this]() -> std::optional<SystemPairingContext> {
            if (embeddedSelected || !pairingHostContext || pairingHostContext->scope.provider != Provider::System)
                return std::nullopt;
            const auto &context = *pairingHostContext;
            return SystemPairingContext{context.enrollment, context.scope, context.account, context.localAddress,
                                        context.accountEpoch, context.sunshineSession};
        });
        connect(systemPairingHost.get(), &SystemPairingCoordinator::stateChanged, this,
                &NativeDesktop::publishHostState, Qt::QueuedConnection);
    }
#endif
}

void NativeDesktop::refreshPairingHost(bool confirmed)
{
    const bool useEmbedded = embeddedSelected && bool(embeddedPairingHost);
#ifdef Q_OS_WIN
    const bool useSystem = !embeddedSelected && bool(systemPairingHost);
#else
    constexpr bool useSystem = false;
#endif
    if (!useEmbedded && !useSystem)
        return;
    const auto state = host->state();
    if (exitAfterSession || tailnetStatus.state != BackendState::Connected || !tailnetStatus.account ||
        tailnetStatus.localAddress.isNull() ||
        (useEmbedded && tailnetStatus.localAddress.protocol() != QAbstractSocket::IPv4Protocol) ||
        !hasValidHostIdentity(state)) {
        retirePairingHost();
        return;
    }

    const auto &account = *tailnetStatus.account;
    EmbeddedHostContext next;
    next.scope = {useEmbedded ? Provider::Embedded : Provider::System, account.ownerId, account.nodeId, state.adminIdentity.port,
                  state.adminIdentity.certificateSha256};
    next.account = account;
    next.localAddress = tailnetStatus.localAddress;
    next.accountEpoch = quint64(deviceEpoch);
    next.helperGeneration = tailnetGeneration;
    next.sunshineSession = state.settingsSession;
    const bool same = pairingHostContext && pairingHostContext->accountEpoch == next.accountEpoch &&
        pairingHostContext->sunshineSession == next.sunshineSession &&
        pairingHostContext->localAddress == next.localAddress &&
        Aurora::Pairing::approvalId(pairingHostContext->scope) == Aurora::Pairing::approvalId(next.scope);
    if (pairingHostContext && pairingHostContext->enrollment == EnrollmentResult::Approved &&
        pairingHostContext->sunshineSession == next.sunshineSession &&
        (pairingHostContext->accountEpoch != next.accountEpoch || !(pairingHostContext->account == next.account) ||
         Aurora::Pairing::approvalId(pairingHostContext->scope) != Aurora::Pairing::approvalId(next.scope))) {
        scheduleHostGrantExpiration(next.sunshineSession);
    }
    next.enrollment = same && !confirmed ? pairingHostContext->enrollment
        : Aurora::Pairing::enrollLocalHost(directory, next.scope, confirmed);
    pairingHostContext = std::move(next);
    if (embeddedPairingHost)
        embeddedPairingHost->contextChanged();
#ifdef Q_OS_WIN
    if (systemPairingHost)
        systemPairingHost->contextChanged();
#endif

    if (pairingHostContext->enrollment != EnrollmentResult::Approved || !pendingHostGrantExpiration.isEmpty() ||
        tailnetBusy || pendingAdvertisement ||
        (connection && !connection->launched))
        return;
    if (useEmbedded)
        startPairingHostWhenReady(*embeddedPairingHost, pairingHostRetry, !same || confirmed);
#ifdef Q_OS_WIN
    if (useSystem)
        startPairingHostWhenReady(*systemPairingHost, pairingHostRetry, !same || confirmed);
#endif
}

void NativeDesktop::retirePairingHost(bool expireGrants)
{
    const auto previous = std::exchange(pairingHostContext, std::nullopt);
    if (embeddedPairingHost && embeddedPairingHost->phase() != EmbeddedPairingHost::Phase::Stopped)
        embeddedPairingHost->stop();
#ifdef Q_OS_WIN
    if (systemPairingHost && systemPairingHost->phase() != Aurora::Pairing::SystemPairingCoordinator::Phase::Stopped)
        systemPairingHost->stop();
#endif
    if (expireGrants && previous && previous->enrollment == EnrollmentResult::Approved)
        scheduleHostGrantExpiration(previous->sunshineSession);
}

void NativeDesktop::scheduleHostGrantExpiration(const QString &session)
{
    if (!hasValidHostIdentity(host->state()) || host->state().settingsSession != session)
        return;
    pendingHostGrantExpiration = session;
    if (!hostGrantExpirationInFlight)
        hostGrantExpirationRetry.start(0);
}

void NativeDesktop::expireHostClientGrants()
{
    if (hostGrantExpirationInFlight || pendingHostGrantExpiration.isEmpty())
        return;
    if (!hasValidHostIdentity(host->state()) || host->state().settingsSession != pendingHostGrantExpiration) {
        pendingHostGrantExpiration.clear();
        refreshPairingHost();
        return;
    }

    const auto session = pendingHostGrantExpiration;
    hostGrantExpirationInFlight = host->approvePairing(session,
        Aurora::Host::SupervisorPairingApproval::expireClientGrants(),
        [this, session](const auto &result) {
            hostGrantExpirationInFlight = false;
            const bool olderHost = result.error == Aurora::Host::HostAdminClient::Error::HttpStatus &&
                result.httpStatus == 404;
            if (pendingHostGrantExpiration == session && (result || olderHost))
                pendingHostGrantExpiration.clear();
            if (!pendingHostGrantExpiration.isEmpty())
                hostGrantExpirationRetry.start(250);
            else
                refreshPairingHost();
        });
    if (!hostGrantExpirationInFlight)
        hostGrantExpirationRetry.start(250);
}

QString NativeDesktop::pairingHostConfirmation() const
{
    if (!pairingHostContext || pairingHostContext->enrollment != EnrollmentResult::NeedsConfirmation)
        return {};
    return pairingHostContext->sunshineSession + QLatin1Char('/') + QString::number(pairingHostContext->accountEpoch);
}

QString NativeDesktop::pairingHostFeedback() const
{
    if (!pairingHostContext)
        return {};
    switch (pairingHostContext->enrollment) {
    case EnrollmentResult::NeedsConfirmation:
        return tr("账号或被控证书已变更，请确认当前账号的设备访问权限。");
    case EnrollmentResult::Unavailable:
        return tr("暂时无法读取本机自动配对授权。");
    case EnrollmentResult::Approved:
#ifdef Q_OS_WIN
        if (pairingHostContext->scope.provider == Provider::System)
            return systemPairingHost ? systemPairingHost->error() : QString{};
#endif
        return embeddedPairingHost ? embeddedPairingHost->error() : QString{};
    }
    return {};
}

void NativeDesktop::readManualPairings()
{
    if (!host || !hostSettings || hostSettingsSession.isEmpty() ||
        !snapshot.value(QStringLiteral("windowVisible")).toBool())
        return;
    const auto session = hostSettingsSession;
    host->readPendingPairings(session, [this, session](Aurora::Host::HostAdminClient::PendingResult result) {
        if (session != hostSettingsSession || !result)
            return;
        auto &rows = result.pairings;
        rows.erase(std::remove_if(rows.begin(), rows.end(), [](const auto &row) { return !isManual(row); }), rows.end());
        const bool same = std::equal(rows.cbegin(), rows.cend(), manualPairings.cbegin(), manualPairings.cend(), samePending);
        if (!same) {
            manualPairings = std::move(rows);
            publishHostState();
        }
    });
}

void NativeDesktop::approveManualPairing(const QJsonObject &request)
{
    using Aurora::Host::HostAdminClient;
    using Aurora::Host::SupervisorPairingApproval;
    const auto id = request.value(QStringLiteral("pairingId")).toString();
    const auto pin = request.value(QStringLiteral("pin")).toString();
    static const QRegularExpression fourDigits(QStringLiteral(R"(\A[0-9]{4}\z)"));
    if (!fourDigits.match(pin).hasMatch()) {
        hostSettingsFeedback = tr("请输入主控端显示的四位 PIN。");
        publishHostState();
        return;
    }
    const auto selected = std::find_if(manualPairings.cbegin(), manualPairings.cend(), [&id](const auto &row) {
        return row.id == id;
    });
    if (selected == manualPairings.cend())
        return;
    const auto session = hostSettingsSession;
    const auto expected = *selected;
    if (!host->readPendingPairings(session, [this, session, expected, pin](HostAdminClient::PendingResult result) {
        if (session != hostSettingsSession)
            return;
        const auto count = std::count_if(result.pairings.cbegin(), result.pairings.cend(), [&expected](const auto &row) {
            return isManual(row) && samePending(row, expected);
        });
        if (!result || count != 1 || !host->approvePairing(session,
                SupervisorPairingApproval::authorized(expected.id, pin, QStringLiteral("Moonlight")),
                [this, session](HostAdminClient::ApprovalResult reply) {
                    if (session != hostSettingsSession)
                        return;
                    hostSettingsFeedback = reply ? tr("Moonlight 已配对。") : reply.message;
                    readManualPairings();
                    publishHostState();
                })) {
            hostSettingsFeedback = tr("配对请求已失效。请在主控端重新发起配对。");
            readManualPairings();
            publishHostState();
        }
    })) {
        hostSettingsFeedback = tr("Sunshine 正在处理另一项操作。请稍后重试。");
        publishHostState();
        return;
    }
    publishHostState();
}
