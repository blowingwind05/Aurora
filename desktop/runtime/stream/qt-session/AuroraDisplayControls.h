// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "../AuroraStreamSessionProtocol.h"

#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSize>
#include <QStringList>
#include <QVariantMap>

#include <algorithm>
#include <limits>
#include <optional>
#include <utility>

namespace AuroraDisplayControls {

struct VideoFormat {
    int width = 0;
    int height = 0;
    int fps = 0;

    bool valid() const
    {
        return width >= 320 && width <= 7680 && width % 2 == 0 &&
            height >= 200 && height <= 4320 && height % 2 == 0 &&
            fps >= 30 && fps <= 240;
    }

    bool operator==(const VideoFormat& other) const
    {
        return width == other.width && height == other.height && fps == other.fps;
    }

    QStringList arguments() const
    {
        return {QString::number(width), QString::number(height), QString::number(fps)};
    }
};

inline VideoFormat videoFormat(const QVariantMap& state)
{
    return {state.value(QStringLiteral("videoWidth")).toInt(), state.value(QStringLiteral("videoHeight")).toInt(),
            state.value(QStringLiteral("videoFps")).toInt()};
}

inline VideoFormat activeDisplayVideoFormat(const QVariantMap& state, int fps)
{
    const auto active = state.value(QStringLiteral("activeDisplayId")).toString();
    const auto displays = state.value(QStringLiteral("displays")).toList();
    for (const auto& entry : displays) {
        const auto display = entry.toMap();
        if (display.value(QStringLiteral("id")).toString() == active &&
            display.value(QStringLiteral("ready")).toBool()) {
            return {display.value(QStringLiteral("width")).toInt(),
                    display.value(QStringLiteral("height")).toInt(), fps};
        }
    }
    return {};
}

inline QSize resolutionPreset(const QString& resolution)
{
    if (resolution == QLatin1String("1280x720")) return {1280, 720};
    if (resolution == QLatin1String("1920x1080")) return {1920, 1080};
    if (resolution == QLatin1String("2560x1440")) return {2560, 1440};
    if (resolution == QLatin1String("3840x2160")) return {3840, 2160};
    return {};
}

inline QSize videoSizeForPreset(const QSize& source, const QSize& preset)
{
    if (source.isEmpty() || preset.isEmpty())
        return {};
    // Fit the preset height within the encoder's frame limits, preserving the source ratio.
    const double minimumScale = std::max(320.0 / source.width(), 200.0 / source.height());
    const double maximumScale = std::min(7680.0 / source.width(), 4320.0 / source.height());
    if (minimumScale > maximumScale)
        return {};
    const double scale = std::clamp(double(preset.height()) / source.height(), minimumScale, maximumScale);
    const int width = qRound(source.width() * scale / 2) * 2;
    const int height = qRound(source.height() * scale / 2) * 2;
    return QSize(width, height);
}

inline VideoFormat requestedVideoFormat(const QString& resolution, int fps, VideoFormat source)
{
    if (resolution == QLatin1String("host") || resolution.isEmpty())
        return {source.width & ~1, source.height & ~1, fps};
    const auto size = videoSizeForPreset({source.width, source.height}, resolutionPreset(resolution));
    return {size.width(), size.height(), fps};
}

inline std::optional<quint32> frameNumber(const QJsonValue& value)
{
    const double number = value.toDouble(-1);
    if (!(number >= 0 && number <= std::numeric_limits<quint32>::max()))
        return {};
    const auto integer = static_cast<quint32>(number);
    return number == integer ? std::optional<quint32>(integer) : std::nullopt;
}

inline QString displayId(const QJsonValue& value)
{
    const double number = value.toDouble();
    if (number >= 1 && number <= std::numeric_limits<quint32>::max() &&
        number == static_cast<quint32>(number))
        return QString::number(static_cast<quint32>(number));
    const auto id = value.toString();
    return id.toUInt() && id == QString::number(id.toUInt()) ? id : QString();
}

inline QVariantMap snapshot(const QByteArray& response)
{
    if (response.isEmpty() || response.size() > Aurora::StreamSession::DisplaySnapshotMaxBytes)
        return {};
    const auto object = QJsonDocument::fromJson(response).object();
    const auto status = object.value(QStringLiteral("status")).toString();
    const auto outputs = object.value(QStringLiteral("displays")).toArray();
    const auto selected = displayId(object.value(QStringLiteral("activeDisplayId")));
    if (status.isEmpty() || outputs.isEmpty() || outputs.size() > 32 ||
        !object.value(QStringLiteral("canCreate")).isBool())
        return {};

    QVariantList displays;
    QSet<QString> seen;
    QString active;
    for (const auto& entry : outputs) {
        const auto display = entry.toObject();
        const auto id = displayId(display.value(QStringLiteral("id")));
        const auto kind = display.value(QStringLiteral("kind")).toString();
        const auto ready = display.value(QStringLiteral("ready"));
        const auto removable = display.value(QStringLiteral("removable"));
        const auto name = display.value(QStringLiteral("name")).toString().trimmed();
        if (id.isEmpty() || seen.contains(id) || !ready.isBool() || !removable.isBool() ||
            name.isEmpty() || name.size() > 128 || (kind != QStringLiteral("physical") && kind != QStringLiteral("virtual")))
            return {};
        seen.insert(id);
        if (id == selected && ready.toBool())
            active = id;

        QVariantMap item{
            {QStringLiteral("id"), id},
            {QStringLiteral("name"), name},
            {QStringLiteral("kind"), kind},
            {QStringLiteral("ready"), ready.toBool()},
            {QStringLiteral("selectable"), ready.toBool() &&
                display.value(QStringLiteral("selectable")).toBool()},
            {QStringLiteral("aspectBlocked"), display.value(QStringLiteral("selectBlockReason")) ==
                QStringLiteral("incompatible-aspect")},
            {QStringLiteral("removable"), kind == QStringLiteral("virtual") && removable.toBool()},
        };
        const auto width = display.value(QStringLiteral("width")).toInt();
        const auto height = display.value(QStringLiteral("height")).toInt();
        const auto rate = display.value(QStringLiteral("refreshRate")).toDouble();
        if (width > 0 && height > 0) {
            item.insert(QStringLiteral("width"), width);
            item.insert(QStringLiteral("height"), height);
            item.insert(QStringLiteral("resolution"), QStringLiteral("%1 × %2").arg(width).arg(height));
        }
        if (rate > 0 && rate <= 1000)
            item.insert(QStringLiteral("refreshRate"), QStringLiteral("%1 Hz").arg(rate));
        displays.push_back(item);
    }
    QVariantMap result{{QStringLiteral("status"), status},
                       {QStringLiteral("displays"), displays},
                       {QStringLiteral("activeDisplayId"), active},
                       {QStringLiteral("canSelect"), object.value(QStringLiteral("canSelect")).toBool()},
                       {QStringLiteral("canCreate"), object.value(QStringLiteral("canCreate")).toBool()},
                       {QStringLiteral("canConfigure"), !active.isEmpty() &&
                            object.value(QStringLiteral("canConfigure")).toBool()}};
    const QStringList formatKeys{QStringLiteral("videoWidth"), QStringLiteral("videoHeight"), QStringLiteral("videoFps")};
    if (object.contains(formatKeys[0]) || object.contains(formatKeys[1]) || object.contains(formatKeys[2])) {
        QVariantMap format;
        for (const auto& key : formatKeys) {
            const auto value = frameNumber(object.value(key));
            if (!value || !*value || *value > 16384)
                break;
            format.insert(key, static_cast<int>(*value));
        }
        if (format.size() == formatKeys.size())
            for (auto item = format.cbegin(); item != format.cend(); ++item)
                result.insert(item.key(), item.value());
    }
    const auto generation = frameNumber(object.value(QStringLiteral("switchGeneration")));
    if (generation && *generation)
        result.insert(QStringLiteral("switchGeneration"), *generation);
    const auto affected = displayId(object.value(QStringLiteral("displayId")));
    if (!affected.isEmpty())
        result.insert(QStringLiteral("displayId"), affected);
    const auto failed = displayId(object.value(QStringLiteral("failedDisplayId")));
    if (!failed.isEmpty())
        result.insert(QStringLiteral("failedDisplayId"), failed);
    const auto pending = object.value(QStringLiteral("pendingDisplayId"));
    if (!pending.isUndefined() && !pending.isNull()) {
        const auto pendingId = displayId(pending);
        const auto firstFrame = object.value(QStringLiteral("firstFrame"));
        const auto frame = frameNumber(firstFrame);
        if ((pendingId == selected && !object.value(QStringLiteral("canConfigure")).toBool()) ||
            !seen.contains(pendingId) || !generation || !*generation ||
            (!firstFrame.isUndefined() && !firstFrame.isNull() && !frame)) {
            result.insert(QStringLiteral("switchUnconfirmed"), true);
            result.insert(QStringLiteral("canSelect"), false);
            result.insert(QStringLiteral("canConfigure"), false);
        } else {
            result.insert(QStringLiteral("pendingDisplayId"), pendingId);
            if (frame)
                result.insert(QStringLiteral("firstFrame"), *frame);
        }
    }
    return result;
}

enum class SwitchProgress { Poll, Present, Applied, Rejected, Uncertain, Unsupported };

// Display-off reports topology success before the capture worker presents the replacement output.
class PrivacyDisplayRefresh {
public:
    void begin(const QString& previous, bool displayOff)
    {
        previous_ = previous;
        restoring_ = !displayOff && displayOff_;
        displayOff_ = displayOff;
        awaitingBaseline_ = displayOff && previous.isEmpty();
        settledTopology_.clear();
        deadline_.setRemainingTime(10000);
    }

