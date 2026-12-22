// SPDX-License-Identifier: GPL-3.0-only
#include "NativeDesktop.h"
#include "ControlAdapter.h"
#include "StreamIdentity.h"

#include <algorithm>
#include <utility>

namespace {
using namespace Aurora::Discovery;
namespace Control = Aurora::Stream::Control;
using aurora::tailscale::EmbeddedStatusClient;

std::optional<Endpoint> relayEndpoint(const std::shared_ptr<aurora::tailscale::StreamLease> &relay)
{
    if (!relay)
        return {};
    return Endpoint{relay->address(), relay->port()};
}
}

void NativeDesktop::initializeDevicePower(const QString &runtime)
{
    if (!Aurora::Stream::isBundledStreamRuntime(runtime))
        return;
    powerRuntime = runtime;
    using namespace Aurora::Pairing::Client;
    powerExchange = std::make_unique<TailnetExchange>(tailnet.get());
    connect(powerExchange.get(), &TailnetExchange::finished, this, [this](quint64 id, const Result &result) {
        if (!devicePower || !id || devicePower->exchange != id) return;
        devicePower->exchange = 0;
        if (!ownsDevicePower() || result.status != Aurora::Pairing::Client::Status::ClientGranted ||
            result.pinnedSha256.size() != 32)
            return settleDevicePower(tr("无法验证被控端，请先连接设备后重试。"), true);
        devicePower->pin = result.pinnedSha256;
        if (!embeddedSelected) return sendCompanionPower();
        devicePower->relayRequest = tailnet->requestOpen(tailnetGeneration, devicePower->deviceId, devicePower->peerAddress);
        if (!devicePower->relayRequest)
            settleDevicePower(tr("无法建立设备电源操作的 Tailscale 通道。"), true);
    });
    powerAdapter = std::make_unique<Control::Adapter>();
    connect(powerAdapter.get(), &Control::Adapter::controlResult, this,
            [this](const Control::Diagnostic &result) { diagnostics.control(result); });
    connect(tailnet.get(), &EmbeddedStatusClient::openFinished, this, [this](quint64 generation, quint64 id, const auto &result) {
        if (!devicePower || devicePower->relayRequest != id)
            return;
        devicePower->relayRequest = 0;
        if (!ownsDevicePower() || generation != tailnetGeneration || !result.lease || !result.lease->isValid()) {
            if (!devicePower->pin.isEmpty()) return settleDevicePower(tr("无法建立设备电源操作的 Tailscale 通道。"), true);
            tryPowerRoute();
            return;
        }
        devicePower->relay = result.lease;
        if (!devicePower->pin.isEmpty()) return sendCompanionPower();
        checkPowerRoute();
    });
    connect(&localPresence->routeClient(), &ServerInfo::Client::checkFinished, this,
            [this](quint64 id, const ServerInfo::CheckResult &result) {
        if (!devicePower || devicePower->check != id)
            return;
        devicePower->check = 0;
        if (!ownsDevicePower() || result.status != ServerInfo::Status::Complete || !result.current) {
            tryPowerRoute();
            return;
        }

        const auto &attempt = *devicePower;
        const bool submitted = powerAdapter->start({attempt.token,
            attempt.action == "restart" ? Control::Operation::Restart : Control::Operation::Shutdown, powerRuntime,
            *attempt.selected, result, relayEndpoint(attempt.relay), attempt.relay, [this](const QUuid &token) {
                return ownsDevicePower() && devicePower->token == token;
            }});
        if (!submitted)
            settleDevicePower(tr("无法启动设备电源操作。"), true);
    });
    connect(powerAdapter.get(), &Control::Adapter::finished, this, [this](const QUuid &token, const Control::Result &result) {
        if (!devicePower || devicePower->token != token)
            return;
        if (result.status == Control::Status::Accepted) {
            settleDevicePower(devicePower->action == "restart" ? tr("被控端已确认重启请求。")
                                                                                     : tr("被控端已确认关机请求。"));
        } else if (result.status == Control::Status::PairingRequired) {
            settleDevicePower(tr("请先连接并完成设备配对。"), true);
        } else {
            settleDevicePower(tr("未收到被控端确认，请检查设备状态。"), true);
        }
    });
}

