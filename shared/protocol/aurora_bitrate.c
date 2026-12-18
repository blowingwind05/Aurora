// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_bitrate.h"
#include <stdio.h>
#include <string.h>

bool aurora_valid_session_hex32(const char* s, size_t len) {
    if (!s || len != 32) return false;
    for (size_t i = 0; i < 32; ++i) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

bool aurora_parse_canonical_int(const char* s, size_t len, int32_t min_val, int32_t max_val, int32_t* out) {
    if (!s || len == 0 || len > 10) return false;
    if (len > 1 && s[0] == '0') return false;
    uint64_t val = 0;
    for (size_t i = 0; i < len; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        val = val * 10 + (uint64_t)(s[i] - '0');
        if (val > (uint64_t)max_val) return false;
    }
    if ((int32_t)val < min_val) return false;
    *out = (int32_t)val;
    return true;
}

bool aurora_parse_canonical_u32(const char* s, size_t len, uint32_t* out) {
    if (!s || len == 0 || len > 10) return false;
    if (len > 1 && s[0] == '0') return false;
    uint64_t val = 0;
    for (size_t i = 0; i < len; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        val = val * 10 + (uint64_t)(s[i] - '0');
        if (val > UINT32_MAX) return false;
    }
    *out = (uint32_t)val;
    return true;
}

#define RATE_STATUS_QUERY "action=status"
#define RATE_SET_PREFIX "action=set&session="
#define RATE_REVISION_FIELD "&revision="
#define RATE_KBPS_FIELD "&kbps="

bool aurora_bitrate_request_parse(const char *query, size_t length, aurora_bitrate_request_t *out) {
    if (!query || !out || length >= AURORA_BITRATE_QUERY_BYTES) return false;
    if (length == sizeof(RATE_STATUS_QUERY) - 1 && !memcmp(query, RATE_STATUS_QUERY, length)) {
        *out = (aurora_bitrate_request_t){0};
        return true;
    }
    const size_t session = sizeof(RATE_SET_PREFIX) - 1;
    const size_t revision = session + 32 + sizeof(RATE_REVISION_FIELD) - 1;
    if (length <= revision || memcmp(query, RATE_SET_PREFIX, session) ||
        !aurora_valid_session_hex32(query + session, 32) ||
        memcmp(query + session + 32, RATE_REVISION_FIELD, sizeof(RATE_REVISION_FIELD) - 1)) return false;
    const char *field = (const char *)memchr(query + revision, '&', length - revision);
    const size_t prefix = sizeof(RATE_KBPS_FIELD) - 1;
    if (!field || (size_t)(query + length - field) <= prefix || memcmp(field, RATE_KBPS_FIELD, prefix)) return false;
    aurora_bitrate_request_t parsed = {.session=query + session};
    // A syntactically valid amount outside the negotiated budget is rejected by the encoder queue.
    if (!aurora_parse_canonical_u32(query + revision, (size_t)(field - query) - revision, &parsed.revision) ||
        !aurora_parse_canonical_int(field + prefix, (size_t)(query + length - field) - prefix,
                                    1, INT32_MAX, &parsed.kbps)) return false;
    *out = parsed;
    return true;
}

size_t aurora_bitrate_reply_format(char *out, size_t capacity, bool applied, const char *session,
                                   int requested, int encoder, int maximum, uint32_t revision) {
    if (!out || !capacity || !session || !aurora_valid_session_hex32(session, strlen(session))) return 0;
    int n = snprintf(out, capacity, "%s %s %d %d %d %u", applied ? "applied" : "status",
                     session, requested, encoder, maximum, (unsigned)revision);
    return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}

size_t aurora_wire_bitrate_query(
    const char* session_hex32,
    int32_t     kbps,
    uint32_t    revision,
    char*       out_query,
    size_t      out_cap
) {
    if (!out_query || out_cap == 0) return 0;
    if (!session_hex32 || session_hex32[0] == '\0') {
        const char* q = RATE_STATUS_QUERY;
        size_t len = strlen(q);
        if (out_cap <= len) return 0;
        memcpy(out_query, q, len + 1);
        return len;
    }
    if (!aurora_valid_session_hex32(session_hex32, strlen(session_hex32))) return 0;
    if (kbps < AURORA_BITRATE_MIN_KBPS || kbps > AURORA_BITRATE_MAX_KBPS) return 0;
    if (revision == UINT32_MAX) return 0;

    int written = snprintf(out_query, out_cap,
                           RATE_SET_PREFIX "%s" RATE_REVISION_FIELD "%u" RATE_KBPS_FIELD "%d",
                           session_hex32, (unsigned)revision, (int)kbps);
    if (written < 0 || (size_t)written >= out_cap) return 0;
    return (size_t)written;
}

aurora_bitrate_status_t aurora_wire_bitrate_reply(
    bool                           was_set_request,
    const char*                    expected_session_hex32,
    int32_t                        expected_kbps,
    uint32_t                       expected_prev_revision,
    const char*                    raw_line,
    size_t                         raw_len,
    aurora_bitrate_confirmation_t* out_conf
) {
    if (out_conf) memset(out_conf, 0, sizeof(*out_conf));
    if (!raw_line || raw_len == 0 || raw_len > AURORA_BITRATE_MAX_REPLY_BYTES) {
        return AURORA_BITRATE_INVALID;
    }
    if (raw_line[raw_len - 1] == '\n') {
        --raw_len;
    }
    if (raw_len == 0) return AURORA_BITRATE_INVALID;

    struct { const char* token; aurora_bitrate_status_t code; } codes[] = {
        { "unsupported", AURORA_BITRATE_UNSUPPORTED },
        { "unavailable", AURORA_BITRATE_UNAVAILABLE },
        { "busy",        AURORA_BITRATE_BUSY },
        { "pending",     AURORA_BITRATE_PENDING },
        { "expired",     AURORA_BITRATE_EXPIRED },
        { "stale",       AURORA_BITRATE_STALE },
        { "failed",      AURORA_BITRATE_FAILED },
        { "rejected",    AURORA_BITRATE_REJECTED }
    };
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); ++i) {
        size_t tlen = strlen(codes[i].token);
        if (raw_len == tlen && memcmp(raw_line, codes[i].token, tlen) == 0) {
            if (out_conf) out_conf->status = codes[i].code;
            return codes[i].code;
        }
    }

    /* Split into exactly 6 space-delimited fields */
    const char* field_ptr[6];
    size_t      field_len[6];
    int         fcount = 0;
    size_t      start  = 0;
    for (size_t i = 0; i <= raw_len; ++i) {
        if (i == raw_len || raw_line[i] == ' ') {
            if (fcount >= 6) return AURORA_BITRATE_INVALID;
            field_ptr[fcount] = raw_line + start;
            field_len[fcount] = i - start;
            ++fcount;
            start = i + 1;
        }
    }
    if (fcount != 6) return AURORA_BITRATE_INVALID;

    const char* expected_verb = was_set_request ? "applied" : "status";
    size_t verb_len = strlen(expected_verb);
    if (field_len[0] != verb_len || memcmp(field_ptr[0], expected_verb, verb_len) != 0) {
        return AURORA_BITRATE_INVALID;
    }
    if (!aurora_valid_session_hex32(field_ptr[1], field_len[1])) {
        return AURORA_BITRATE_INVALID;
    }

    int32_t  requested = 0, encoder = 0, maximum = 0;
    uint32_t revision  = 0;
    if (!aurora_parse_canonical_int(field_ptr[2], field_len[2], AURORA_BITRATE_MIN_KBPS, AURORA_BITRATE_MAX_KBPS, &requested) ||
        !aurora_parse_canonical_int(field_ptr[3], field_len[3], 1, AURORA_BITRATE_MAX_ENCODER_KBPS, &encoder) ||
        !aurora_parse_canonical_int(field_ptr[4], field_len[4], AURORA_BITRATE_MIN_KBPS, AURORA_BITRATE_MAX_KBPS, &maximum) ||
        !aurora_parse_canonical_u32(field_ptr[5], field_len[5], &revision)) {
        return AURORA_BITRATE_INVALID;
    }
    if (requested > maximum) {
        return AURORA_BITRATE_INVALID;
    }
    if (was_set_request) {
        if (!expected_session_hex32 || strlen(expected_session_hex32) != 32 ||
            memcmp(field_ptr[1], expected_session_hex32, 32) != 0 ||
            requested != expected_kbps ||
            expected_prev_revision == UINT32_MAX ||
            revision != expected_prev_revision + 1) {
            return AURORA_BITRATE_INVALID;
        }
    }

    aurora_bitrate_status_t ok_code = was_set_request ? AURORA_BITRATE_OK_APPLIED : AURORA_BITRATE_OK_STATUS;
    if (out_conf) {
        out_conf->status = ok_code;
        memcpy(out_conf->session, field_ptr[1], 32);
        out_conf->session[32]    = '\0';
        out_conf->requested_kbps = requested;
        out_conf->encoder_kbps   = encoder;
        out_conf->maximum_kbps   = maximum;
        out_conf->revision       = revision;
    }
    return ok_code;
}

