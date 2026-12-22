// SPDX-License-Identifier: GPL-3.0-only
#include "include/aurora_ios_av1.h"

typedef struct {
    const uint8_t *data;
    size_t pos, end;
    bool failed;
} bits_t;

static uint32_t read_bits(bits_t *b, unsigned n) {
    if (n > 32 || n > b->end - b->pos) {
        b->failed = true;
        return 0;
    }
    uint32_t v = 0;
    while (n--) {
        const size_t bit = b->pos++;
        v = (v << 1) | ((b->data[bit / 8] >> (7 - bit % 8)) & 1);
    }
    return v;
}

static void skip(bits_t *b, unsigned n) {
    if (n > b->end - b->pos) b->failed = true;
    else b->pos += n;
}

// AV1 5.5. Only the Main and High profiles map to Aurora's 8/10-bit VFs.
static bool sequence_header(const uint8_t *p, size_t size, aurora_ios_av1_t *s, bool *reduced) {
    if (!size || size > 4096) return false;
    bits_t r = {p, 0, size * 8, false};
    const unsigned profile = read_bits(&r, 3);
    const bool still = read_bits(&r, 1);
    *reduced = read_bits(&r, 1);
    if (profile > 1 || (*reduced && !still)) return false;
    unsigned level = 0, tier = 0;
    if (*reduced) {
        level = read_bits(&r, 5);
    } else {
        unsigned delay_bits = 0;
        if (read_bits(&r, 1)) {
            skip(&r, 64);
            if (read_bits(&r, 1)) {
                unsigned zeros = 0;
                while (!read_bits(&r, 1)) if (++zeros >= 32) return false;
                skip(&r, zeros);
            }
            if (read_bits(&r, 1)) {
                delay_bits = 1 + read_bits(&r, 5);
                skip(&r, 42);
            }
        }
        const bool initial_delay = read_bits(&r, 1);
        const unsigned points = 1 + read_bits(&r, 5);
        for (unsigned i = 0; i < points; ++i) {
            skip(&r, 12);
            const unsigned l = read_bits(&r, 5);
            const unsigned t = l > 7 ? read_bits(&r, 1) : 0;
            if (i == 0) { level = l; tier = t; }
            if (delay_bits && read_bits(&r, 1)) skip(&r, 2 * delay_bits + 1);
            if (initial_delay && read_bits(&r, 1)) skip(&r, 4);
        }
    }
    const unsigned wb = 1 + read_bits(&r, 4);
    const unsigned hb = 1 + read_bits(&r, 4);
    s->width = 1 + (int32_t)read_bits(&r, wb);
    s->height = 1 + (int32_t)read_bits(&r, hb);
    if (s->width > 7680 || s->height > 4320) return false;
    if (!*reduced && read_bits(&r, 1)) skip(&r, 7);
    skip(&r, 3);
    if (!*reduced) {
        skip(&r, 4);
        const bool order_hint = read_bits(&r, 1);
        if (order_hint) skip(&r, 2);
        const bool screen_tools = read_bits(&r, 1) || read_bits(&r, 1);
        if (screen_tools && !read_bits(&r, 1)) skip(&r, 1);
        if (order_hint) skip(&r, 3);
    }
    skip(&r, 3);
    const unsigned ten = read_bits(&r, 1);
    if (profile == 0 && read_bits(&r, 1)) return false; // monochrome
    bool rgb = false;
    if (read_bits(&r, 1)) {
        const unsigned primaries = read_bits(&r, 8);
        const unsigned transfer = read_bits(&r, 8);
        const unsigned matrix = read_bits(&r, 8);
        rgb = primaries == 1 && transfer == 13 && matrix == 0;
    }
    if (rgb && profile != 1) return false;
    if (!rgb) skip(&r, 1);
    const unsigned position = profile == 0 ? read_bits(&r, 2) : 0;
    skip(&r, 2); // separate_uv_delta_q, film_grain_params_present
    if (r.failed || position == 3 || !read_bits(&r, 1)) return false;
    if (r.end - r.pos > 7 || read_bits(&r, (unsigned)(r.end - r.pos))) return false;
    const unsigned flags = (tier << 7) | (ten << 6) | (profile == 0 ? 12u : 0u) | position;
    s->config_prefix = 0x81000000u | ((profile << 5 | level) << 16) | (flags << 8);
    return true;
}

bool aurora_ios_av1_parse(const uint8_t *bytes, size_t count, aurora_ios_av1_t *out) {
    if (!bytes || !out || !count || count > 32 * 1024 * 1024) return false;
    aurora_ios_av1_t s = {0};
    bool reduced = false, picture = false, split = false, tile = false;
    unsigned units = 0;
    for (size_t pos = 0; pos < count;) {
        const size_t start = pos;
        const unsigned header = bytes[pos++];
        const unsigned type = (header >> 3) & 15;
        if (++units > 4096 || (header & 0x83) != 2) return false;
        if (header & 4) {
            if (pos == count || (bytes[pos++] & 7)) return false;
        }
        uint64_t length = 0;
        for (unsigned shift = 0;; shift += 7) {
            if (pos == count || shift >= 56) return false;
            const unsigned v = bytes[pos++];
            length |= (uint64_t)(v & 127) << shift;
            if (!(v & 128)) break;
        }
        if (length > count - pos) return false;
        const uint8_t *payload = bytes + pos;
        pos += (size_t)length;
        switch (type) {
        case 1:
            if (picture || s.sequence_size || !sequence_header(payload, (size_t)length, &s, &reduced))
                return false;
            s.sequence_offset = start;
            s.sequence_size = pos - start;
            break;
        case 2: // A leading temporal delimiter is not part of the sample.
            if (start || length) return false;
            s.sample_offset = pos;
            break;
        case 3: // frame header followed by tile groups
        case 6: // combined frame
            if (picture || !length) return false;
            picture = true;
            split = type == 3 && !(payload[0] & 0x80);
            s.key = reduced || (payload[0] & 0xf0) == 0x10;
            break;
        case 4:
            if (!split || !length) return false;
            tile = true;
            break;
        case 5: // metadata, including HDR
        case 15: // padding
            break;
        default: return false;
        }
    }
    if (!picture || (split && !tile) || (s.sequence_size && !s.key)) return false;
    *out = s;
    return true;
}
