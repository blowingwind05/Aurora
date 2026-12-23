// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "SessionControlTypes.h"
#include "aurora_video.h"
#include <QStringList>

namespace Aurora::Stream::Control {

inline QString safetyArgument(SessionSafetyAction action, std::optional<int> gain)
{
    using A = SessionSafetyAction;
    if (gain && action != A::GainSet) return {};
    switch (action) {
    case A::Status: return QStringLiteral("status");
    case A::Sas: return QStringLiteral("sas");
    case A::Finish: return QStringLiteral("finish");
    case A::GainStatus: return QStringLiteral("gain-status");
    case A::GainSet: {
        char text[16];
        const auto *arg = aurora_safety_action(AURORA_SAFETY_GAIN, gain.value_or(-1), text);
        return arg ? QString::fromLatin1(arg) : QString();
    }
    case A::LockOff: case A::LockOn:
        return QString::fromLatin1(aurora_safety_action(AURORA_SAFETY_LOCK, action == A::LockOn, nullptr));
    case A::MuteOff: case A::MuteOn:
        return QString::fromLatin1(aurora_safety_action(AURORA_SAFETY_MUTE, action == A::MuteOn, nullptr));
    case A::RestoreOff: case A::RestoreOn:
        return QString::fromLatin1(aurora_safety_action(AURORA_SAFETY_RESTORE, action == A::RestoreOn, nullptr));
    }
    return {};
}

inline Result safetyReply(const QByteArray &bytes, bool gainRequest)
{
    aurora_safety_state_t state{};
    int gain = -1;
    Result result{Status::SafetyReported};
    switch (aurora_safety_response(bytes.constData(), bytes.size(), &state, &gain)) {
    case AURORA_SAFE_UNSUPPORTED: return {Status::CapabilityUnavailable};
    case AURORA_SAFE_UNAVAILABLE: return {Status::SafetyUnavailable};
    case AURORA_SAFE_PENDING: return {Status::SafetyPending};
    case AURORA_SAFE_REJECTED: return {Status::SafetyRejected};
    case AURORA_SAFE_FAILED: return {Status::SafetyFailed};
    case AURORA_SAFE_GAIN:
        if (gainRequest) { result.audioGain = gain; return result; }
        break;
    case AURORA_SAFE_STARTING:
    case AURORA_SAFE_OK:
        if (gainRequest) break;
        result.safety = SessionSafetyState{state.muted, state.restore_audio, state.lock_on_end,
            state.mute_available, state.keep_muted_available, state.lock_available, state.starting};
        return result;
    }
    return {Status::Unconfirmed};
}

// SAS is a one-shot command, never a safety preference or status read.
inline Result safetyReply(const QByteArray &bytes, SessionSafetyAction action)
{
    using A = SessionSafetyAction;
    if (action != A::Sas)
        return safetyReply(bytes, action == A::GainStatus || action == A::GainSet);
    if (bytes == "requested") return {Status::Accepted};
    if (bytes == "policy-disabled") return {Status::SafetyPolicyDisabled};
    if (bytes == "unsupported") return {Status::CapabilityUnavailable};
    if (bytes == "unavailable") return {Status::SafetyUnavailable};
    if (bytes == "rejected") return {Status::SafetyRejected};
    if (bytes == "failed") return {Status::SafetyFailed};
    return {Status::Unconfirmed};
}

inline Result bitrateReply(const std::optional<BitrateChange> &change, const QByteArray &line)
{
    if (line.endsWith('\n')) return {Status::Unconfirmed};
    const auto session = change ? change->session.toLatin1() : QByteArray{};
    if (change && !aurora_valid_session_hex32(session.constData(), session.size())) return {Status::Unconfirmed};
    aurora_bitrate_confirmation_t parsed{};
    const auto status = aurora_wire_bitrate_reply(change.has_value(), session.constData(),
        change ? change->kbps : 0, change ? change->revision : 0, line.constData(), line.size(), &parsed);
    switch (status) {
    case AURORA_BITRATE_UNSUPPORTED: return {Status::CapabilityUnavailable};
    case AURORA_BITRATE_STALE: return {Status::BitrateStale};
    case AURORA_BITRATE_BUSY: return {Status::BitrateBusy};
    case AURORA_BITRATE_PENDING: return {Status::BitratePending};
    case AURORA_BITRATE_EXPIRED: return {Status::BitrateExpired};
    case AURORA_BITRATE_REJECTED: return {Status::BitrateRejected};
    case AURORA_BITRATE_FAILED: return {Status::BitrateFailed};
    case AURORA_BITRATE_OK_STATUS: case AURORA_BITRATE_OK_APPLIED:
        return {change ? Status::BitrateApplied : Status::BitrateReported, {},
            VideoBitrate{QString::fromLatin1(parsed.session, 32), parsed.requested_kbps,
                         parsed.encoder_kbps, parsed.maximum_kbps, parsed.revision}};
    default: return {Status::Unconfirmed};
    }
}

struct DisplayArguments {
    QString id;
    QStringList format;
};

inline std::optional<DisplayArguments> displayArguments(const DisplayChange &d)
{
    const bool create = d.operation == QLatin1String("create");
    const bool configure = d.operation == QLatin1String("configure") || d.operation == QLatin1String("cadence");
    if ((create ? d.id : d.createRequest) || (!configure && (d.width || d.height || d.fps)) ||
        (d.chroma && (d.operation != QLatin1String("configure") || (d.chroma != 420 && d.chroma != 444))) ||
        d.operation.contains(QChar::Null)) return {};
    const auto id = create ? d.createRequest : d.id;
    aurora_display_query_t query{};
    if (!aurora_display_query_build_format(d.operation.toLatin1().constData(), id, d.width, d.height,
                                           d.fps, d.chroma, d.format, &query))
        return {};
    DisplayArguments args;
    if (id) args.id = QString::number(id);
    if (configure) args.format = QStringList{QString::number(d.width), QString::number(d.height), QString::number(d.fps)};
    if (d.chroma || d.format)
        args.format.append(QString::number(d.chroma ? d.chroma : aurora_video_format_chroma(d.format)));
    if (d.format) args.format.append(QString::number(d.format));
    return args;
}

} // namespace Aurora::Stream::Control
