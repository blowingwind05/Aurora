// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QByteArray>
#include "aurora_bitrate.h"
#include <utility>

namespace AuroraBitrate {

constexpr int MaxReplyBytes = AURORA_BITRATE_MAX_REPLY_BYTES;
constexpr int MinRequestedKbps = AURORA_BITRATE_MIN_KBPS;
constexpr int MaxKbps = AURORA_BITRATE_MAX_KBPS;
constexpr int MaxReportedEncoderKbps = AURORA_BITRATE_MAX_ENCODER_KBPS;

struct Request
{
    QByteArray session;
    QByteArray kbps;
    quint32 revision;

    Request(QByteArray session = {}, QByteArray kbps = {}, quint32 revision = 0)
        : session(std::move(session)), kbps(std::move(kbps)), revision(revision) {}

    bool setting() const { return !session.isEmpty(); }
};

inline bool validSession(const QByteArray& session)
{
    return aurora_valid_session_hex32(session.constData(), session.size());
}

inline int canonicalKbps(const QByteArray& value, int minimum, int maximum = MaxKbps)
{
    int32_t parsed;
    return aurora_parse_canonical_int(value.constData(), value.size(), minimum, maximum, &parsed) ? parsed : 0;
}

inline bool parseRevision(const QByteArray& value, quint32& revision)
{
    uint32_t parsed;
    if (!aurora_parse_canonical_u32(value.constData(), value.size(), &parsed)) return false;
    revision = parsed;
    return true;
}

inline bool parseRequest(int argc, char** argv, Request& request)
{
    if (argc == 5 && QByteArray(argv[4]) == "status") {
        request = {};
        return true;
    }
    if (argc != 8 || QByteArray(argv[4]) != "set") {
        return false;
    }
    Request setting{QByteArray(argv[5]), QByteArray(argv[6])};
    if (!parseRevision(QByteArray(argv[7]), setting.revision) ||
            !validSession(setting.session) || !canonicalKbps(setting.kbps, MinRequestedKbps)) {
        return false;
    }
    request = setting;
    return true;
}

inline QByteArray query(const Request& request)
{
    if (request.setting() && !validSession(request.session)) return {};
    char buffer[AURORA_BITRATE_QUERY_BYTES];
    const auto size = aurora_wire_bitrate_query(request.session.constData(),
        canonicalKbps(request.kbps, MinRequestedKbps), request.revision, buffer, sizeof(buffer));
    return QByteArray(buffer, static_cast<int>(size));
}

struct Confirmation
{
    QByteArray session;
    int requestedKbps;
    int encoderKbps;
    int maximumKbps;
    quint32 revision;
};

inline aurora_bitrate_status_t decode(const Request& request, const QByteArray& line,
                                      aurora_bitrate_confirmation_t* result)
{
    if (request.setting() && !validSession(request.session)) return AURORA_BITRATE_INVALID;
    return aurora_wire_bitrate_reply(request.setting(), request.session.constData(),
        canonicalKbps(request.kbps, MinRequestedKbps), request.revision, line.constData(), line.size(), result);
}

inline bool parseConfirmation(const Request& request, const QByteArray& line, Confirmation& confirmation)
{
    if (line.endsWith('\n')) return false;
    aurora_bitrate_confirmation_t parsed{};
    const auto status = decode(request, line, &parsed);
    if (status != AURORA_BITRATE_OK_APPLIED && status != AURORA_BITRATE_OK_STATUS) return false;
    confirmation = {QByteArray(parsed.session, 32), parsed.requested_kbps, parsed.encoder_kbps,
                    parsed.maximum_kbps, parsed.revision};
    return true;
}

inline QByteArray validatedLine(const Request& request, QByteArray response)
{
    if (decode(request, response, nullptr) == AURORA_BITRATE_INVALID) return {};
    if (response.endsWith('\n')) response.chop(1);
    return response;
}

} // namespace AuroraBitrate
