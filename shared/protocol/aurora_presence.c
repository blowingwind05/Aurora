// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_presence.h"
#include <string.h>

int aurora_tailnet_state(const char *state, size_t length) {
    static const struct { const char *name; int value; } states[] = {
        {"Running", AURORA_NODE_CONNECTED}, {"NeedsLogin", AURORA_NODE_LOGIN},
        {"NeedsMachineAuth", AURORA_NODE_APPROVAL}, {"Stopped", AURORA_NODE_STOPPED},
        {"Starting", AURORA_NODE_STARTING}, {"NoState", AURORA_NODE_STARTING}
    };
    if (state) {
        for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); ++i)
            if (strlen(states[i].name) == length && !memcmp(state, states[i].name, length))
                return states[i].value;
    }
    return AURORA_NODE_UNKNOWN;
}

int aurora_ipv4_kind(uint32_t ip) {
    const unsigned first = ip >> 24;
    if (!first || first == 127 || first >= 224) return AURORA_ADDRESS_OTHER;
    // Benchmarking space is also used for proxy TUNs and synthetic DNS answers.
    if ((ip & 0xfffe0000u) == 0xc6120000u) return AURORA_ADDRESS_OTHER;
    if ((ip & 0xffc00000u) != 0x64400000u) return AURORA_ADDRESS_LAN_V4;
    // Preserve the desktop discovery exclusions for Tailscale service ranges.
    const unsigned second = (ip >> 16) & 255, third = (ip >> 8) & 255;
    if ((second == 100 && (third == 0 || third == 100)) ||
        (second == 115 && (third == 92 || third == 93)) || ip == 0x64656667u)
        return AURORA_ADDRESS_TAILNET_RESERVED;
    return AURORA_ADDRESS_TAILNET_NODE;
}

int aurora_address_kind(const uint8_t *ip, size_t size) {
    if (!ip) return AURORA_ADDRESS_OTHER;
    if (size == 4)
        return aurora_ipv4_kind((uint32_t)ip[0] << 24 | (uint32_t)ip[1] << 16 |
                                (uint32_t)ip[2] << 8 | ip[3]);
    if (size != 16) return AURORA_ADDRESS_OTHER;
    static const uint8_t benchmark[] = {0x20, 0x01, 0x00, 0x02, 0x00, 0x00};
    if (!memcmp(ip, benchmark, sizeof(benchmark))) return AURORA_ADDRESS_OTHER;
    if ((ip[0] & 0xe0) == 0x20) return AURORA_ADDRESS_PUBLIC_V6;
    static const uint8_t dns[16] = {0xfd, 0x7a, 0x11, 0x5c, 0xa1, 0xe0, [15] = 0x53};
    if (memcmp(ip, dns, 6)) return AURORA_ADDRESS_OTHER;
    if ((ip[6] == 0x0b && ip[7] == 0x1a) || !memcmp(ip, dns, 16))
        return AURORA_ADDRESS_TAILNET_RESERVED;
    return AURORA_ADDRESS_TAILNET_NODE;
}

uint32_t aurora_lan_broadcast(uint32_t local, uint32_t mask) {
    const uint32_t hosts = ~mask;
    if (aurora_ipv4_kind(local) != AURORA_ADDRESS_LAN_V4 || !mask || hosts < 3 ||
        (hosts & (hosts + 1))) return 0;
    return local | hosts;
}

bool aurora_lan_contains(uint32_t local, uint32_t mask, uint32_t peer) {
    const uint32_t broadcast = aurora_lan_broadcast(local, mask);
    return broadcast && peer != local && peer != broadcast && peer != (local & mask) &&
           (peer & mask) == (local & mask) && aurora_ipv4_kind(peer) == AURORA_ADDRESS_LAN_V4;
}

int32_t aurora_presence_identity(int32_t first, int32_t alternate, int32_t saved) {
    if (first && alternate && first != alternate) return 0;
    return first ? first : (alternate ? alternate : saved);
}

static bool same_device(const aurora_presence_candidate *a, const aurora_presence_candidate *b) {
    if (a->host && b->host) return a->host == b->host;
    return a->identity > 0 && a->identity == b->identity;
}

