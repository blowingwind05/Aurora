// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_core.h"

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * Internal Helpers
 * ========================================================================== */

static const char kPresenceMagic[AURORA_PRESENCE_MAGIC_LEN] = {
    'A','U','R','O','R','A','/','P','R','E','S','E','N','C','E','/','1'
};
static const char kGrantCapability[16] = {
    'A','U','R','O','R','A','-','G','R','A','N','T','/','1','\0','\0'
};
static const char kGrantInstanceTag[4] = { 'A','C','G','1' };
static const char kClientProofDomain[22] = "aurora-client-proof/1"; /* 21 chars + NUL = 22 */
static const char kDialPurpose[18] = {
    'A','U','R','O','R','A','/','P','A','I','R','/','D','I','A','L','/','1'
};

enum {
    PRESENCE_KIND_OFFSET     = 17,
    PRESENCE_NONCE_OFFSET    = 18,
    PRESENCE_ID_OFFSET       = 34,
    PRESENCE_PLATFORM_OFFSET = 50,
    PRESENCE_HOSTING_OFFSET  = 51,
    PRESENCE_NAME_OFFSET     = 52
};

static void swap_dotnet_guid_fields(uint8_t guid[16]) {
    /* .NET Guid stores Data1 (4B), Data2 (2B), Data3 (2B) in little-endian. */
    uint8_t tmp;
    tmp = guid[0]; guid[0] = guid[3]; guid[3] = tmp;
    tmp = guid[1]; guid[1] = guid[2]; guid[2] = tmp;
    tmp = guid[4]; guid[4] = guid[5]; guid[5] = tmp;
    tmp = guid[6]; guid[6] = guid[7]; guid[7] = tmp;
}

static bool is_all_zero(const uint8_t* buf, size_t len) {
    uint8_t acc = 0;
    for (size_t i = 0; i < len; ++i) {
        acc |= buf[i];
    }
    return acc == 0;
}

static int utf8_seq_size(uint8_t lead) {
    if (lead < 0x80) return 1;
    if (lead >= 0xC2 && lead <= 0xDF) return 2;
    if (lead >= 0xE0 && lead <= 0xEF) return 3;
    if (lead >= 0xF0 && lead <= 0xF4) return 4;
    return 0;
}

static bool utf8_cont_valid(uint8_t lead, uint8_t next, int offset) {
    if ((next & 0xC0) != 0x80) return false;
    if (offset != 1) return true;
    if (lead == 0xE0 && next < 0xA0) return false;
    if (lead == 0xED && next >= 0xA0) return false;
    if (lead == 0xF0 && next < 0x90) return false;
    if (lead == 0xF4 && next >= 0x90) return false;
    return true;
}

static size_t sanitize_utf8_truncate(const char* src, char* dst, size_t max_bytes) {
    if (!src || max_bytes == 0) return 0;
    size_t in_len = strlen(src);
    size_t out_pos = 0;
    for (size_t pos = 0; pos < in_len; ) {
        uint8_t lead = (uint8_t)src[pos];
        int expected = utf8_seq_size(lead);
        int valid_len = 1;
        while (valid_len < expected && (pos + (size_t)valid_len) < in_len &&
               utf8_cont_valid(lead, (uint8_t)src[pos + (size_t)valid_len], valid_len)) {
            ++valid_len;
        }
        if (valid_len == expected) {
            if (out_pos + (size_t)valid_len > max_bytes) break;
            memcpy(dst + out_pos, src + pos, (size_t)valid_len);
            out_pos += (size_t)valid_len;
        } else {
            /* Replace malformed sequence with U+FFFD (EF BF BD) if it fits */
            if (out_pos + 3 > max_bytes) break;
            dst[out_pos++] = (char)0xEF;
            dst[out_pos++] = (char)0xBF;
            dst[out_pos++] = (char)0xBD;
        }
        pos += (size_t)valid_len;
    }
    return out_pos;
}

