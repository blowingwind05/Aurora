// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum aurora_codec_pref_e {
    AURORA_CODEC_AUTO = 0,
    AURORA_CODEC_H264 = 1,
    AURORA_CODEC_HEVC = 2,
    AURORA_CODEC_AV1  = 3
} aurora_codec_pref_t;

// Single-bit wire formats. Use aurora_video_base_format before calling a base-only decoder.
#define AURORA_VF_H264_MAIN       0x0001
#define AURORA_VF_H264_HIGH8_444  0x0004
#define AURORA_VF_H265_MAIN       0x0100
#define AURORA_VF_H265_MAIN10     0x0200
#define AURORA_VF_H265_REXT8_444  0x0400
#define AURORA_VF_H265_REXT10_444 0x0800
#define AURORA_VF_AV1_MAIN8       0x1000
#define AURORA_VF_AV1_MAIN10      0x2000
#define AURORA_VF_AV1_HIGH8_444   0x4000
#define AURORA_VF_AV1_HIGH10_444  0x8000

#define AURORA_VF_444 (AURORA_VF_H264_HIGH8_444 | AURORA_VF_H265_REXT8_444 | AURORA_VF_H265_REXT10_444 | AURORA_VF_AV1_HIGH8_444 | AURORA_VF_AV1_HIGH10_444)
#define AURORA_VF_HDR (AURORA_VF_H265_MAIN10 | AURORA_VF_H265_REXT10_444 | AURORA_VF_AV1_MAIN10 | AURORA_VF_AV1_HIGH10_444)
#define AURORA_VF_ALL (AURORA_VF_444 | AURORA_VF_HDR | AURORA_VF_H264_MAIN | AURORA_VF_H265_MAIN | AURORA_VF_AV1_MAIN8)

// Input must be the intersection of the authenticated host and local playback paths.
// Prefer both settings, then preserve the last explicit change. Zero means keep playing.
uint32_t aurora_video_pick_format(uint32_t available, uint32_t current, bool hdr, int chroma, bool hdr_last);
uint32_t aurora_video_formats_for_server(uint32_t server);
uint32_t aurora_video_base_format(uint32_t format);
int aurora_video_format_codec(uint32_t format);
bool aurora_video_format_hdr(uint32_t format);
int aurora_video_format_chroma(uint32_t format);

typedef enum aurora_display_operation {
    AURORA_DISPLAY_LIST, AURORA_DISPLAY_CREATE, AURORA_DISPLAY_SELECT,
    AURORA_DISPLAY_REMOVE, AURORA_DISPLAY_CONFIGURE, AURORA_DISPLAY_CADENCE
} aurora_display_operation_t;

// Zero denotes an omitted field. A supplied decimal must be positive.
typedef struct aurora_display_command_s {
    aurora_display_operation_t operation;
    uint32_t id, width, height, fps, request;
    uint32_t chroma; // 420 or 444. Omit when implied by format.
    uint32_t format; // configure only: one AURORA_VF_* value. Zero keeps the negotiated codec/depth.
} aurora_display_command_t;

enum { AURORA_DISPLAY_QUERY_LIMIT = 128 };
typedef struct aurora_display_query {
    const char *path;
    const char *legacy_query;
    char query[AURORA_DISPLAY_QUERY_LIMIT];
} aurora_display_query_t;

bool aurora_video_dimensions_valid(uint32_t width, uint32_t height);
bool aurora_video_format_valid(int width, int height, int fps);

// The host additionally checks explicit create modes against its native policy.
bool aurora_display_query_parse(const char *query, size_t length, aurora_display_command_t *out);
bool aurora_display_query_format(const aurora_display_command_t *command, char *query, size_t capacity);
// For create, id is the retry identifier. Only a pinned 404 permits legacy_query.
bool aurora_display_query_build_format(const char *action, uint32_t id, int width, int height,
                                       int fps, uint32_t chroma, uint32_t format, aurora_display_query_t *out);
bool aurora_display_query_build_chroma(const char *action, uint32_t id, int width, int height,
                                       int fps, uint32_t chroma, aurora_display_query_t *out);
bool aurora_display_query_build(const char *action, uint32_t id, int width, int height,
                                int fps, aurora_display_query_t *out);

#ifdef __cplusplus
}
#endif