static int presence_rank(const aurora_presence_candidate *item) {
    return item->stream ? 2 : (item->live ? 1 : 0);
}

static aurora_presence_row presence_row(const aurora_presence_candidate *items,
                                        int32_t lan, int32_t mesh) {
    const int local = lan < 0 ? -1 : presence_rank(&items[lan]);
    const int remote = mesh < 0 ? -1 : presence_rank(&items[mesh]);
    aurora_presence_row row;
    row.primary = local >= remote ? lan : mesh;
    /* A failed saved address must not mask a responding mesh endpoint. */
    row.lan = local == 0 && remote > 0 ? -1 : lan;
    row.mesh = mesh;
    row.online = local > 0 || remote > 0;
    row.can_stream = local == 2 || remote == 2;
    return row;
}

size_t aurora_presence_merge(const aurora_presence_candidate *items, size_t count,
                             bool unique_hosts, aurora_presence_row *rows) {
    if (!items || !rows || count > INT32_MAX) return 0;
    size_t split = 0, used = 0;
    for (size_t i = 0; i < count; ++i)
        if (items[i].mesh) ++split;

    /* Reserve the prefix for mesh peers. Keep the first LAN announcement
     * unless a later address has stronger evidence for the same device. */
    size_t end = split;
    for (int32_t i = 0; i < (int32_t)count; ++i) {
        if (items[i].mesh || !items[i].identity) continue;
        size_t slot = split;
        while (slot < end && items[rows[slot].lan].identity != items[i].identity) ++slot;
        if (slot == end) ++end;
        else if (presence_rank(&items[rows[slot].lan]) >= presence_rank(&items[i])) continue;
        rows[slot] = presence_row(items, i, -1);
    }

    for (int32_t i = 0; i < (int32_t)count; ++i) {
        if (!items[i].mesh || !items[i].identity) continue;
        int32_t lan = -1;
        for (size_t j = split; j < end; ++j) {
            const int32_t k = rows[j].lan;
            if (k < 0 || items[k].identity != items[i].identity) continue;
            if (items[k].host && items[i].host && items[k].host != items[i].host) break;
            lan = k;
            rows[j].lan = -1;
            break;
        }
        rows[used++] = presence_row(items, lan, i);
    }
    for (size_t j = split; j < end; ++j)
        if (rows[j].lan >= 0) rows[used++] = rows[j];

    /* Mobile manual entries can have a server UUID but no announcement.
     * Select one whole binding, never splice addresses across different peers. */
    if (unique_hosts) {
        size_t kept = 0;
        for (size_t i = 0; i < used; ++i) {
            const aurora_presence_candidate *candidate = &items[rows[i].primary];
            size_t j = 0;
            for (; j < kept; ++j) {
                const aurora_presence_candidate *previous = &items[rows[j].primary];
                if (same_device(candidate, previous)) break;
            }
            if (j == kept) rows[kept++] = rows[i];
            else if (presence_rank(&items[rows[i].primary]) > presence_rank(&items[rows[j].primary]))
                rows[j] = rows[i];
        }
        used = kept;
    }
    return used;
}

size_t aurora_presence_forget(const aurora_presence_candidate *items, size_t count,
                              size_t selected, int32_t *indices) {
    if (!items || !indices || selected >= count || count > INT32_MAX) return 0;
    const aurora_presence_candidate *target = &items[selected];
    if (target->identity <= 0 && target->host <= 0) return 0;
    size_t used = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!same_device(target, &items[i])) continue;
        if (items[i].live || items[i].stream) return 0;
        indices[used++] = (int32_t)i;
    }
    return used;
}

static const char aurora_presence_magic[AURORA_PRESENCE_MAGIC_LEN] = {
    'A','U','R','O','R','A','/','P','R','E','S','E','N','C','E','/','1'
};

static void aurora_swap_guid(uint8_t guid[16]) {
    /* .NET Guid stores Data1 (4B), Data2 (2B), Data3 (2B) in little-endian. */
    uint8_t tmp;
    tmp = guid[0]; guid[0] = guid[3]; guid[3] = tmp;
    tmp = guid[1]; guid[1] = guid[2]; guid[2] = tmp;
    tmp = guid[4]; guid[4] = guid[5]; guid[5] = tmp;
    tmp = guid[6]; guid[6] = guid[7]; guid[7] = tmp;
}