static bool decode_presence_name(
    const uint8_t* raw_field,
    const char*    fallback_addr,
    char           out_name[AURORA_PRESENCE_NAME_MAX + 1]
) {
    size_t size = AURORA_PRESENCE_NAME_MAX;
    while (size > 0 && raw_field[size - 1] == '\0') {
        --size;
    }
    /* Interior NUL bytes are invalid per PresencePacket.cpp */
    if (memchr(raw_field, '\0', size) != NULL) {
        goto fallback;
    }

    char sanitized[AURORA_PRESENCE_NAME_MAX * 3 + 4];
    size_t s_pos = 0;
    for (size_t pos = 0; pos < size; ) {
        uint8_t lead = raw_field[pos];
        int expected = utf8_seq_size(lead);
        int length = 1;
        while (length < expected && (pos + (size_t)length) < size &&
               utf8_cont_valid(lead, raw_field[pos + (size_t)length], length)) {
            ++length;
        }
        if (length == expected) {
            /* Reject ASCII control characters (0x00..0x1F, 0x7F) except trimming whitespace */
            if (length == 1 && (lead < 0x20 || lead == 0x7F) &&
                lead != ' ' && lead != '\t' && lead != '\r' && lead != '\n') {
                goto fallback;
            }
            /* Reject C1 control characters U+0080..U+009F (C2 80 .. C2 9F) */
            if (length == 2 && lead == 0xC2 && raw_field[pos + 1] >= 0x80 && raw_field[pos + 1] <= 0x9F) {
                goto fallback;
            }
            memcpy(sanitized + s_pos, raw_field + pos, (size_t)length);
            s_pos += (size_t)length;
        } else {
            sanitized[s_pos++] = (char)0xEF;
            sanitized[s_pos++] = (char)0xBF;
            sanitized[s_pos++] = (char)0xBD;
        }
        pos += (size_t)length;
    }

    /* Trim ASCII leading/trailing whitespace */
    size_t start = 0;
    while (start < s_pos && (sanitized[start] == ' ' || sanitized[start] == '\t' ||
                             sanitized[start] == '\r' || sanitized[start] == '\n')) {
        ++start;
    }
    size_t end = s_pos;
    while (end > start && (sanitized[end - 1] == ' ' || sanitized[end - 1] == '\t' ||
                           sanitized[end - 1] == '\r' || sanitized[end - 1] == '\n')) {
        --end;
    }
    if (end <= start) {
        goto fallback;
    }

    size_t copy_len = end - start;
    if (copy_len > AURORA_PRESENCE_NAME_MAX) {
        copy_len = AURORA_PRESENCE_NAME_MAX;
        while (copy_len > 0 && ((uint8_t)sanitized[start + copy_len] & 0xC0) == 0x80) {
            --copy_len;
        }
    }
    memcpy(out_name, sanitized + start, copy_len);
    out_name[copy_len] = '\0';
    return true;

fallback:
    if (fallback_addr && fallback_addr[0] != '\0') {
        size_t flen = strlen(fallback_addr);
        if (flen > AURORA_PRESENCE_NAME_MAX) flen = AURORA_PRESENCE_NAME_MAX;
        memcpy(out_name, fallback_addr, flen);
        out_name[flen] = '\0';
        return true;
    }
    out_name[0] = '\0';
    return false;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

/* ============================================================================
 * 2. Presence Protocol Implementation
 * ========================================================================== */

const char* aurora_platform_name(aurora_platform_t platform) {
    switch (platform) {
        case AURORA_PLATFORM_WINDOWS: return "windows";
        case AURORA_PLATFORM_MACOS:   return "macOS";
        case AURORA_PLATFORM_ANDROID: return "android";
        case AURORA_PLATFORM_IOS:     return "iOS";
        default:                      return "";
    }
}

bool aurora_presence_encode_request(
    const uint8_t nonce[AURORA_PRESENCE_NONCE_SIZE],
    uint8_t       out_packet[AURORA_PRESENCE_PACKET_SIZE]
) {
    if (!nonce || !out_packet) return false;
    memset(out_packet, 0, AURORA_PRESENCE_PACKET_SIZE);
    memcpy(out_packet, kPresenceMagic, AURORA_PRESENCE_MAGIC_LEN);
    out_packet[PRESENCE_KIND_OFFSET] = 1;
    memcpy(out_packet + PRESENCE_NONCE_OFFSET, nonce, AURORA_PRESENCE_NONCE_SIZE);
    return true;
}

bool aurora_presence_encode_reply(
    const uint8_t                 request_packet[AURORA_PRESENCE_PACKET_SIZE],
    const aurora_presence_info_t* local_info,
    uint8_t                       out_packet[AURORA_PRESENCE_PACKET_SIZE]
) {
    if (!request_packet || !local_info || !out_packet) return false;
    if (memcmp(request_packet, kPresenceMagic, AURORA_PRESENCE_MAGIC_LEN) != 0 ||
        request_packet[PRESENCE_KIND_OFFSET] != 1) {
        return false;
    }
    if (is_all_zero(local_info->uuid_rfc4122, 16)) {
        return false;
    }

    memset(out_packet, 0, AURORA_PRESENCE_PACKET_SIZE);
    memcpy(out_packet, kPresenceMagic, AURORA_PRESENCE_MAGIC_LEN);
    out_packet[PRESENCE_KIND_OFFSET] = 2;
    memcpy(out_packet + PRESENCE_NONCE_OFFSET,
           request_packet + PRESENCE_NONCE_OFFSET,
           AURORA_PRESENCE_NONCE_SIZE);

    uint8_t wire_guid[16];
    memcpy(wire_guid, local_info->uuid_rfc4122, 16);
    swap_dotnet_guid_fields(wire_guid);
    memcpy(out_packet + PRESENCE_ID_OFFSET, wire_guid, 16);

    out_packet[PRESENCE_PLATFORM_OFFSET] = (uint8_t)local_info->platform;
    out_packet[PRESENCE_HOSTING_OFFSET]  = local_info->hosting ? 1 : 0;

    char encoded_name[AURORA_PRESENCE_NAME_MAX];
    size_t name_len = sanitize_utf8_truncate(local_info->name, encoded_name, AURORA_PRESENCE_NAME_MAX);
    if (name_len > 0) {
        memcpy(out_packet + PRESENCE_NAME_OFFSET, encoded_name, name_len);
    }
    return true;
}

bool aurora_presence_decode_reply(
    const uint8_t           reply_packet[AURORA_PRESENCE_PACKET_SIZE],
    size_t                  reply_len,
    const uint8_t           request_packet[AURORA_PRESENCE_PACKET_SIZE],
    const uint8_t           local_uuid_rfc4122[16],
    const char*             fallback_address,
    aurora_presence_info_t* out_info
) {
    if (!reply_packet || !request_packet || !out_info) return false;
    if (reply_len != AURORA_PRESENCE_PACKET_SIZE) return false;
    if (memcmp(reply_packet, kPresenceMagic, AURORA_PRESENCE_MAGIC_LEN) != 0 ||
        reply_packet[PRESENCE_KIND_OFFSET] != 2) {
        return false;
    }
    if (memcmp(request_packet, kPresenceMagic, AURORA_PRESENCE_MAGIC_LEN) != 0 ||
        request_packet[PRESENCE_KIND_OFFSET] != 1) {
        return false;
    }
    if (memcmp(reply_packet + PRESENCE_NONCE_OFFSET,
               request_packet + PRESENCE_NONCE_OFFSET,
               AURORA_PRESENCE_NONCE_SIZE) != 0) {
        return false;
    }

    uint8_t uuid[16];
    memcpy(uuid, reply_packet + PRESENCE_ID_OFFSET, 16);
    swap_dotnet_guid_fields(uuid);
    if (is_all_zero(uuid, 16)) return false;
    if (local_uuid_rfc4122 && !is_all_zero(local_uuid_rfc4122, 16) &&
        memcmp(uuid, local_uuid_rfc4122, 16) == 0) {
        return false;
    }

    memset(out_info, 0, sizeof(*out_info));
    memcpy(out_info->uuid_rfc4122, uuid, 16);

    uint8_t raw_plat = reply_packet[PRESENCE_PLATFORM_OFFSET];
    switch (raw_plat) {
        case 1: out_info->platform = AURORA_PLATFORM_WINDOWS; break;
        case 2: out_info->platform = AURORA_PLATFORM_MACOS;   break;
        case 3: out_info->platform = AURORA_PLATFORM_ANDROID; break;
        case 4: out_info->platform = AURORA_PLATFORM_IOS;     break;
        default: out_info->platform = AURORA_PLATFORM_UNKNOWN; break;
    }
    out_info->hosting = (reply_packet[PRESENCE_HOSTING_OFFSET] == 1);
    decode_presence_name(reply_packet + PRESENCE_NAME_OFFSET, fallback_address, out_info->name);
    return true;
}

void aurora_uuid_format(const uint8_t u[16], char out_str[37]) {
    static const char hex[] = "0123456789abcdef";
    int p = 0;
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) {
            out_str[p++] = '-';
        }
        out_str[p++] = hex[(u[i] >> 4) & 0x0F];
        out_str[p++] = hex[u[i] & 0x0F];
    }
    out_str[36] = '\0';
}