    bool pending() const { return !deadline_.hasExpired(); }
    void clear()
    {
        deadline_.setRemainingTime(0);
        displayOff_ = false;
        settledTopology_.clear();
    }

    void observe(QVariantMap& snapshot)
    {
        if (!displayOff_ && !pending())
            return;
        if (snapshot.value(QStringLiteral("status")).toString() != QLatin1String("ok") ||
            snapshot.contains(QStringLiteral("pendingDisplayId"))) {
            settledTopology_.clear();
            return;
        }
        const auto selected = snapshot.value(QStringLiteral("activeDisplayId")).toString();
        if (selected.isEmpty()) {
            settledTopology_.clear();
            return;
        }
        auto displays = snapshot.value(QStringLiteral("displays")).toList();
        if (displayOff_) {
            if (displays.size() != 1) {
                settledTopology_.clear();
                return;
            }
            auto display = displays.front().toMap();
            if (display.value(QStringLiteral("kind")).toString() != QLatin1String("virtual")) {
                // Older hosts classify their sole borrowed output as physical.
                // The first reply without a cached inventory can still be the original output.
                if (selected == previous_ || std::exchange(awaitingBaseline_, false)) {
                    settledTopology_.clear();
                    return;
                }
                display.insert(QStringLiteral("kind"), QStringLiteral("virtual"));
                display.insert(QStringLiteral("name"), QStringLiteral("Aurora Virtual Display"));
                displays.front() = display;
                snapshot.insert(QStringLiteral("displays"), displays);
            }
            awaitingBaseline_ = false;
        } else if (restoring_ && (previous_.isEmpty() || selected == previous_) &&
                   !snapshot.value(QStringLiteral("canSelect")).toBool()) {
            // The cached active ID can already be the restored physical display.
            bool physical = false;
            for (const auto& row : displays) {
                const auto display = row.toMap();
                if (display.value(QStringLiteral("id")).toString() == selected) {
                    physical = display.value(QStringLiteral("kind")).toString() == QLatin1String("physical");
                    break;
                }
            }
            if (!physical) {
                settledTopology_.clear();
                return;
            }
        }

        if (!pending())
            return;
        QVariantList topology{selected};
        for (const auto& row : displays) {
            const auto display = row.toMap();
            topology.push_back(QVariantList{
                display.value(QStringLiteral("id")), display.value(QStringLiteral("kind")),
                display.value(QStringLiteral("ready")), display.value(QStringLiteral("selectable")),
                display.value(QStringLiteral("width")), display.value(QStringLiteral("height"))
            });
        }
        if (topology == settledTopology_)
            deadline_.setRemainingTime(0);
        else
            settledTopology_ = std::move(topology);
    }

private:
    QString previous_;
    QVariantList settledTopology_;
    QDeadlineTimer deadline_;
    bool displayOff_ = false;
    bool restoring_ = false;
    bool awaitingBaseline_ = false;
};

class DisplaySwitch {
public:
    void begin(const QString& target, VideoFormat format = {})
    {
        target_ = target;
        format_ = format;
        deadline_ = QDeadlineTimer(18000);
        generation_ = 0;
        presentationRequested_ = false;
    }