static bool aurora_zero_bytes(const uint8_t* buf, size_t len) {
    uint8_t acc = 0;
    for (size_t i = 0; i < len; ++i) {
        acc |= buf[i];
    }
    return acc == 0;
}

int aurora_utf8_seq_size(uint8_t lead) {
    if (lead < 0x80) return 1;
    if (lead >= 0xC2 && lead <= 0xDF) return 2;
    if (lead >= 0xE0 && lead <= 0xEF) return 3;
    if (lead >= 0xF0 && lead <= 0xF4) return 4;
    return 0;
}

bool aurora_utf8_cont_valid(uint8_t lead, uint8_t next, int offset) {
    if ((next & 0xC0) != 0x80) return false;
    if (offset != 1) return true;
    if (lead == 0xE0 && next < 0xA0) return false;
    if (lead == 0xED && next >= 0xA0) return false;
    if (lead == 0xF0 && next < 0x90) return false;
    if (lead == 0xF4 && next >= 0x90) return false;
    return true;
}

bool aurora_presence_matches(const uint8_t *packet, size_t size, uint8_t kind) {
    return packet && size == AURORA_PRESENCE_PACKET_SIZE &&
           packet[PRESENCE_KIND_OFFSET] == kind &&
           !memcmp(packet, aurora_presence_magic, AURORA_PRESENCE_MAGIC_LEN);
}

enum { revision_offset = AURORA_PRESENCE_PACKET_SIZE - 12 };
static const char revision_magic[] = "AWP1";
static const char hex_digits[] = "0123456789abcdef";

static bool has_revision(const uint8_t *field) {
    return field[revision_offset - PRESENCE_NAME_OFFSET - 1] == 0 &&
           !memcmp(field + revision_offset - PRESENCE_NAME_OFFSET, revision_magic, 4);
}

void aurora_presence_write_revision(uint8_t *packet, const char *revision) {
    if (!packet || !revision || packet[PRESENCE_HOSTING_OFFSET] != 1 ||
        !aurora_zero_bytes(packet + revision_offset - 1, 13)) return;
    uint8_t raw[8] = {0};
    for (size_t i = 0; i < 16; ++i) {
        const char *digit = strchr(hex_digits, revision[i]);
        if (!digit || !revision[i]) return;
        raw[i / 2] = (uint8_t)((raw[i / 2] << 4) | (digit - hex_digits));
    }
    if (revision[16]) return;
    memcpy(packet + revision_offset, revision_magic, 4);
    memcpy(packet + revision_offset + 4, raw, sizeof(raw));
}

void aurora_presence_read_revision(const uint8_t *packet, char revision[17]) {
    revision[0] = 0;
    if (!packet || packet[PRESENCE_HOSTING_OFFSET] != 1 ||
        !has_revision(packet + PRESENCE_NAME_OFFSET)) return;
    for (int i = 0; i < 8; ++i) {
        const uint8_t byte = packet[revision_offset + 4 + i];
        revision[2*i] = hex_digits[byte >> 4];
        revision[2*i+1] = hex_digits[byte & 15];
    }
    revision[16] = 0;
}

bool aurora_wire_presence_request(const uint8_t *nonce, uint8_t *out_packet) {
    if (!nonce || !out_packet) return false;
    memset(out_packet, 0, AURORA_PRESENCE_PACKET_SIZE);
    memcpy(out_packet, aurora_presence_magic, AURORA_PRESENCE_MAGIC_LEN);
    out_packet[PRESENCE_KIND_OFFSET] = 1;
    memcpy(out_packet + PRESENCE_NONCE_OFFSET, nonce, AURORA_PRESENCE_NONCE_SIZE);
    memcpy(out_packet + PRESENCE_ID_OFFSET, revision_magic, 4);
    return true;
}