bool NativeDesktop::handleDevicePower(const QString &action, const QJsonObject &request)
{
    const auto operation = action.mid(QStringLiteral("device-power-").size());
    if (!action.startsWith(QLatin1String("device-power-")) ||
        (operation != "lock" && operation != "restart" && operation != "shutdown"))
        return false;
    if (!powerAdapter || devicePower || (connection && !connection->launched) || !tailnetStatus.account ||
        tailnetSwitch || tailnetConfirmation || tailnetVerification || request.value(QStringLiteral("deviceEpoch")).toInt(-1) != deviceEpoch ||
        !snapshot.value(QStringLiteral("windowVisible")).toBool())
        return true;

    const auto id = request.value(QStringLiteral("deviceId")).toString();
    const auto devices = visibleDevices(&localPresence->network(), &localPresence->lan(), &localPresence->tailnet());
    const auto selected = std::find_if(devices.cbegin(), devices.cend(), [&id](const Device &device) {
        return device.id == id && device.online && (device.supportsPower() || device.canQueryPower());
    });
    if (selected == devices.cend())
        return true;

    devicePower.emplace(DevicePowerAttempt{QUuid::createUuid(), id, *tailnetStatus.account, deviceEpoch,
        operation});
    for (const auto *route : {&selected->lan, &selected->tailnet}) {
        if (*route && (*route)->supportsPower)
            devicePower->routes.enqueue(**route);
    }
    refreshDeviceWallpapers();
    localPresence->setSessionActive(true);
    // The legacy HTTPS endpoint knows only restart and shutdown.
    if (operation != "lock" && selected->supportsPower())
        tryPowerRoute();
    else
        beginCompanionPower(*selected);
    return true;
}

void NativeDesktop::beginCompanionPower(const Device &device)
{
    const auto &network = localPresence->network();
    for (const auto &address : tailnetAddresses(device)) {
        if (embeddedSelected && address.protocol() != QAbstractSocket::IPv4Protocol) continue;
        const auto *peer = findTailnetPeer(&network, address);
        if (!peer || peer->id != device.id) continue;

        // The service omits the legacy HTTP power flag. Use the same authenticated
        // peer and short-lived controller authorization as playback, without starting video.
        auto &attempt = *devicePower;
        attempt.peerAddress = address;
        attempt.generation = tailnetGeneration;
        Aurora::Pairing::Client::Request request;
        request.epoch = attempt.generation;
        request.peerId = device.id;
        request.kind = Aurora::Pairing::RequestKind::ClientGrant;
        request.verifiedHost = device.tailnet ? *device.tailnet : *device.lan;
        request.verifiedHost.endpoint.address = address;
        request.leaseLifetime = this;
        request.streamProgram = powerRuntime;
        if (connection && connection->peerId == device.id)
            request.leasedRoute.certificateSha256 = connection->certificateSha256;
        attempt.exchange = powerExchange->start(std::move(request), network, attempt.account, embeddedSelected,
            [this, token = attempt.token] { return ownsDevicePower() && devicePower->token == token; });
        if (attempt.exchange) return;
        break;
    }
    settleDevicePower(tr("无法确认这台设备的电源操作地址。"), true);
}