bool aurora_uuid_parse(const char* str, uint8_t out_uuid[16]) {
    if (!str || !out_uuid) return false;
    size_t len = strlen(str);
    /* Allow optional {braces} */
    if (len == 38 && str[0] == '{' && str[37] == '}') {
        ++str;
        len = 36;
    }
    if (len != 36) return false;
    int byte_idx = 0;
    for (size_t i = 0; i < 36; ) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (str[i] != '-') return false;
            ++i;
            continue;
        }
        int hi = hex_val(str[i]);
        int lo = hex_val(str[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out_uuid[byte_idx++] = (uint8_t)((hi << 4) | lo);
        i += 2;
    }
    return byte_idx == 16;
}

/* ============================================================================
 * 3. Pairing & ClientGrant Wire Protocol Implementation
 * ========================================================================== */

size_t aurora_pairing_request_frame(
    aurora_pair_request_kind_t kind,
    uint8_t*                   out_buf,
    size_t                     out_cap
) {
    const char* literal = NULL;
    switch (kind) {
        case AURORA_PAIR_REQ_PAIR:          literal = "AURORA/PAIR/1\n"; break;
        case AURORA_PAIR_REQ_HOST_IDENTITY: literal = "AURORA/CERT/1\n"; break;
        case AURORA_PAIR_REQ_HOST_ROUTES:   literal = "AURORA/CERT/2\n"; break;
        case AURORA_PAIR_REQ_CLIENT_GRANT:  literal = "AURORA/AUTH/1\n"; break;
        default: return 0;
    }
    size_t len = 14;
    if (!out_buf || out_cap < len) return 0;
    memcpy(out_buf, literal, len);
    return len;
}