int32_t aurora_bitrate_target(int32_t target, int32_t maximum) {
    if (target < AURORA_BITRATE_MIN_KBPS) return AURORA_BITRATE_MIN_KBPS;
    return target > maximum ? maximum : target;
}

// Stateless two-request flow. Keep the original status bytes until the matched reply.
int32_t aurora_bitrate_plan(const char *status, size_t size, int32_t target,
                                          char *query, size_t capacity) {
    aurora_bitrate_confirmation_t info;
    if (aurora_wire_bitrate_reply(false, NULL, 0, 0, status, size, &info) != AURORA_BITRATE_OK_STATUS)
        return 0;
    target = aurora_bitrate_target(target, info.maximum_kbps);
    return aurora_wire_bitrate_query(info.session, target, info.revision, query, capacity) ? target : 0;
}

int32_t aurora_bitrate_confirm(const char *status, size_t size, int32_t target,
                                             const char *reply, size_t length) {
    aurora_bitrate_confirmation_t info;
    if (aurora_wire_bitrate_reply(false, NULL, 0, 0, status, size, &info) != AURORA_BITRATE_OK_STATUS)
        return 0;
    target = aurora_bitrate_target(target, info.maximum_kbps);
    return aurora_wire_bitrate_reply(true, info.session, target, info.revision, reply, length, NULL)
        == AURORA_BITRATE_OK_APPLIED ? target : 0;
}