void NativeDesktop::sendCompanionPower()
{
    auto &attempt = *devicePower;
    const auto identity = Aurora::Stream::readControllerIdentity(powerRuntime);
    const auto address = attempt.relay ? attempt.relay->address() : attempt.peerAddress;
    const quint16 port = attempt.relay ? attempt.relay->agentPort() : 43827;
    if (!identity || !port) return settleDevicePower(tr("无法连接被控端辅助服务。"), true);

    auto *client = new Aurora::CompanionClient(address.toString(), port, attempt.pin, *identity, this);
    attempt.client = client;
    const auto token = attempt.token;
    const auto action = attempt.action;
    connect(client, &Aurora::CompanionClient::connectionError, this, [this, token] {
        if (devicePower && devicePower->token == token)
            settleDevicePower(tr("未收到被控端确认，请检查设备状态。"), true);
    });
    connect(client, &Aurora::CompanionClient::connected, this, [this, client, token, action] {
        // Never replay a power command on reconnect, even when the acknowledgement was lost.
        client->requestPower(action, [this, token] {
            return ownsDevicePower() && devicePower->token == token &&
                   (!devicePower->relay || devicePower->relay->isValid());
        }, [this, token, action](bool accepted, QString error) {
            if (!devicePower || devicePower->token != token) return;
            if (accepted)
                settleDevicePower(action == "lock" ? tr("被控端已确认锁屏请求。") : action == "restart" ? tr("被控端已确认重启请求。") : tr("被控端已确认关机请求。"));
            else
                settleDevicePower(error == "unsupported" ? tr("被控端不支持远程电源操作。")
                                                         : tr("未收到被控端确认，请检查设备状态。"), true);
        });
    });
    client->start();
}

bool NativeDesktop::ownsDevicePower() const
{
    if (devicePower && !devicePower->peerAddress.isNull()) {
        const auto *peer = findTailnetPeer(&localPresence->network(), devicePower->peerAddress);
        if (devicePower->generation != tailnetGeneration || !peer || peer->id != devicePower->deviceId ||
            tailnetSwitch || tailnetConfirmation || tailnetVerification) return false;
    }
    return devicePower && tailnetStatus.account == devicePower->account && deviceEpoch == devicePower->epoch &&
        std::any_of(tailnetStatus.peers.cbegin(), tailnetStatus.peers.cend(), [this](const auto &peer) {
            return peer.nodeId == devicePower->deviceId;
        });
}

void NativeDesktop::tryPowerRoute()
{
    if (!ownsDevicePower() || devicePower->routes.isEmpty()) {
        settleDevicePower(tr("无法确认这台设备的电源操作地址。"), true);
        return;
    }
    auto &attempt = *devicePower;
    attempt.relay.reset();
    attempt.selected = attempt.routes.dequeue();
    if (attempt.selected->viaEmbeddedTailnet) {
        attempt.relayRequest = tailnet->requestOpen(tailnetGeneration, attempt.deviceId, attempt.selected->endpoint.address);
        if (!attempt.relayRequest)
            settleDevicePower(tr("无法建立设备电源操作的 Tailscale 通道。"), true);
    } else {
        checkPowerRoute();
    }
}

void NativeDesktop::checkPowerRoute()
{
    auto &attempt = *devicePower;
    attempt.check = localPresence->routeClient().revalidate(*attempt.selected, relayEndpoint(attempt.relay), RouteRequirement::Power);
    if (!attempt.check)
        settleDevicePower(tr("Aurora 正在处理另一项设备操作，请重试。"), true);
}

void NativeDesktop::settleDevicePower(const QString &message, bool failed)
{
    auto prior = std::exchange(devicePower, std::nullopt);
    if (!prior)
        return;
    if (prior->client) {
        const char *operation = prior->action == "lock" ? "Lock" : prior->action == "restart" ? "Restart" : "Shutdown";
        diagnostics.control({operation, message.isEmpty() ? "Cancelled" : failed ? "Unconfirmed" : "Accepted",
                             "companion", {}, false});
    }
    if (prior->exchange) powerExchange->cancel(prior->exchange);
    if (prior->client) {
        prior->client->stop();
        prior->client->deleteLater();
    }
    powerAdapter->cancel(prior->token);
    if (prior->check)
        localPresence->routeClient().cancel(prior->check);
    if (prior->relayRequest)
        tailnet->cancelOpen(prior->relayRequest);
    localPresence->setSessionActive(bool(connection));
    if (!message.isEmpty()) {
        snapshot.insert(QStringLiteral("refreshFeedback"), message);
        snapshot.insert(QStringLiteral("refreshFailed"), failed);
        snapshot.insert(QStringLiteral("deviceRefreshResult"), false);
        snapshot.insert(QStringLiteral("refreshRevision"), snapshot.value(QStringLiteral("refreshRevision")).toInt() + 1);
        emit stateChanged(snapshot);
    }
}
