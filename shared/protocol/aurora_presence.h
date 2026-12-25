// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AURORA_PRESENCE_PORT 48988
#define AURORA_PRESENCE_PACKET_SIZE     192
#define AURORA_PRESENCE_MAGIC_LEN       17
#define AURORA_PRESENCE_NONCE_SIZE      16
#define AURORA_PRESENCE_GUID_SIZE       16
#define AURORA_PRESENCE_NAME_MAX        140

enum {
    PRESENCE_KIND_OFFSET     = 17,
    PRESENCE_NONCE_OFFSET    = 18,
    PRESENCE_ID_OFFSET       = 34,
    PRESENCE_PLATFORM_OFFSET = 50,
    PRESENCE_HOSTING_OFFSET  = 51,
    PRESENCE_NAME_OFFSET     = 52
};

#ifdef __cplusplus
extern "C" {
#endif

enum {
    AURORA_ADDRESS_OTHER, AURORA_ADDRESS_LAN_V4, AURORA_ADDRESS_TAILNET_NODE,
    AURORA_ADDRESS_TAILNET_RESERVED, AURORA_ADDRESS_PUBLIC_V6
};
enum {
    AURORA_NODE_UNKNOWN, AURORA_NODE_STARTING, AURORA_NODE_STOPPED,
    AURORA_NODE_LOGIN, AURORA_NODE_APPROVAL, AURORA_NODE_CONNECTED
};
int aurora_tailnet_state(const char *state, size_t length);
// Raw address bytes use network order. Integer IPv4 values use 0xc0a80101 for 192.168.1.1.
int aurora_address_kind(const uint8_t *ip, size_t size);
int aurora_ipv4_kind(uint32_t ip);
uint32_t aurora_lan_broadcast(uint32_t local, uint32_t mask);
bool aurora_lan_contains(uint32_t local, uint32_t mask, uint32_t peer);

/* Batch-local positive tokens, assigned by equality, never hashes or addresses.
 * identity groups announcements (or an already validated peer binding).
 * host identifies the streaming server independently. Zero means unavailable.
 * live requires an actual response. A mesh status flag alone is insufficient. */
typedef struct {
    int32_t identity, host;
    bool mesh, live, stream;
} aurora_presence_candidate;

/* Indices into the input batch. Missing sides are -1. */
typedef struct {
    int32_t primary, lan, mesh;
    bool online, can_stream;
} aurora_presence_row;

/* A conflicting pair of live identities suppresses even a saved identity. */
int32_t aurora_presence_identity(int32_t first, int32_t alternate, int32_t saved);

/* Supply count rows of scratch/output space. Desktop keeps distinct mesh peers,
 * mobile catalogs keyed by streaming host enable unique_hosts. */
size_t aurora_presence_merge(const aurora_presence_candidate *items, size_t count,
                             bool unique_hosts, aurora_presence_row *rows);

/* Single-account catalog, including all aliases. Return indices to forget,
 * or zero for stale, online, or unidentified targets. Caller provides count
 * slots and must discard results when the account or scan changes. */
size_t aurora_presence_forget(const aurora_presence_candidate *items, size_t count,
                              size_t selected, int32_t *indices);

#define AURORA_SERVERINFO_MAX_BYTES 32768

/* XML adapters supply writable, NUL-terminated values in field-name order.
 * NULL means absent. Normalization trims in place. Results borrow those
 * buffers or static defaults. No field constitutes proof of identity. */
typedef struct {
    const char *id, *hostname, *app_version, *gfe_version, *mac;
    bool paired, probing, power, privacy, display_off, displays;
    int32_t width, height, codecs, current_game, http_port, https_port;
    // Launch hints are usable only from authenticated, paired serverinfo.
    int32_t desktop_app_id;
    bool rtsp_batch;
} aurora_serverinfo;

// GET /aurora-wallpaper is a preview of the host wallpaper, not a screen capture.
enum { AURORA_WALLPAPER_MAX_BYTES = 512 * 1024, AURORA_WALLPAPER_MAX_EDGE = 960,
       AURORA_WALLPAPER_TIMEOUT_MS = 3500, AURORA_WALLPAPER_REFRESH_MS = 120000,
       AURORA_WALLPAPER_QUERY_SIZE = 74 };
bool aurora_wallpaper_query(const char *revision, char *out, size_t capacity);
bool aurora_wallpaper_valid(const uint8_t *data, size_t size, int width, int height);

size_t aurora_serverinfo_count(void);
const char *aurora_serverinfo_name(size_t index);
/* Zero means an unknown port. A known HTTPS endpoint always wins. */
bool aurora_serverinfo_normalize(char *const *values, size_t count, int32_t http,
                                 int32_t https, aurora_serverinfo *out);

#define AURORA_PRESENCE_DECODED_MAX (3 * AURORA_PRESENCE_NAME_MAX)
// The returned pointer may point inside out after trimming whitespace.
const char *aurora_presence_name_decode(const uint8_t *field, char out[AURORA_PRESENCE_DECODED_MAX + 1]);
size_t aurora_presence_name_encode(const char *src, size_t length, char *dst, size_t capacity);

typedef enum aurora_platform_e {
    AURORA_PLATFORM_UNKNOWN = 0,
    AURORA_PLATFORM_WINDOWS = 1,
    AURORA_PLATFORM_MACOS   = 2,
    AURORA_PLATFORM_ANDROID = 3,
    AURORA_PLATFORM_IOS     = 4
} aurora_platform_t;

typedef struct aurora_presence_info_s {
    uint8_t           uuid_rfc4122[16]; /* Big-endian canonical RFC 4122 UUID */
    aurora_platform_t platform;
    bool              hosting;
    char              name[AURORA_PRESENCE_NAME_MAX + 1];
    char wallpaper_revision[17]; /* lower-case SHA-256 prefix, or empty */
} aurora_presence_info_t;

void aurora_presence_write_revision(uint8_t *packet, const char *revision);
void aurora_presence_read_revision(const uint8_t *packet, char revision[17]);

const char* aurora_platform_name(aurora_platform_t platform);

bool aurora_presence_encode_request(
    const uint8_t nonce[AURORA_PRESENCE_NONCE_SIZE],
    uint8_t       out_packet[AURORA_PRESENCE_PACKET_SIZE]);

bool aurora_presence_encode_reply(
    const uint8_t                 request_packet[AURORA_PRESENCE_PACKET_SIZE],
    const aurora_presence_info_t* local_info,
    uint8_t                       out_packet[AURORA_PRESENCE_PACKET_SIZE]);

bool aurora_presence_decode_reply(
    const uint8_t           reply_packet[AURORA_PRESENCE_PACKET_SIZE],
    size_t                  reply_len,
    const uint8_t           request_packet[AURORA_PRESENCE_PACKET_SIZE],
    const uint8_t           local_uuid_rfc4122[16],
    const char*             fallback_address,
    aurora_presence_info_t* out_info);

void aurora_uuid_format(const uint8_t uuid_rfc4122[16], char out_str[37]);
bool aurora_uuid_parse(const char* str, uint8_t out_uuid_rfc4122[16]);

int aurora_utf8_seq_size(uint8_t lead);

bool aurora_utf8_cont_valid(uint8_t lead, uint8_t next, int offset);

bool aurora_presence_matches(const uint8_t *packet, size_t size, uint8_t kind);

bool aurora_wire_presence_request(const uint8_t *nonce, uint8_t *out_packet);

bool aurora_wire_presence_reply(const uint8_t *nonce, const uint8_t *uuid,
                                               uint8_t platform, bool hosting, uint8_t *out);

bool aurora_wire_presence_decode(const uint8_t *packet, size_t size,
                                                const uint8_t *request, size_t request_size,
                                                const uint8_t *local_uuid, uint8_t uuid[16]);

#ifdef __cplusplus
}
#endif
