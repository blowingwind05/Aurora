// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QHostAddress>
#include <QString>

struct HostNetworkInfo
{
    QString networkAdapter;
    QString lanIp;
    QString defaultGateway;
    QString tailscaleInterface;
    QString ipv6Address;
};

HostNetworkInfo readHostNetworkInfo(const QHostAddress &preferredLan, const QHostAddress &tailscaleAddress);
