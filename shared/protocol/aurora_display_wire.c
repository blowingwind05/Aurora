// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_display_wire.h"
#include <stdio.h>
#include <string.h>

static const char *const operations[] = {"list", "create", "select", "remove", "configure", "cadence"};
static const char *const fields[] = {"id", "width", "height", "fps", "request", "chroma"};
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

bool aurora_video_dimensions_valid(uint32_t width, uint32_t height) {
    return width >= 320 && width <= 7680 && height >= 200 && height <= 4320 && !(width % 2 || height % 2);
}

static bool valid_mode(uint32_t width, uint32_t height, uint32_t fps) {
    return aurora_video_dimensions_valid(width, height) && fps >= 30 && fps <= 240;
}

bool aurora_video_format_valid(int width, int height, int fps) {
    return valid_mode(width, height, fps);
}

static bool valid_command(const aurora_display_command_t *c) {
    if (c->chroma && (c->operation != AURORA_DISPLAY_CONFIGURE ||
                      (c->chroma != 420 && c->chroma != 444))) return false;
    const bool mode = c->width || c->height || c->fps;
    if (mode && !valid_mode(c->width, c->height, c->fps)) return false;
    if (c->operation == AURORA_DISPLAY_CREATE) return !c->id;
    if (c->request) return false;
    switch (c->operation) {
    case AURORA_DISPLAY_LIST: return !c->id && !mode;
    case AURORA_DISPLAY_SELECT:
    case AURORA_DISPLAY_REMOVE: return c->id && !mode;
    case AURORA_DISPLAY_CONFIGURE:
    case AURORA_DISPLAY_CADENCE: return c->id && mode;
    default: return false;
    }
}

static bool operation_from_name(const char *name, aurora_display_operation_t *operation) {
    for (size_t i = 0; i < COUNT(operations); ++i) {
        if (!strcmp(name, operations[i])) {
            *operation = (aurora_display_operation_t)i;
            return true;
        }
    }
    return false;
}

static bool positive_decimal(const char *text, uint32_t *out) {
    uint32_t value = 0;
    for (; *text; ++text) {
        const unsigned digit = (unsigned)(*text - '0');
        if (digit > 9 || value > (UINT32_MAX - digit) / 10) return false;
        value = value * 10 + digit;
    }
    *out = value;
    return value != 0;
}

bool aurora_display_query_parse(const char *query, size_t length, aurora_display_command_t *out) {
    if (!query || !out || !length || length > AURORA_DISPLAY_QUERY_LIMIT || memchr(query, 0, length))
        return false;
    char buffer[AURORA_DISPLAY_QUERY_LIMIT + 1];
    memcpy(buffer, query, length);
    buffer[length] = 0;

    aurora_display_command_t c = {AURORA_DISPLAY_LIST, 0, 0, 0, 0, 0, 0};
    uint32_t *values[] = {&c.id, &c.width, &c.height, &c.fps, &c.request, &c.chroma};
    bool has_operation = false;
    char *next = buffer;
    while (next) {
        char *name = next;
        next = strchr(name, '&');
        if (next) *next++ = 0;
        char *value = strchr(name, '=');
        if (!value) return false;
        *value++ = 0;
        if (!strcmp(name, "operation")) {
            if (has_operation || !operation_from_name(value, &c.operation)) return false;
            has_operation = true;
        } else {
            size_t i = 0;
            while (i < COUNT(fields) && strcmp(name, fields[i])) ++i;
            if (i == COUNT(fields) || *values[i] || !positive_decimal(value, values[i])) return false;
        }
    }
    if (!has_operation || !valid_command(&c)) return false;
    *out = c;
    return true;
}

bool aurora_display_query_format(const aurora_display_command_t *c, char *query, size_t capacity) {
    if (!c || !query || !capacity || !valid_command(c)) return false;
    int n = snprintf(query, capacity, "operation=%s", operations[c->operation]);
    if (n < 0 || (size_t)n >= capacity) return false;
    size_t used = (size_t)n;
    const uint32_t values[] = {c->id, c->width, c->height, c->fps, c->request, c->chroma};
    for (size_t i = 0; i < COUNT(fields); ++i) {
        if (!values[i]) continue;
        n = snprintf(query + used, capacity - used, "&%s=%u", fields[i], (unsigned)values[i]);
        if (n < 0 || (size_t)n >= capacity - used) return false;
        used += (size_t)n;
    }
    return true;
}

bool aurora_display_query_build(const char *action, uint32_t id, int width, int height,
                                int fps, aurora_display_query_t *out) {
    return aurora_display_query_build_chroma(action, id, width, height, fps, 0, out);
}

bool aurora_display_query_build_chroma(const char *action, uint32_t id, int width, int height,
                                       int fps, uint32_t chroma, aurora_display_query_t *out) {
    aurora_display_command_t c = {AURORA_DISPLAY_LIST, 0, 0, 0, 0, 0, chroma};
    if (!action || !out || !operation_from_name(action, &c.operation)) return false;
    if (c.operation == AURORA_DISPLAY_CREATE) c.request = id;
    else c.id = id;
    if (c.operation == AURORA_DISPLAY_CONFIGURE || c.operation == AURORA_DISPLAY_CADENCE) {
        c.width = width;
        c.height = height;
        c.fps = fps;
    }
    out->path = c.request ? "aurora-session-displays-v2" : "aurora-session-displays";
    out->legacy_query = c.request ? "operation=create" : "";
    return aurora_display_query_format(&c, out->query, sizeof(out->query));
}