size_t aurora_pairing_dial_proof_message(
    const uint8_t challenge[AURORA_BRIDGE_KEY_SIZE],
    uint8_t*      out_buf,
    size_t        out_cap
) {
    const size_t total = sizeof(kDialPurpose) + AURORA_BRIDGE_KEY_SIZE;
    if (!challenge || !out_buf || out_cap < total) return 0;
    memcpy(out_buf, kDialPurpose, sizeof(kDialPurpose));
    memcpy(out_buf + sizeof(kDialPurpose), challenge, AURORA_BRIDGE_KEY_SIZE);
    return total;
}

bool aurora_pairing_parse_offer(
    const uint8_t*       frame,
    size_t               frame_len,
    aurora_pair_offer_t* out_offer
) {
    if (!frame || !out_offer) return false;
    memset(out_offer, 0, sizeof(*out_offer));
    if (frame_len == 1 && frame[0] == 0) {
        out_offer->rejected = true;
        return true;
    }
    if (frame_len != AURORA_PAIR_OFFER_SIZE || frame[0] != 1) {
        return false;
    }
    for (size_t i = 1; i < 33; ++i) {
        char c = (char)frame[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    for (size_t i = 33; i < 37; ++i) {
        char c = (char)frame[i];
        if (!(c >= '0' && c <= '9')) return false;
    }
    memcpy(out_offer->marker, frame + 1, 32);
    out_offer->marker[32] = '\0';
    memcpy(out_offer->pin, frame + 33, 4);
    out_offer->pin[4] = '\0';
    return true;
}

bool aurora_pairing_parse_host_identity(
    const uint8_t* frame,
    size_t         frame_len,
    uint8_t        out_cert_sha256[AURORA_SHA256_SIZE]
) {
    if (!frame || !out_cert_sha256) return false;
    if (frame_len != AURORA_HOST_IDENTITY_FRAME_SIZE || frame[0] != 2) return false;
    memcpy(out_cert_sha256, frame + 1, AURORA_SHA256_SIZE);
    return true;
}

static bool is_global_unicast_ipv6(const uint8_t ip[16]) {
    /* Global unicast 2000::/3 => (ip[0] & 0xE0) == 0x20 */
    return (ip[0] & 0xE0) == 0x20;
}

bool aurora_pairing_parse_host_routes(
    const uint8_t*        frame,
    size_t                frame_len,
    aurora_host_routes_t* out_routes
) {
    if (!frame || !out_routes) return false;
    if (frame_len != AURORA_HOST_ROUTES_FRAME_SIZE || frame[0] != 3) return false;
    uint8_t count = frame[AURORA_HOST_IDENTITY_FRAME_SIZE];
    if (count > AURORA_HOST_ROUTES_LIMIT) return false;

    memset(out_routes, 0, sizeof(*out_routes));
    memcpy(out_routes->cert_sha256, frame + 1, AURORA_SHA256_SIZE);
    out_routes->ipv6_count = count;

    if (count < AURORA_HOST_ROUTES_LIMIT &&
        memcmp(frame + frame_len - sizeof(kGrantCapability), kGrantCapability, sizeof(kGrantCapability)) == 0) {
        out_routes->supports_client_grant = true;
    }
    if (out_routes->supports_client_grant && count <= AURORA_HOST_ROUTES_LIMIT - 2 &&
        memcmp(frame + frame_len - 32, kGrantInstanceTag, sizeof(kGrantInstanceTag)) == 0) {
        out_routes->has_grant_instance = true;
        memcpy(out_routes->grant_instance,
               frame + frame_len - 32 + sizeof(kGrantInstanceTag),
               AURORA_GRANT_INSTANCE_SIZE);
    }

    for (uint8_t idx = 0; idx < count; ++idx) {
        const uint8_t* slot = frame + AURORA_HOST_IDENTITY_FRAME_SIZE + 1 + (size_t)idx * 16;
        if (!is_global_unicast_ipv6(slot)) return false;
        for (uint8_t prev = 0; prev < idx; ++prev) {
            if (memcmp(out_routes->public_ipv6[prev], slot, 16) == 0) return false;
        }
        memcpy(out_routes->public_ipv6[idx], slot, 16);
    }
    return true;
}

bool aurora_pairing_parse_grant_challenge(
    const uint8_t*            frame,
    size_t                    frame_len,
    aurora_grant_challenge_t* out_offer
) {
    if (!frame || !out_offer) return false;
    if (frame_len != AURORA_GRANT_CHALLENGE_SIZE || frame[0] != 4) return false;

    aurora_host_routes_t routes;
    if (!aurora_pairing_parse_host_routes(frame + 1 + AURORA_CHALLENGE_SIZE,
                                          AURORA_HOST_ROUTES_FRAME_SIZE,
                                          &routes)) {
        return false;
    }
    /* Challenge middle 32 bytes must match host certificate SHA-256 */
    if (memcmp(routes.cert_sha256,
               frame + 1 + AURORA_SHA256_SIZE,
               AURORA_SHA256_SIZE) != 0) {
        return false;
    }
    memcpy(out_offer->challenge, frame + 1, AURORA_CHALLENGE_SIZE);
    out_offer->routes = routes;
    return true;
}

bool aurora_client_proof_build_transcript(
    const uint8_t challenge[AURORA_CHALLENGE_SIZE],
    const uint8_t client_cert_sha256[AURORA_SHA256_SIZE],
    uint8_t       out_transcript[AURORA_TRANSCRIPT_SIZE]
) {
    if (!challenge || !client_cert_sha256 || !out_transcript) return false;
    memcpy(out_transcript, kClientProofDomain, sizeof(kClientProofDomain));
    memcpy(out_transcript + sizeof(kClientProofDomain), challenge, AURORA_CHALLENGE_SIZE);
    memcpy(out_transcript + sizeof(kClientProofDomain) + AURORA_CHALLENGE_SIZE,
           client_cert_sha256,
           AURORA_SHA256_SIZE);
    return true;
}

size_t aurora_pairing_encode_grant_proof(
    const uint8_t* cert_pem,
    size_t         cert_len,
    const uint8_t* signature,
    size_t         sig_len,
    uint8_t*       out_buf,
    size_t         out_cap
) {
    if (!cert_pem || !signature || !out_buf) return 0;
    if (cert_len == 0 || cert_len > AURORA_MAX_CERT_BYTES) return 0;
    if (sig_len == 0 || sig_len > AURORA_MAX_SIG_BYTES) return 0;
    size_t total = 4 + cert_len + sig_len;
    if (out_cap < total) return 0;

    out_buf[0] = (uint8_t)((cert_len >> 8) & 0xFF);
    out_buf[1] = (uint8_t)(cert_len & 0xFF);
    out_buf[2] = (uint8_t)((sig_len >> 8) & 0xFF);
    out_buf[3] = (uint8_t)(sig_len & 0xFF);
    memcpy(out_buf + 4, cert_pem, cert_len);
    memcpy(out_buf + 4 + cert_len, signature, sig_len);
    return total;
}

aurora_grant_reply_t aurora_pairing_parse_grant_reply(
    const uint8_t* frame,
    size_t         frame_len
) {
    if (!frame || frame_len != 1) return AURORA_GRANT_REPLY_INVALID;
    switch (frame[0]) {
        case 0: return AURORA_GRANT_REPLY_REJECTED;
        case 5: return AURORA_GRANT_REPLY_ACCEPTED;
        case 6: return AURORA_GRANT_REPLY_UNSUPPORTED;
        default: return AURORA_GRANT_REPLY_INVALID;
    }
}

/* ============================================================================
 * 4. Live Video Bitrate v2 Protocol Implementation
 * ========================================================================== */

static bool valid_session_hex32(const char* s, size_t len) {
    if (!s || len != 32) return false;
    for (size_t i = 0; i < 32; ++i) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

static bool parse_canonical_int(const char* s, size_t len, int32_t min_val, int32_t max_val, int32_t* out) {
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

static bool parse_canonical_u32(const char* s, size_t len, uint32_t* out) {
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

size_t aurora_bitrate_build_query(
    const char* session_hex32,
    int32_t     kbps,
    uint32_t    revision,
    char*       out_query,
    size_t      out_cap
) {
    if (!out_query || out_cap == 0) return 0;
    if (!session_hex32 || session_hex32[0] == '\0') {
        const char* q = "action=status";
        size_t len = strlen(q);
        if (out_cap <= len) return 0;
        memcpy(out_query, q, len + 1);
        return len;
    }
    if (!valid_session_hex32(session_hex32, strlen(session_hex32))) return 0;
    if (kbps < AURORA_BITRATE_MIN_KBPS || kbps > AURORA_BITRATE_MAX_KBPS) return 0;
    if (revision == UINT32_MAX) return 0;

    int written = snprintf(out_query, out_cap,
                           "action=set&session=%s&revision=%u&kbps=%d",
                           session_hex32, (unsigned)revision, (int)kbps);
    if (written < 0 || (size_t)written >= out_cap) return 0;
    return (size_t)written;
}

aurora_bitrate_status_t aurora_bitrate_parse_response(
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
    if (!valid_session_hex32(field_ptr[1], field_len[1])) {
        return AURORA_BITRATE_INVALID;
    }

    int32_t  requested = 0, encoder = 0, maximum = 0;
    uint32_t revision  = 0;
    if (!parse_canonical_int(field_ptr[2], field_len[2], AURORA_BITRATE_MIN_KBPS, AURORA_BITRATE_MAX_KBPS, &requested) ||
        !parse_canonical_int(field_ptr[3], field_len[3], 1, AURORA_BITRATE_MAX_KBPS, &encoder) ||
        !parse_canonical_int(field_ptr[4], field_len[4], AURORA_BITRATE_MIN_KBPS, AURORA_BITRATE_MAX_KBPS, &maximum) ||
        !parse_canonical_u32(field_ptr[5], field_len[5], &revision)) {
        return AURORA_BITRATE_INVALID;
    }
    if (requested > maximum || encoder > requested) {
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

/* ============================================================================
 * 5. UU-Grade Dual-Mode Touchpad & Viewport Coordinate Engine
 * ========================================================================== */

aurora_viewport_t aurora_viewport_compute(
    float stage_w,
    float stage_h,
    int   remote_w,
    int   remote_h,
    float zoom_scale,
    float pan_x,
    float pan_y
) {
    aurora_viewport_t vp = { 0.0f, 0.0f, 0.0f, 0.0f };
    if (stage_w <= 0.0f || stage_h <= 0.0f || remote_w <= 0 || remote_h <= 0) {
        return vp;
    }
    if (zoom_scale < 1.0f) zoom_scale = 1.0f;
    if (zoom_scale > 4.0f) zoom_scale = 4.0f;

    float remote_aspect = (float)remote_w / (float)remote_h;
    float stage_aspect  = stage_w / stage_h;

    float base_w, base_h;
    if (stage_aspect > remote_aspect) {
        base_h = stage_h;
        base_w = stage_h * remote_aspect;
    } else {
        base_w = stage_w;
        base_h = stage_w / remote_aspect;
    }

    vp.width  = base_w * zoom_scale;
    vp.height = base_h * zoom_scale;

    float center_x = stage_w * 0.5f + pan_x;
    float center_y = stage_h * 0.5f + pan_y;

    /* Clamp pan so zoomed canvas never exposes empty space when larger than stage */
    float max_pan_x = fmaxf(0.0f, (vp.width - stage_w) * 0.5f);
    float max_pan_y = fmaxf(0.0f, (vp.height - stage_h) * 0.5f);
    if (center_x < stage_w * 0.5f - max_pan_x) center_x = stage_w * 0.5f - max_pan_x;
    if (center_x > stage_w * 0.5f + max_pan_x) center_x = stage_w * 0.5f + max_pan_x;
    if (center_y < stage_h * 0.5f - max_pan_y) center_y = stage_h * 0.5f - max_pan_y;
    if (center_y > stage_h * 0.5f + max_pan_y) center_y = stage_h * 0.5f + max_pan_y;

    vp.x = center_x - vp.width * 0.5f;
    vp.y = center_y - vp.height * 0.5f;
    return vp;
}

aurora_direct_touch_t aurora_touch_map_direct(
    const aurora_viewport_t* vp,
    float                    touch_x,
    float                    touch_y
) {
    aurora_direct_touch_t res = { false, 0, 0 };
    if (!vp || vp->width <= 0.0f || vp->height <= 0.0f) return res;

    res.inside_video = (touch_x >= vp->x && touch_x <= (vp->x + vp->width) &&
                        touch_y >= vp->y && touch_y <= (vp->y + vp->height));

    float u = (touch_x - vp->x) / vp->width;
    float v = (touch_y - vp->y) / vp->height;
    if (u < 0.0f) u = 0.0f;
    if (u > 1.0f) u = 1.0f;
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;

    res.norm_x = (uint16_t)lroundf(u * 65535.0f);
    res.norm_y = (uint16_t)lroundf(v * 65535.0f);
    return res;
}

void aurora_touchpad_init(aurora_touchpad_state_t* state, float sensitivity) {
    if (!state) return;
    state->sensitivity    = (sensitivity > 0.1f) ? sensitivity : 1.35f;
    state->accel_low      = 0.28f;
    state->accel_high     = 0.52f;
    state->knee_dp_per_ms = 0.85f;
    state->cap_dp_per_ms  = 3.60f;
    state->rem_x          = 0.0f;
    state->rem_y          = 0.0f;
    state->scroll_rem_y   = 0.0f;
}

void aurora_touchpad_reset_Gesture(aurora_touchpad_state_t* state) {
    if (!state) return;
    state->rem_x        = 0.0f;
    state->rem_y        = 0.0f;
    state->scroll_rem_y = 0.0f;
}

aurora_mouse_delta_t aurora_touchpad_step(
    aurora_touchpad_state_t* state,
    float                    delta_dp_x,
    float                    delta_dp_y,
    float                    dt_ms,
    int                      remote_width,
    float                    stage_width_dp
) {
    aurora_mouse_delta_t out = { 0, 0 };
    if (!state) return out;
    if (dt_ms < 1.0f) dt_ms = 1.0f;
    if (dt_ms > 100.0f) dt_ms = 100.0f;

    float dist_dp  = hypotf(delta_dp_x, delta_dp_y);
    float speed    = dist_dp / dt_ms;
    float low_part = fminf(speed, state->knee_dp_per_ms);
    float hi_part  = fmaxf(0.0f, fminf(speed, state->cap_dp_per_ms) - state->knee_dp_per_ms);

    float resolution_scale = 1.6f;
    if (remote_width > 0 && stage_width_dp > 100.0f) {
        resolution_scale = fmaxf(1.15f, fminf(3.2f, ((float)remote_width / stage_width_dp) * 0.62f));
    }

    float gain = state->sensitivity * resolution_scale *
                 (1.0f + state->accel_low * low_part + state->accel_high * hi_part);

    float exact_x = delta_dp_x * gain + state->rem_x;
    float exact_y = delta_dp_y * gain + state->rem_y;

    float trunc_x = truncf(exact_x);
    float trunc_y = truncf(exact_y);

    state->rem_x = exact_x - trunc_x;
    state->rem_y = exact_y - trunc_y;

    if (trunc_x >  4096.0f) trunc_x =  4096.0f;
    if (trunc_x < -4096.0f) trunc_x = -4096.0f;
    if (trunc_y >  4096.0f) trunc_y =  4096.0f;
    if (trunc_y < -4096.0f) trunc_y = -4096.0f;

    out.dx = (int16_t)trunc_x;
    out.dy = (int16_t)trunc_y;
    return out;
}

int16_t aurora_touchpad_scroll(
    aurora_touchpad_state_t* state,
    float                    delta_dp_y,
    bool                     natural_scroll
) {
    if (!state) return 0;
    /* GameStream high-res wheel: 120 units = 1 standard notch */
    float signed_dp = natural_scroll ? delta_dp_y : -delta_dp_y;
    float exact = signed_dp * 4.5f + state->scroll_rem_y;
    float whole = truncf(exact);
    state->scroll_rem_y = exact - whole;
    if (whole >  1200.0f) whole =  1200.0f;
    if (whole < -1200.0f) whole = -1200.0f;
    return (int16_t)whole;
}

/* ============================================================================
 * 6. Smart Multi-Path Route Scoring & Weak-Network Hysteresis
 * ========================================================================== */

static int32_t route_score(const aurora_route_candidate_t* c) {
    if (!c || !c->reachable || !c->cert_verified || c->loss_percent >= 50) {
        return INT32_MIN;
    }
    /* Lower latency/loss/jitter = higher score; LAN gets priority bonus when < 50ms */
    int32_t base = 10000;
    if (c->kind == AURORA_ROUTE_LAN && c->median_rtt_ms <= 50) {
        base += 2500;
    } else if (c->kind == AURORA_ROUTE_TAILNET) {
        base += 300;
    } else if (c->kind == AURORA_ROUTE_PUBLIC_V6 && c->probe_successes >= 2) {
        base += 450;
    }
    base -= (int32_t)(c->median_rtt_ms * 12);
    base -= (int32_t)(c->jitter_ms * 18);
    base -= (int32_t)(c->loss_percent * 140);
    return base;
}

int aurora_route_select_best(
    const aurora_route_candidate_t* candidates,
    size_t                          count
) {
    if (!candidates || count == 0) return -1;
    int     best_idx   = -1;
    int32_t best_score = INT32_MIN;
    for (size_t i = 0; i < count; ++i) {
        int32_t s = route_score(&candidates[i]);
        if (s > best_score) {
            best_score = s;
            best_idx   = (int)i;
        }
    }
    return best_idx;
}

bool aurora_route_should_migrate(
    const aurora_route_candidate_t* active_route,
    uint32_t                        degraded_duration_ms,
    const aurora_route_candidate_t* challenger,
    bool                            privacy_allows_replacement
) {
    if (!privacy_allows_replacement || !challenger || !challenger->reachable || !challenger->cert_verified) {
        return false;
    }
    if (!active_route || !active_route->reachable) {
        return true; /* Immediate failover on dead link */
    }
    /* Return to verified LAN when 3 probes succeed with median RTT <= 50ms */
    if (active_route->kind != AURORA_ROUTE_LAN &&
        challenger->kind == AURORA_ROUTE_LAN &&
        challenger->probe_successes >= 3 &&
        challenger->median_rtt_ms <= 50 &&
        challenger->loss_percent <= 2) {
        return true;
    }
    /* Sustained weak network >= 8000ms per protocol-design/connection.md */
    if (degraded_duration_ms < 8000 || challenger->probe_successes < 2) {
        return false;
    }
    int32_t active_s     = route_score(active_route);
    int32_t challenger_s = route_score(challenger);
    return (challenger_s - active_s) >= 650;
}