    void clear() { target_.clear(); format_ = {}; }
    bool active() const { return !target_.isEmpty(); }
    bool expired() const { return deadline_.hasExpired(); }
    const QString& target() const { return target_; }
    VideoFormat format() const { return format_; }
    quint32 generation() const { return generation_; }
    quint32 firstFrame() const { return firstFrame_; }
    void presentationRequested() { presentationRequested_ = true; }

    SwitchProgress observe(const QVariantMap& state, bool configureReply = false)
    {
        const auto active = state.value(QStringLiteral("activeDisplayId")).toString();
        if (active.isEmpty() || state.value(QStringLiteral("switchUnconfirmed")).toBool())
            return SwitchProgress::Poll;
        const auto pending = state.value(QStringLiteral("pendingDisplayId")).toString();
        const auto generation = state.value(QStringLiteral("switchGeneration")).toUInt();
        if (format_.valid()) {
            const auto status = state.value(QStringLiteral("status")).toString();
            if (active != target_)
                return SwitchProgress::Uncertain;
            if (pending.isEmpty()) {
                // A matching configure acknowledgment without a generation confirms
                // the host was already using the mode. There is no new frame
                // boundary for the prepared client, so resume through the normal path.
                if (configureReply && !generation_ && !generation && status == QLatin1String("ok") &&
                    state.value(QStringLiteral("displayId")).toString() == target_ && videoFormat(state) == format_)
                    return SwitchProgress::Unsupported;
                if (!generation_ && (status == QLatin1String("unsupported") ||
                    status == QLatin1String("mode-unavailable") || status == QLatin1String("switch-unavailable") ||
                    status == QLatin1String("incompatible-aspect")))
                    return SwitchProgress::Unsupported;
                if (!generation_ && (status == QLatin1String("busy") || status == QLatin1String("not-ready") ||
                    status == QLatin1String("invalid-request")))
                    return SwitchProgress::Rejected;
                if (generation_ && !presentationRequested_ &&
                    state.value(QStringLiteral("failedDisplayId")).toString() == target_)
                    return SwitchProgress::Unsupported;
                if (!presentationRequested_ || status != QLatin1String("ok"))
                    return SwitchProgress::Poll;
                const auto reported = videoFormat(state);
                if ((generation && generation != generation_) ||
                    (reported.width && !(reported == format_)))
                    return SwitchProgress::Uncertain;
                return reported == format_ ? SwitchProgress::Applied : SwitchProgress::Poll;
            }
        }
        if (pending.isEmpty()) {
            if (active != target_)
                return SwitchProgress::Rejected;
            // A ready target reported as active has already completed the host's switch.
            // The client still waits for the worker to release its input barrier.
            if (state.value(QStringLiteral("status")).toString() == QLatin1String("ok"))
                return SwitchProgress::Applied;
            return SwitchProgress::Poll;
        }
        if (pending != target_ || !generation || (generation_ && generation != generation_))
            return SwitchProgress::Uncertain;
        generation_ = generation;
        if (!state.contains(QStringLiteral("firstFrame")) || presentationRequested_)
            return SwitchProgress::Poll;
        firstFrame_ = state.value(QStringLiteral("firstFrame")).toUInt();
        return SwitchProgress::Present;
    }

private:
    QString target_;
    VideoFormat format_;
    QDeadlineTimer deadline_;
    quint32 generation_ = 0;
    quint32 firstFrame_ = 0;
    bool presentationRequested_ = false;
};

}  // namespace AuroraDisplayControls
