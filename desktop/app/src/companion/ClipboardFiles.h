// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QByteArray>
#include <QList>
#include <QStringList>
#include <functional>

namespace Aurora {
struct ClipboardEntry {
    QString path;
    qint64 size;
    bool directory;
};
using Materialize = std::function<QStringList()>;
bool offerClipboardFiles(const QList<ClipboardEntry> &entries, const QByteArray &marker, Materialize materialize);
}
