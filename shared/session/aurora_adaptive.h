// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Use the selected preset, not the dimensions of the local decoder surface.
// Zero means native host size, matching the desktop "host" preset.
int aurora_default_bitrate(int preset_height, int fps);

// One receive window. Loss counts missing video frames after packet recovery.
typedef struct aurora_network_sample {
    int fpsHundredths;
    int receivedKbps;
    int lossHundredths;
    int decodeUs;
    int rttMs;
    bool poor;
} aurora_network_sample_t;

// Encoded frames delivered to the decoder, independent of the requested profile.
typedef struct aurora_receive_rates {
    int fpsHundredths, receivedKbps;
} aurora_receive_rates_t;
aurora_receive_rates_t aurora_receive_rates(uint32_t frames, uint64_t bytes, uint64_t elapsed_ms);
uint32_t aurora_missing_frames(uint32_t previous, uint32_t current);
int aurora_frame_loss(uint64_t missing, uint64_t total);
int aurora_average_decode_us(uint64_t elapsed_us, uint32_t decoded);

// Zero-initialize for each stream. Callers serialize reads and updates.
typedef struct aurora_receive_window {
    uint64_t start_ms, bytes;
    uint32_t frames;
    aurora_receive_rates_t latest;
} aurora_receive_window_t;
void aurora_receive_frame(aurora_receive_window_t *window, uint64_t now_ms, uint32_t bytes);
bool aurora_receive_read(const aurora_receive_window_t *window, uint64_t now_ms,
                         aurora_receive_rates_t *out);

typedef struct aurora_connection_report {
    int width, height, codec;
    aurora_network_sample_t network;
} aurora_connection_report_t;
enum { AURORA_CONNECTION_REPORT_LIMIT = 160 };
bool aurora_connection_parse(const char *line, size_t size, aurora_connection_report_t *out);
size_t aurora_connection_write(char *out, size_t capacity, const aurora_connection_report_t *report);

typedef struct aurora_adaptive aurora_adaptive_t;
aurora_adaptive_t *aurora_adaptive_create(void);
void aurora_adaptive_destroy(aurora_adaptive_t *state);
void aurora_adaptive_reset(aurora_adaptive_t *state);

// Times are monotonic milliseconds. Return zero to keep the current rate.
int aurora_adaptive_suggest(aurora_adaptive_t *state, int64_t now, aurora_network_sample_t sample,
                            int current_kbps, int encoder_kbps, int ceiling_kbps);

#ifdef __cplusplus
}
#endif
