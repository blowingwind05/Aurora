// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define AURORA_SHA256_SIZE              32
#define AURORA_BRIDGE_KEY_SIZE          32
#define AURORA_PAIR_DIAL_DOMAIN "AURORA/PAIR/DIAL/1"
#define AURORA_CHALLENGE_SIZE           96
#define AURORA_TRANSCRIPT_SIZE          150
#define AURORA_MAX_CERT_BYTES           4096
#define AURORA_MAX_SIG_BYTES            1024
#define AURORA_CLIENT_PROOF_DOMAIN "aurora-client-proof/1"
#define AURORA_HOST_ROUTES_LIMIT        4
#define AURORA_HOST_ROUTES_FRAME_SIZE   98
#define AURORA_GRANT_CHALLENGE_SIZE     195
#define AURORA_GRANT_INSTANCE_SIZE      12

typedef struct aurora_host_routes_s {
    uint8_t cert_sha256[AURORA_SHA256_SIZE];
    uint8_t ipv6_count;
    uint8_t public_ipv6[AURORA_HOST_ROUTES_LIMIT][16];
    bool    supports_client_grant;
    bool    has_grant_instance;
    uint8_t grant_instance[AURORA_GRANT_INSTANCE_SIZE];
} aurora_host_routes_t;

typedef struct aurora_grant_challenge_s {
    uint8_t              challenge[AURORA_CHALLENGE_SIZE];
    aurora_host_routes_t routes;
} aurora_grant_challenge_t;

// One terminating NUL is part of the signed bytes.

#ifdef __cplusplus
extern "C" {
#endif

#define AURORA_PAIR_REQUEST_SIZE 14
#define AURORA_PAIR_OFFER_SIZE          37
#define AURORA_HOST_IDENTITY_FRAME_SIZE 33

// Milliseconds remaining until the next background refresh of a device grant.
int aurora_grant_delay_ms(bool granted, int64_t elapsed_ms);

// Bytes hashed by the host and client to bind a grant to this tailnet and
// these two stable node IDs. Use an integer owner, never a floating JSON ID.
#define AURORA_GRANT_SCOPE_MAX 1590
size_t aurora_grant_scope(int64_t owner, const char *tailnet, size_t tailnet_size,
    const char *host, size_t host_size, const char *client, size_t client_size,
    uint8_t *out, size_t capacity);

typedef enum aurora_pair_request_kind_e {
    AURORA_PAIR_REQ_PAIR          = 0, /* AURORA/PAIR/1\n */
    AURORA_PAIR_REQ_HOST_IDENTITY = 1, /* AURORA/CERT/1\n */
    AURORA_PAIR_REQ_HOST_ROUTES   = 2, /* AURORA/CERT/2\n */
    AURORA_PAIR_REQ_CLIENT_GRANT  = 3  /* AURORA/AUTH/1\n */
} aurora_pair_request_kind_t;

typedef enum aurora_grant_reply_e {
    AURORA_GRANT_REPLY_INVALID     = -1,
    AURORA_GRANT_REPLY_REJECTED    = 0,
    AURORA_GRANT_REPLY_ACCEPTED    = 1,
    AURORA_GRANT_REPLY_UNSUPPORTED = 2,
    AURORA_GRANT_REPLY_UNAVAILABLE = 3
} aurora_grant_reply_t;

typedef struct aurora_pair_offer_s {
    bool rejected;
    char marker[33]; /* 32 lowercase hex chars + NUL */
    char pin[5];     /* 4 ASCII digits + NUL */
} aurora_pair_offer_t;

size_t aurora_pairing_request_frame(
    aurora_pair_request_kind_t kind,
    uint8_t*                   out_buf,
    size_t                     out_cap);

bool aurora_pairing_parse_offer(
    const uint8_t*       frame,
    size_t               frame_len,
    aurora_pair_offer_t* out_offer);

bool aurora_pairing_parse_host_identity(
    const uint8_t* frame,
    size_t         frame_len,
    uint8_t        out_cert_sha256[AURORA_SHA256_SIZE]);

aurora_grant_reply_t aurora_pairing_parse_grant_reply(
    const uint8_t* frame,
    size_t         frame_len);

bool aurora_pairing_parse_request(const uint8_t *frame, size_t len, aurora_pair_request_kind_t *kind);
bool aurora_pairing_encode_offer(const char *marker, size_t marker_len, const char *pin, size_t pin_len,
                                 uint8_t out[AURORA_PAIR_OFFER_SIZE]);
bool aurora_pairing_encode_host_identity(const uint8_t *digest, size_t len,
                                         uint8_t out[AURORA_HOST_IDENTITY_FRAME_SIZE]);
bool aurora_pairing_encode_grant_reply(aurora_grant_reply_t reply, uint8_t *out);

size_t aurora_pairing_encode_grant_proof(
    const uint8_t* cert_der,
    size_t         cert_len,
    const uint8_t* signature,
    size_t         sig_len,
    uint8_t*       out_buf,
    size_t         out_cap);

// Parse the exact DER SHA-256 digest. The desktop process channel uses lowercase only.
// Pass NULL for validation only. Invalid input never modifies the destination.
bool aurora_certificate_pin(const char *hex, size_t length, bool lowercase_only,
                            uint8_t digest[AURORA_SHA256_SIZE]);

size_t aurora_pairing_dial_proof_message(const uint8_t challenge[AURORA_BRIDGE_KEY_SIZE],
                                         uint8_t *out, size_t capacity);
bool aurora_wire_client_proof(const uint8_t *challenge, const uint8_t *digest, uint8_t *output);

bool aurora_pairing_parse_host_routes(
    const uint8_t*        frame,
    size_t                frame_len,
    aurora_host_routes_t* out_routes);

bool aurora_pairing_parse_grant_challenge(
    const uint8_t*            frame,
    size_t                    frame_len,
    aurora_grant_challenge_t* out_offer);

#ifdef __cplusplus
}
#endif
