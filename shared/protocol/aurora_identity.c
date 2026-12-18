// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_identity.h"
#include <stdio.h>
#include <string.h>

size_t aurora_grant_scope(int64_t owner, const char *tailnet, size_t tailnet_size,
    const char *host, size_t host_size, const char *client, size_t client_size,
    uint8_t *out, size_t capacity) {
    static const char domain[] = "aurora-tailnet-scope/1"; // Includes the terminating NUL.
    char user[21];
    if (!out || owner <= 0) return 0;
    const int digits = snprintf(user, sizeof(user), "%lld", (long long)owner);
    if (digits <= 0 || (size_t)digits >= sizeof(user)) return 0;
    const char *fields[] = {user, tailnet, host, client};
    const size_t lengths[] = {(size_t)digits, tailnet_size, host_size, client_size};
    size_t needed = sizeof(domain);
    for (int i = 0; i < 4; ++i) {
        if (!fields[i] || !lengths[i] || lengths[i] > 512 || memchr(fields[i], 0, lengths[i])) return 0;
        needed += 2 + lengths[i];
    }
    if (capacity < needed || (host_size == client_size && !memcmp(host, client, host_size))) return 0;
    memcpy(out, domain, sizeof(domain));
    size_t pos = sizeof(domain);
    for (int i = 0; i < 4; ++i) {
        out[pos++] = (uint8_t)(lengths[i] >> 8);
        out[pos++] = (uint8_t)lengths[i];
        memcpy(out + pos, fields[i], lengths[i]);
        pos += lengths[i];
    }
    return pos;
}

int aurora_grant_delay_ms(bool granted, int64_t elapsed_ms) {
    const int interval = granted ? 210000 : 5000;
    if (elapsed_ms < 0 || elapsed_ms >= interval) return 0;
    return interval - (int)elapsed_ms;
}

bool aurora_certificate_pin(const char *hex, size_t length, bool lowercase_only,
                            uint8_t digest[AURORA_SHA256_SIZE]) {
    if (!hex || length != 2 * AURORA_SHA256_SIZE) return false;
    uint8_t parsed[AURORA_SHA256_SIZE] = {0};
    for (size_t i = 0; i < length; ++i) {
        const char c = hex[i];
        unsigned value;
        if (c >= '0' && c <= '9') value = c - '0';
        else if (c >= 'a' && c <= 'f') value = c - 'a' + 10;
        else if (!lowercase_only && c >= 'A' && c <= 'F') value = c - 'A' + 10;
        else return false;
        parsed[i / 2] = (uint8_t)((parsed[i / 2] << 4) | value);
    }
    if (digest) memcpy(digest, parsed, sizeof(parsed));
    return true;
}

static const char kGrantCapability[16] = {
    'A','U','R','O','R','A','-','G','R','A','N','T','/','1','\0','\0'
};
static const char kGrantInstanceTag[4] = { 'A','C','G','1' };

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
    uint8_t count = frame[(1 + AURORA_SHA256_SIZE)];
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
        const uint8_t* slot = frame + (1 + AURORA_SHA256_SIZE) + 1 + (size_t)idx * 16;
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

size_t aurora_pairing_encode_grant_proof(
    const uint8_t* cert_der,
    size_t         cert_len,
    const uint8_t* signature,
    size_t         sig_len,
    uint8_t*       out_buf,
    size_t         out_cap
) {
    if (!cert_der || !signature || !out_buf) return 0;
    if (cert_len == 0 || cert_len > AURORA_MAX_CERT_BYTES) return 0;
    if (sig_len == 0 || sig_len > AURORA_MAX_SIG_BYTES) return 0;
    size_t total = 4 + cert_len + sig_len;
    if (out_cap < total) return 0;

    out_buf[0] = (uint8_t)((cert_len >> 8) & 0xFF);
    out_buf[1] = (uint8_t)(cert_len & 0xFF);
    out_buf[2] = (uint8_t)((sig_len >> 8) & 0xFF);
    out_buf[3] = (uint8_t)(sig_len & 0xFF);
    memcpy(out_buf + 4, cert_der, cert_len);
    memcpy(out_buf + 4 + cert_len, signature, sig_len);
    return total;
}

