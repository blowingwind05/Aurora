// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QJsonObject>

namespace Aurora::Host {
inline QJsonObject rpcError(int code, const QString &message)
{
    return {{"error", QJsonObject{{"code", code}, {"message", message}}}};
}
inline QJsonObject rpcResult(const QJsonObject &result)
{
    return {{"result", result}};
}
QJsonObject companionFiles(const QString &root, const QString &method, const QJsonObject &params);
}
