// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AURORA_BITRATE_MIN_KBPS         500
#define AURORA_BITRATE_MAX_KBPS         150000
#define AURORA_BITRATE_MAX_REPLY_BYTES  96
// The reported encoder rate may be rounded above the requested transport budget.
#define AURORA_BITRATE_MAX_ENCODER_KBPS 999999
#define AURORA_BITRATE_QUERY_BYTES 96

typedef enum aurora_bitrate_status_e {
    AURORA_BITRATE_INVALID     = 0,
    AURORA_BITRATE_OK_STATUS   = 1,
    AURORA_BITRATE_OK_APPLIED  = 2,
    AURORA_BITRATE_UNSUPPORTED = 3,
    AURORA_BITRATE_UNAVAILABLE = 4,
    AURORA_BITRATE_BUSY        = 5,
    AURORA_BITRATE_PENDING     = 6,
    AURORA_BITRATE_EXPIRED     = 7,
    AURORA_BITRATE_STALE       = 8,
    AURORA_BITRATE_FAILED      = 9,
    AURORA_BITRATE_REJECTED    = 10
} aurora_bitrate_status_t;

typedef struct aurora_bitrate_confirmation_s {
    aurora_bitrate_status_t status;
    char                    session[33];
    int32_t                 requested_kbps;
    int32_t                 encoder_kbps;
    int32_t                 maximum_kbps;
    uint32_t                revision;
} aurora_bitrate_confirmation_t;

#ifdef __cplusplus
extern "C" {
#endif

bool aurora_valid_session_hex32(const char* s, size_t len);

bool aurora_parse_canonical_int(const char* s, size_t len, int32_t min_val, int32_t max_val, int32_t* out);

bool aurora_parse_canonical_u32(const char* s, size_t len, uint32_t* out);

typedef struct aurora_bitrate_request {
    const char *session; // 32 borrowed bytes. NULL denotes a status query.
    uint32_t revision;
    int32_t kbps;
} aurora_bitrate_request_t;

bool aurora_bitrate_request_parse(const char *query, size_t length, aurora_bitrate_request_t *out);
size_t aurora_bitrate_reply_format(char *out, size_t capacity, bool applied, const char *session,
                                   int requested, int encoder, int maximum, uint32_t revision);

size_t aurora_wire_bitrate_query(
    const char* session_hex32,
    int32_t     kbps,
    uint32_t    revision,
    char*       out_query,
    size_t      out_cap
);

aurora_bitrate_status_t aurora_wire_bitrate_reply(
    bool                           was_set_request,
    const char*                    expected_session_hex32,
    int32_t                        expected_kbps,
    uint32_t                       expected_prev_revision,
    const char*                    raw_line,
    size_t                         raw_len,
    aurora_bitrate_confirmation_t* out_conf
);

int32_t aurora_bitrate_target(int32_t target, int32_t maximum);

int32_t aurora_bitrate_plan(const char *status, size_t size, int32_t target,
                                          char *query, size_t capacity);

int32_t aurora_bitrate_confirm(const char *status, size_t size, int32_t target,
                                             const char *reply, size_t length);

#ifdef __cplusplus
}
#endif