size_t aurora_pairing_dial_proof_message(const uint8_t challenge[AURORA_BRIDGE_KEY_SIZE],
                                         uint8_t *out, size_t capacity) {
    const size_t prefix = sizeof(AURORA_PAIR_DIAL_DOMAIN) - 1;
    if (!challenge || !out || capacity < prefix + AURORA_BRIDGE_KEY_SIZE) return 0;
    memcpy(out, AURORA_PAIR_DIAL_DOMAIN, prefix);
    memcpy(out + prefix, challenge, AURORA_BRIDGE_KEY_SIZE);
    return prefix + AURORA_BRIDGE_KEY_SIZE;
}

bool aurora_wire_client_proof(const uint8_t *challenge, const uint8_t *digest, uint8_t *output) {
    if (!challenge || !digest || !output) return false;
    const size_t prefix = sizeof(AURORA_CLIENT_PROOF_DOMAIN);
    memcpy(output, AURORA_CLIENT_PROOF_DOMAIN, prefix);
    memcpy(output + prefix, challenge, AURORA_CHALLENGE_SIZE);
    memcpy(output + prefix + AURORA_CHALLENGE_SIZE, digest, AURORA_SHA256_SIZE);
    return true;
}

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
    const size_t len = AURORA_PAIR_REQUEST_SIZE;
    if (!out_buf || out_cap < len) return 0;
    memcpy(out_buf, literal, len);
    return len;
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

aurora_grant_reply_t aurora_pairing_parse_grant_reply(
    const uint8_t* frame,
    size_t         frame_len
) {
    if (!frame || frame_len != 1) return AURORA_GRANT_REPLY_INVALID;
    switch (frame[0]) {
        case 0: return AURORA_GRANT_REPLY_REJECTED;
        case 5: return AURORA_GRANT_REPLY_ACCEPTED;
        case 6: return AURORA_GRANT_REPLY_UNSUPPORTED;
        case 7: return AURORA_GRANT_REPLY_UNAVAILABLE;
        default: return AURORA_GRANT_REPLY_INVALID;
    }
}

bool aurora_pairing_parse_request(const uint8_t *frame, size_t len, aurora_pair_request_kind_t *kind) {
    uint8_t expected[AURORA_PAIR_REQUEST_SIZE];
    if (!frame || !kind || len != sizeof(expected)) return false;
    for (int i = AURORA_PAIR_REQ_PAIR; i <= AURORA_PAIR_REQ_CLIENT_GRANT; ++i) {
        const aurora_pair_request_kind_t candidate = (aurora_pair_request_kind_t)i;
        if (aurora_pairing_request_frame(candidate, expected, sizeof(expected)) == len &&
            memcmp(frame, expected, len) == 0) {
            *kind = candidate;
            return true;
        }
    }
    return false;
}

bool aurora_pairing_encode_offer(const char *marker, size_t marker_len, const char *pin, size_t pin_len,
                                 uint8_t out[AURORA_PAIR_OFFER_SIZE]) {
    if (!marker || marker_len != 32 || !pin || pin_len != 4 || !out) return false;
    out[0] = 1;
    memcpy(out + 1, marker, 32);
    memcpy(out + 33, pin, 4);
    return true;
}

bool aurora_pairing_encode_host_identity(const uint8_t *digest, size_t len,
                                         uint8_t out[AURORA_HOST_IDENTITY_FRAME_SIZE]) {
    if (!digest || len != AURORA_SHA256_SIZE || !out) return false;
    out[0] = 2;
    memcpy(out + 1, digest, len);
    return true;
}

bool aurora_pairing_encode_grant_reply(aurora_grant_reply_t reply, uint8_t *out) {
    if (!out) return false;
    switch (reply) {
        case AURORA_GRANT_REPLY_REJECTED:    *out = 0; break;
        case AURORA_GRANT_REPLY_ACCEPTED:    *out = 5; break;
        case AURORA_GRANT_REPLY_UNSUPPORTED: *out = 6; break;
        case AURORA_GRANT_REPLY_UNAVAILABLE: *out = 7; break;
        default: return false;
    }
    return true;
}
