// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "../AuroraStreamSessionProtocol.h"
#include "aurora_video.h"

#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVector>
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
    int chroma = 0;
    quint32 format = 0;
    // Local negotiation metadata, never serialized to the player or host.
    bool hdrLast = false;
    quint32 rejected = 0;

    bool valid() const
    {
        return (!format || (aurora_video_base_format(format) &&
                (!chroma || aurora_video_format_chroma(format) == chroma))) &&
            (!chroma || chroma == 420 || chroma == 444) && aurora_video_format_valid(width, height, fps);
    }

    bool operator==(const VideoFormat& other) const
    {
        return width == other.width && height == other.height && fps == other.fps && chroma == other.chroma && format == other.format;
    }

    QStringList arguments() const
    {
        QStringList args{QString::number(width), QString::number(height), QString::number(fps)};
        if (chroma || format) args.append(QString::number(chroma ? chroma : aurora_video_format_chroma(format)));
        if (format) args.append(QString::number(format));
        return args;
    }
};

inline quint32 pickFormat(quint32 available, quint32 current, bool hdr, int chroma, bool hdrLast,
                          quint32 hardware = 0)
{
    // Prefer native 444 only among exact matches. A software HDR path
    // outranks any hardware path that drops depth or chroma.
    if (chroma == 444) {
        const auto native = aurora_video_pick_format(available & hardware, current, hdr, chroma, hdrLast);
        if (native && aurora_video_format_chroma(native) == chroma && aurora_video_format_hdr(native) == hdr)
            return native;
    }
    const auto exact = aurora_video_pick_format(available, current, hdr, chroma, hdrLast);
    if (exact) return exact;
    if (!hdrLast && hdr && chroma == 420)
        return aurora_video_pick_format(available, current, false, 420, false);
    if (hdrLast && !hdr && chroma == 444)
        return aurora_video_pick_format(available, current, false, 420, true);
    return 0;
}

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
    const auto preset = aurora_video_preset(resolution.toLatin1().constData());
    return preset.width ? QSize(preset.width, preset.height) : QSize();
}