bool aurora_wire_presence_reply(const uint8_t *nonce, const uint8_t *uuid,
                                               uint8_t platform, bool hosting, uint8_t *out) {
    if (!uuid || aurora_zero_bytes(uuid, 16) || !aurora_wire_presence_request(nonce, out)) return false;
    out[PRESENCE_KIND_OFFSET] = 2;
    memcpy(out + PRESENCE_ID_OFFSET, uuid, 16);
    aurora_swap_guid(out + PRESENCE_ID_OFFSET);
    out[PRESENCE_PLATFORM_OFFSET] = platform;
    out[PRESENCE_HOSTING_OFFSET] = hosting ? 1 : 0;
    return true;
}

bool aurora_wire_presence_decode(const uint8_t *packet, size_t size,
                                                const uint8_t *request, size_t request_size,
                                                const uint8_t *local_uuid, uint8_t uuid[16]) {
    if (!uuid || !aurora_presence_matches(packet, size, 2) ||
        !aurora_presence_matches(request, request_size, 1) ||
        memcmp(packet + PRESENCE_NONCE_OFFSET, request + PRESENCE_NONCE_OFFSET, AURORA_PRESENCE_NONCE_SIZE))
        return false;
    memcpy(uuid, packet + PRESENCE_ID_OFFSET, 16);
    aurora_swap_guid(uuid);
    return !aurora_zero_bytes(uuid, 16) && (!local_uuid || memcmp(local_uuid, uuid, 16) != 0);
}

static const char *const server_fields[] = {
    "uniqueid", "hostname", "PairStatus", "appversion", "GfeVersion", "mac",
    "AuroraEncoderStatus", "AuroraPower", "AuroraSessionPrivacy",
    "AuroraSessionPrivacyDisplayOff", "AuroraSessionDisplays", "AuroraDisplayWidth",
    "AuroraDisplayHeight", "ServerCodecModeSupport", "state", "currentgame", "HttpsPort",
    "AuroraDesktopAppId", "AuroraRtspBatch"
};

bool aurora_wallpaper_query(const char *revision, char *out, size_t capacity) {
    const size_t length = revision ? strlen(revision) : 0;
    if (!out || (length && length != 64) || capacity < 10 + length) return false;
    for (size_t i = 0; i < length; ++i) {
        const char c = revision[i];
        if (!(c >= '0' && c <= '9') && !(c >= 'A' && c <= 'F')) return false;
    }
    memcpy(out, "revision=", 9);
    if (length) memcpy(out + 9, revision, length);
    out[9 + length] = 0;
    return true;
}

bool aurora_wallpaper_valid(const uint8_t *data, size_t size, int width, int height) {
    return data && size >= 4 && size <= AURORA_WALLPAPER_MAX_BYTES &&
        data[0] == 0xff && data[1] == 0xd8 && data[size-2] == 0xff && data[size-1] == 0xd9 &&
        width > 0 && width <= AURORA_WALLPAPER_MAX_EDGE && height > 0 && height <= AURORA_WALLPAPER_MAX_EDGE;
}

size_t aurora_serverinfo_count(void) {
    return sizeof(server_fields) / sizeof(server_fields[0]);
}

const char *aurora_serverinfo_name(size_t index) {
    return index < aurora_serverinfo_count() ? server_fields[index] : NULL;
}

static char *server_value(char *const *values, const char *key) {
    for (size_t i = 0; i < aurora_serverinfo_count(); ++i)
        if (!strcmp(key, server_fields[i])) return values[i];
    return NULL;
}

// XML libraries have already decoded the text. Count UTF-16 units as in
// QString, including JNI's two three-byte surrogate encodings per astral scalar.
static char *server_trim(char *text, size_t limit) {
    if (!text) return NULL;
    char *first = NULL, *end = text;
    size_t units = 0, length = 0;
    for (char *p = text; *p;) {
        char *start = p;
        unsigned char lead = (unsigned char)*p++;
        int n = aurora_utf8_seq_size(lead);
        if (!n) return NULL;
        unsigned cp = n == 1 ? lead : lead & (0x7f >> n);
        for (int i = 1; i < n; ++i) {
            if ((*p & 0xc0) != 0x80) return NULL;
            cp = (cp << 6) | (*p++ & 63);
        }
        bool space = (cp >= 9 && cp <= 13) || cp == 32 || cp == 0x85 || cp == 0xa0 ||
            cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200a) || cp == 0x2028 ||
            cp == 0x2029 || cp == 0x202f || cp == 0x205f || cp == 0x3000;
        if (!first && !space) first = start;
        if (first) units += n == 4 ? 2 : 1;
        if (!space) {
            length = units;
            end = p;
        }
    }
    if (!first || length > limit) return NULL;
    *end = 0;
    return first;
}

