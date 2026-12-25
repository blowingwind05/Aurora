// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "Discovery.h"
#include "StreamCommand.h"
#include "aurora_presence.h"

#include <QByteArray>
#include <QHash>
#include <QFileInfo>
#include <QDateTime>
#include <QObject>
#include <QPointer>

namespace Aurora::Wallpaper {

inline constexpr int MaxPreviewBytes = AURORA_WALLPAPER_MAX_BYTES;
inline constexpr int MaxPreviewEdge = AURORA_WALLPAPER_MAX_EDGE;

// dataDirectory is the Aurora application-data directory. For tailnet devices,
// pass the same authenticated account used to build the merged device catalog.
QString previewCachePath(const QString &dataDirectory, const Discovery::Device &device,
                         const Discovery::NetworkSnapshot *network = nullptr);

// Returns a local cache file if a bounded, regular entry already exists.
QString existingPreviewPath(const QString &dataDirectory, const Discovery::Device &device,
                            const Discovery::NetworkSnapshot *network = nullptr);

// Full lowercase SHA-256 of bounded cache bytes, or empty on a miss.
QByteArray cachedRevision(const QString &directory, const QString &path);

struct FetchRequest
{
    quint64 authorization = 0;
    // Caller supplies the revalidated endpoint and host ID with an existing Moonlight pin.
    Stream::Route pinnedRoute;
    // Keep the embedded relay lease alive here. Destroying the token revokes the route.
    QPointer<QObject> routeLifetime;
    // An authenticated ClientGrant can precede the player's first saved certificate.
    bool sessionGrant = false;
};

enum class FetchResult { Updated, Unchanged, Cancelled, TimedOut, Unavailable, InvalidResponse, CacheWriteFailed };

inline constexpr int RefreshIntervalMs = AURORA_WALLPAPER_REFRESH_MS;

// Throttle a failed revision, but let a new announcement bypass the old deadline.
class PreviewSchedule {
public:
    void expire(qint64 now) {
        for (auto it = deadlines.begin(); it != deadlines.end(); ) {
            if (it->until <= now) it = deadlines.erase(it);
            else ++it;
        }
    }
    qint64 due(const QString &path, const QByteArray &revision = {}) const {
        const auto it = deadlines.constFind(path);
        return it != deadlines.cend() && (revision.isEmpty() || revision == it->revision) ? it->until : 0;
    }
    void started(const QString &path, qint64 now, const QByteArray &revision = {}, bool missing = false) {
        deadlines.insert(path, {now + (missing ? 15000 : RefreshIntervalMs), now + RefreshIntervalMs, revision});
    }
    void succeeded(const QString &path) {
        auto it = deadlines.find(path);
        if (it != deadlines.end()) it->until = it->regular;
    }
    void cancel(const QString &path) { deadlines.remove(path); }
    bool matches(const QString &directory, const QString &path, const QByteArray &revision) {
        if (revision.isEmpty()) return false;
        const QFileInfo file(path);
        if (!file.isFile() || file.isSymLink()) {
            cached.remove(path);
            return false;
        }
        auto &entry = cached[path];
        if (entry.size != file.size() || entry.modified != file.lastModified())
            entry = {file.size(), file.lastModified(), cachedRevision(directory, path).left(16)};
        return entry.revision == revision;
    }
    void updated(const QString &path) { cached.remove(path); }
private:
    struct Deadline { qint64 until, regular; QByteArray revision; };
    struct Cached { qint64 size = -1; QDateTime modified; QByteArray revision; };
    QHash<QString, Deadline> deadlines;
    QHash<QString, Cached> cached;
};

// Own and call this object on the coordinator's Qt event-loop thread.
class PreviewClient final : public QObject
{
    Q_OBJECT

public:
    explicit PreviewClient(QString dataDirectory, QString streamProgram, QObject *parent = nullptr);

    // Call synchronously on availability changes. Advance the epoch when provider,
    // account, device catalog or trust changes. Zero means fetching is disabled.
    quint64 setContext(quint64 epoch, bool enabled);

    // Accepts one fetch at a time. A nonzero request ID gets a finished signal.
    // Retain authorization across async route preparation, then pass it here.
    quint64 start(const Discovery::Device &device, const Discovery::NetworkSnapshot *network,
                  const FetchRequest &request);
    void cancel(quint64 request);

signals:
    void finished(quint64 request, Aurora::Wallpaper::FetchResult result);

private:
    struct Attempt;

    void launch(Attempt *attempt, const Stream::Route &route);
    bool collect(Attempt *attempt);
    void responseFinished(Attempt *attempt);
    void complete(Attempt *attempt, FetchResult result);

    const QString dataDirectory_;
    const QString streamProgram_;
    Attempt *active_ = nullptr;
    quint64 epoch_ = 0;
    quint64 authorization_ = 0;
    quint64 nextRequest_ = 0;
    bool enabled_ = false;
};

} // namespace Aurora::Wallpaper

Q_DECLARE_METATYPE(Aurora::Wallpaper::FetchResult)