inline QSize videoSizeForPreset(const QSize& source, const QSize& preset)
{
    if (source.isEmpty() || preset.isEmpty())
        return {};
    const auto size = aurora_video_size_for_height(source.width(), source.height(), preset.height());
    return size.width ? QSize(size.width, size.height) : QSize();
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
    if (status.isEmpty() || outputs.isEmpty() || outputs.size() > AURORA_DISPLAY_LIMIT ||
        !object.value(QStringLiteral("canCreate")).isBool())
        return {};

    QVariantList displays;
    QVector<aurora_output_t> rows;
    rows.reserve(outputs.size());
    const bool canSelect = object.value(QStringLiteral("canSelect")).toBool();
    for (const auto& entry : outputs) {
        const auto display = entry.toObject();
        const auto id = displayId(display.value(QStringLiteral("id")));
        const auto kind = display.value(QStringLiteral("kind")).toString();
        const auto ready = display.value(QStringLiteral("ready"));
        const auto removable = display.value(QStringLiteral("removable"));
        const auto name = display.value(QStringLiteral("name")).toString().trimmed();
        if (id.isEmpty() || !ready.isBool() || !removable.isBool() ||
            name.isEmpty() || name.size() > 128 || (kind != QStringLiteral("physical") && kind != QStringLiteral("virtual")))
            return {};
        const auto width = display.value(QStringLiteral("width")).toInt();
        const auto height = display.value(QStringLiteral("height")).toInt();
        const bool selectable = canSelect && ready.toBool() && display.value(QStringLiteral("selectable")).toBool();
        rows.append(aurora_output_t{id.toUInt(), width, height, kind == QStringLiteral("virtual"),
                                    ready.toBool(), selectable});
        QVariantMap item{
            {QStringLiteral("id"), id},
            {QStringLiteral("name"), name},
            {QStringLiteral("kind"), kind},
            {QStringLiteral("ready"), ready.toBool()},
            {QStringLiteral("selectable"), selectable},
            {QStringLiteral("aspectBlocked"), display.value(QStringLiteral("selectBlockReason")) ==
                QStringLiteral("incompatible-aspect")},
            {QStringLiteral("removable"), kind == QStringLiteral("virtual") && removable.toBool()},
        };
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
    const auto generation = frameNumber(object.value(QStringLiteral("switchGeneration")));
    const auto pending = object.value(QStringLiteral("pendingDisplayId"));
    const auto pendingId = displayId(pending);
    const auto firstFrame = object.value(QStringLiteral("firstFrame"));
    const auto frame = frameNumber(firstFrame);
    const auto caps = aurora_display_capabilities({
        selected.toUInt(), pendingId.toUInt(), generation.value_or(0),
        !pending.isUndefined() && !pending.isNull(),
        !firstFrame.isUndefined() && !firstFrame.isNull() && !frame,
        canSelect, object.value("canConfigure").toBool(), object.value("canSetFps").toBool()
    }, rows.constData(), rows.size());
    if (!caps.valid) return {};
    QVariantMap result{{QStringLiteral("status"), status},
                       {QStringLiteral("displays"), displays},
                       {QStringLiteral("activeDisplayId"), caps.active ? selected : QString()},
                       {QStringLiteral("canSelect"), caps.can_select},
                       {QStringLiteral("canCreate"), object.value(QStringLiteral("canCreate")).toBool()},
                       {QStringLiteral("canSetFps"), caps.can_set_fps},
                       {QStringLiteral("canConfigure"), caps.can_configure}};
    const int actual = object.value("videoFormat").toInt();
    const int available = object.value("videoFormats").toInt();
    if (actual > 0 && aurora_video_base_format(actual)) {
        result.insert("videoFormat", actual);
        result.insert("videoChroma", aurora_video_format_chroma(actual));
    }
    if (available > 0)
        result.insert("videoFormats", quint32(available) & AURORA_VF_ALL);
    const int chroma = object.value(QStringLiteral("videoChroma")).toInt();
    if (!result.contains("videoFormat") && (chroma == 420 || chroma == 444))
        result.insert(QStringLiteral("videoChroma"), chroma);
    result.insert(QStringLiteral("canConfigureChroma"), object.value(QStringLiteral("canConfigureChroma")).toBool());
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
    if (generation && *generation)
        result.insert(QStringLiteral("switchGeneration"), *generation);
    const auto affected = displayId(object.value(QStringLiteral("displayId")));
    if (!affected.isEmpty())
        result.insert(QStringLiteral("displayId"), affected);
    const auto failed = displayId(object.value(QStringLiteral("failedDisplayId")));
    if (!failed.isEmpty())
        result.insert(QStringLiteral("failedDisplayId"), failed);
    if (caps.unconfirmed) {
        result.insert(QStringLiteral("switchUnconfirmed"), true);
    } else if (!pendingId.isEmpty()) {
        result.insert(QStringLiteral("pendingDisplayId"), pendingId);
        if (frame) result.insert(QStringLiteral("firstFrame"), *frame);
    }
    return result;
}

enum class SwitchProgress { Poll, Present, Applied, Rejected, Uncertain, Unsupported };

// Display-off reports topology success before the capture worker presents the replacement output.
class PrivacyDisplayRefresh {
public:
    void begin(const QString& previous, bool displayOff)
    {
        aurora_topology_begin(&state_, previous.toUInt(), displayOff);
        deadline_.setRemainingTime(AURORA_TOPOLOGY_WINDOW_MS);
    }

    bool pending() const { return !deadline_.hasExpired(); }
    void clear() { deadline_.setRemainingTime(0); state_ = {}; }

    void observe(QVariantMap& snapshot)
    {
        if (!state_.display_off && !pending()) return;
        auto displays = snapshot.value("displays").toList();
        QVector<aurora_output_t> outputs;
        outputs.reserve(displays.size());
        for (const auto& row : displays) {
            const auto d = row.toMap();
            outputs.append(aurora_output_t{d.value("id").toUInt(), d.value("width").toInt(),
                d.value("height").toInt(), d.value("kind").toString() == QLatin1String("virtual"),
                d.value("ready").toBool(), d.value("selectable").toBool()});
        }
        const auto result = aurora_topology_observe(&state_, snapshot.value("activeDisplayId").toUInt(),
            snapshot.value("status").toString() == QLatin1String("ok") && !snapshot.contains("pendingDisplayId"),
            snapshot.value("canSelect").toBool(), outputs.constData(), outputs.size());
        if (result.borrowed) {
            auto display = displays.front().toMap();
            display.insert(QStringLiteral("kind"), QStringLiteral("virtual"));
            display.insert(QStringLiteral("name"), QStringLiteral("Aurora Virtual Display"));
            displays.front() = display;
            snapshot.insert(QStringLiteral("displays"), displays);
        }
        if (result.stable) deadline_.setRemainingTime(0);
    }

private:
    aurora_topology_t state_{};
    QDeadlineTimer deadline_{0};
};

class DisplaySwitch {
public:
    void begin(const QString& target, VideoFormat format = {}, bool resizing = false)
    {
        flow_ = {};
        flow_.operation = AURORA_SELECT;
        flow_.target = target.toUInt();
        flow_.fps = format.fps;
        format_ = format;
        resizing_ = resizing;
        deadline_ = QDeadlineTimer(18000);
    }

    void clear() { flow_ = {}; format_ = {}; }
    bool active() const { return flow_.target != 0; }
    bool expired() const { return deadline_.hasExpired(); }
    QString target() const { return active() ? QString::number(flow_.target) : QString(); }
    VideoFormat format() const { return format_; }
    quint32 generation() const { return flow_.generation; }
    quint32 firstFrame() const { return firstFrame_; }
    bool presentationPending() const { return flow_.armed; }
    void presentationRequested() { flow_.armed = true; }

    SwitchProgress observe(const QVariantMap& state, bool configureReply = false)
    {
        const auto reported = videoFormat(state);
        const auto status = state.value("status").toString().toLatin1();
        aurora_display_update_t u{};
        if (!state.value("switchUnconfirmed").toBool()) u.active = state.value("activeDisplayId").toUInt();
        u.pending = state.value("pendingDisplayId").toUInt();
        u.generation = state.value("switchGeneration").toUInt();
        u.affected = state.value("displayId").toUInt();
        u.has_frame = state.contains("firstFrame");
        u.settled = status == "ok";
        u.video_fps = reported.fps;
        const aurora_format_change_t change{format_.width, format_.height, reported.width, reported.height,
            resizing_, configureReply, state.value("failedDisplayId").toUInt(), status.constData()};
        switch (aurora_display_switch_observe(&flow_, u, format_.valid() ? &change : nullptr)) {
        case AURORA_DISPLAY_PRESENT:
            firstFrame_ = state.value("firstFrame").toUInt();
            return SwitchProgress::Present;
        case AURORA_DISPLAY_APPLIED:
            if (format_.format && state.value("videoFormat").toUInt() != format_.format)
                return SwitchProgress::Rejected;
            if (format_.chroma && state.value("videoChroma").toInt() != format_.chroma)
                return SwitchProgress::Rejected;
            return SwitchProgress::Applied;
        case AURORA_DISPLAY_CONFLICT: return SwitchProgress::Uncertain;
        case AURORA_DISPLAY_UNSUPPORTED: return SwitchProgress::Unsupported;
        case AURORA_DISPLAY_REJECTED: return SwitchProgress::Rejected;
        default: return SwitchProgress::Poll;
        }
    }

private:
    aurora_display_flow_t flow_{};
    VideoFormat format_;
    QDeadlineTimer deadline_;
    quint32 firstFrame_ = 0;
    bool resizing_ = false;
};

}  // namespace AuroraDisplayControls
