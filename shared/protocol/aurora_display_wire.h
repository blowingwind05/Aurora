// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum aurora_display_operation {
    AURORA_DISPLAY_LIST, AURORA_DISPLAY_CREATE, AURORA_DISPLAY_SELECT,
    AURORA_DISPLAY_REMOVE, AURORA_DISPLAY_CONFIGURE, AURORA_DISPLAY_CADENCE
} aurora_display_operation_t;

// Zero denotes an omitted field. A supplied decimal must be positive.
typedef struct aurora_display_command_s {
    aurora_display_operation_t operation;
    uint32_t id, width, height, fps, request;
    uint32_t chroma; // configure only: 0 preserves the current sampling, otherwise 420 or 444.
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
bool aurora_display_query_build_chroma(const char *action, uint32_t id, int width, int height,
                                       int fps, uint32_t chroma, aurora_display_query_t *out);
bool aurora_display_query_build(const char *action, uint32_t id, int width, int height,
                                int fps, aurora_display_query_t *out);

#ifdef __cplusplus
}
#endif
