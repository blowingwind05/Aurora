// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "ClipboardFiles.h"
#include <QUrl>
#include <memory>

namespace Aurora {
class ClipboardFileStore {
public:
    ClipboardFileStore();
    ~ClipboardFileStore();
    bool offer(const QList<QUrl>& urls);
    QList<ClipboardEntry> entries() const;
    bool receive(const QList<ClipboardEntry>& entries);
    QByteArray read(qint64 offset, int maxBytes, bool &ok);
    bool append(qint64 offset, const QByteArray& data);
    // Absolute paths in manifest order, including directories, valid until destruction.
    QStringList finish();

private:
    struct State;
    std::unique_ptr<State> state_;
};
}
