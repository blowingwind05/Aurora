// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Offsets borrow one complete low-overhead Moonlight decode unit.
// The configuration record is the big-endian prefix followed by the sequence OBU.
typedef struct {
    size_t sample_offset, sequence_offset, sequence_size;
    uint32_t config_prefix;
    int32_t width, height;
    bool key;
} aurora_ios_av1_t;

bool aurora_ios_av1_parse(const uint8_t *bytes, size_t count, aurora_ios_av1_t *out);
#ifdef __cplusplus
}
#endif