size_t aurora_presence_name_encode(const char* src, size_t in_len, char* dst, size_t max_bytes) {
    if (!src || !dst || !max_bytes) return 0;
    size_t out_pos = 0;
    for (size_t pos = 0; pos < in_len; ) {
        uint8_t lead = (uint8_t)src[pos];
        int expected = aurora_utf8_seq_size(lead);
        int valid_len = 1;
        while (valid_len < expected && (pos + (size_t)valid_len) < in_len &&
               aurora_utf8_cont_valid(lead, (uint8_t)src[pos + (size_t)valid_len], valid_len)) {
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

const char *aurora_presence_name_decode(const uint8_t *field, char out[AURORA_PRESENCE_DECODED_MAX + 1]) {
    if (!field || !out) return NULL;
    size_t len = has_revision(field) ? revision_offset - PRESENCE_NAME_OFFSET : AURORA_PRESENCE_NAME_MAX;
    while (len && !field[len - 1]) --len;
    if (!len || memchr(field, 0, len)) return NULL;
    const size_t bytes = aurora_presence_name_encode((const char *)field, len, out, AURORA_PRESENCE_DECODED_MAX);
    out[bytes] = 0;
    const char *name = server_trim(out, SIZE_MAX);
    if (!name) return NULL;
    // Desktop trims Unicode space before rejecting interior C0 and C1 controls.
    for (const uint8_t *p = (const uint8_t *)name; *p; ++p) {
        if (*p < 32 || *p == 127 || (*p == 0xc2 && p[1] < 0xa0)) return NULL;
    }
    return name;
}

static inline int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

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
    return aurora_wire_presence_request(nonce, out_packet);
}

bool aurora_presence_encode_reply(
    const uint8_t                 request_packet[AURORA_PRESENCE_PACKET_SIZE],
    const aurora_presence_info_t* local_info,
    uint8_t                       out_packet[AURORA_PRESENCE_PACKET_SIZE]
) {
    if (!local_info || !aurora_presence_matches(request_packet, AURORA_PRESENCE_PACKET_SIZE, 1) ||
        !aurora_wire_presence_reply(request_packet + PRESENCE_NONCE_OFFSET, local_info->uuid_rfc4122,
                                    (uint8_t)local_info->platform, local_info->hosting, out_packet)) return false;

    size_t len = 0;
    while (len < sizeof(local_info->name) && local_info->name[len]) ++len;
    aurora_presence_name_encode(local_info->name, len, (char *)out_packet + PRESENCE_NAME_OFFSET,
                                AURORA_PRESENCE_NAME_MAX);
    if (!memcmp(request_packet + PRESENCE_ID_OFFSET, revision_magic, 4))
        aurora_presence_write_revision(out_packet, local_info->wallpaper_revision);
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
    uint8_t uuid[16];
    if (!out_info || !aurora_wire_presence_decode(reply_packet, reply_len, request_packet,
            AURORA_PRESENCE_PACKET_SIZE, local_uuid_rfc4122, uuid)) return false;

    memset(out_info, 0, sizeof(*out_info));
    memcpy(out_info->uuid_rfc4122, uuid, 16);
    aurora_presence_read_revision(reply_packet, out_info->wallpaper_revision);

    uint8_t raw_plat = reply_packet[PRESENCE_PLATFORM_OFFSET];
    switch (raw_plat) {
        case 1: out_info->platform = AURORA_PLATFORM_WINDOWS; break;
        case 2: out_info->platform = AURORA_PLATFORM_MACOS;   break;
        case 3: out_info->platform = AURORA_PLATFORM_ANDROID; break;
        case 4: out_info->platform = AURORA_PLATFORM_IOS;     break;
        default: out_info->platform = AURORA_PLATFORM_UNKNOWN; break;
    }
    out_info->hosting = (reply_packet[PRESENCE_HOSTING_OFFSET] == 1);
    char name[AURORA_PRESENCE_DECODED_MAX + 1];
    const char *decoded = aurora_presence_name_decode(reply_packet + PRESENCE_NAME_OFFSET, name);
    const char *source = decoded ? decoded : fallback_address;
    if (source) aurora_presence_name_encode(source, strlen(source), out_info->name, AURORA_PRESENCE_NAME_MAX);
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

static int32_t server_number(char *text, int32_t max, int32_t fallback) {
    const char *p = server_trim(text, SIZE_MAX);
    if (!p) return fallback;
    int32_t result = 0;
    for (; *p; ++p) {
        int digit = *p - '0';
        if (digit < 0 || digit > 9 || result > (max - digit) / 10) return fallback;
        result = result * 10 + digit;
    }
    return result;
}

static bool server_is(const char *value, const char *expected) {
    return value && !strcmp(value, expected);
}

bool aurora_serverinfo_normalize(char *const *values, size_t count, int32_t http,
                                 int32_t https, aurora_serverinfo *out) {
    if (!values || !out || count != aurora_serverinfo_count() ||
        http < 0 || http > 65535 || https < 0 || https > 65535) return false;
#define FIELD(name) server_value(values, name)
    aurora_serverinfo info = {0};
    info.id = server_trim(FIELD("uniqueid"), 128);
    info.hostname = server_trim(FIELD("hostname"), SIZE_MAX);
    if (!info.id || !info.hostname || !FIELD("PairStatus") || !FIELD("appversion")) return false;
    info.paired = server_is(FIELD("PairStatus"), "1");
    if (info.paired) {
        const char *app = FIELD("AuroraDesktopAppId");
        if (app && app[0] >= '1' && app[0] <= '9')
            info.desktop_app_id = server_number(FIELD("AuroraDesktopAppId"), INT32_MAX, 0);
        info.rtsp_batch = server_is(FIELD("AuroraRtspBatch"), "1");
    }
    info.probing = server_is(FIELD("AuroraEncoderStatus"), "probing");
    info.power = server_is(FIELD("AuroraPower"), "1");
    info.privacy = server_is(FIELD("AuroraSessionPrivacy"), "1");
    info.display_off = !FIELD("AuroraSessionPrivacyDisplayOff") ||
        server_is(FIELD("AuroraSessionPrivacyDisplayOff"), "1");
    info.displays = server_is(FIELD("AuroraSessionDisplays"), "1");
    info.app_version = server_trim(FIELD("appversion"), SIZE_MAX);
    if (!info.app_version) info.app_version = "7.1.431.-1";
    info.gfe_version = server_trim(FIELD("GfeVersion"), SIZE_MAX);
    if (!info.gfe_version) info.gfe_version = "3.23.0.74";
    info.mac = server_trim(FIELD("mac"), SIZE_MAX);
    if (server_is(info.mac, "00:00:00:00:00:00")) info.mac = NULL;
    info.width = server_number(FIELD("AuroraDisplayWidth"), INT32_MAX, 0);
    info.height = server_number(FIELD("AuroraDisplayHeight"), INT32_MAX, 0);
    if (!info.width) info.width = 1920;
    if (!info.height) info.height = 1080;
    info.codecs = server_number(FIELD("ServerCodecModeSupport"), INT32_MAX, 1);
    const char *state = server_trim(FIELD("state"), SIZE_MAX);
    const size_t suffix = sizeof("_SERVER_BUSY") - 1;
    if (state && strlen(state) >= suffix && server_is(state + strlen(state) - suffix, "_SERVER_BUSY"))
        info.current_game = server_number(FIELD("currentgame"), INT32_MAX, 0);
    info.http_port = http;
    info.https_port = https ? https : server_number(FIELD("HttpsPort"), 65535, 0);
    if (!info.https_port && http > 5) info.https_port = http - 5;
#undef FIELD
    *out = info;
    return true;
}
