// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "ClipboardFiles.h"
#include <QJsonObject>
#include <QMimeData>
#include <QObject>
#include <memory>
#include <functional>

namespace Aurora {
// One peer, one lease. All clipboard access runs on the GUI thread.
struct ClipboardAccess {
    std::function<qint64()> revision;
    std::function<const QMimeData *()> read;
    std::function<void(QMimeData *)> write;
    std::function<bool(const QMimeData *)> concealed;
    std::function<bool(const QList<ClipboardEntry> &,const QByteArray &,Materialize)> offer;
};
class ClipboardEndpoint final : public QObject {
public:
    explicit ClipboardEndpoint(QObject *parent = nullptr);
    explicit ClipboardEndpoint(ClipboardAccess access, QObject *parent = nullptr);
    ~ClipboardEndpoint() override;
    QJsonObject exchange(const QJsonObject &params, QByteArray *body = nullptr);
    bool hasWork() const;
    int window() const;
    void cancel();
    std::function<void()> wake;
private:
    struct State;
    std::shared_ptr<State> state_;
};
}
