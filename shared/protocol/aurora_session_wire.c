// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_session.h"
#include "aurora_bitrate.h"
#include <stdio.h>
#include <math.h>
#include <string.h>

const char *aurora_privacy_action(int mode) {
    switch (mode) {
    case AURORA_PRIVACY_OFF: return "off";
    case AURORA_PRIVACY_ON: return "on";
    case AURORA_PRIVACY_DISPLAY_OFF: return "display-off";
    case AURORA_PRIVACY_STATUS: return "status";
    default: return NULL;
    }
}

const char *aurora_privacy_appearance_action(bool reset) {
    return reset ? "reset" : "save";
}

static bool wire_exact(const char *bytes, size_t length, const char *token) {
    return bytes && length == strlen(token) && !memcmp(bytes, token, length);
}

static const char *const privacy_presets[AURORA_PRIVACY_PRESET_COUNT] = {
    "aurora-gradient", "aurora-black", "aurora-gradient-icon", "aurora-black-icon",
    "aurora-gradient-caps", "aurora-black-caps", "aurora-paper", "aurora-blue"
};

const char *aurora_privacy_preset_name(int preset) {
    return preset >= 1 && preset <= AURORA_PRIVACY_PRESET_COUNT ? privacy_presets[preset - 1] : NULL;
}

int aurora_privacy_preset_number(const char *name) {
    if (name) for (int i = 0; i < AURORA_PRIVACY_PRESET_COUNT; ++i)
        if (!strcmp(name, privacy_presets[i])) return i + 1;
    return 0;
}

static const char preset_query[] = "action=preset&id=";
static const char cached_query[] = "action=cached&sha256=";

int aurora_privacy_preset_id(const char *query, size_t length) {
    if (!query || length != sizeof(preset_query) || memcmp(query, preset_query, length - 1)) return 0;
    const int id = query[length - 1] - '0';
    return aurora_privacy_preset_name(id) ? id : 0;
}

static bool valid_image_digest(const char *digest) {
    for (size_t i = 0; i < 64; ++i) {
        const char c = digest[i];
        if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'f')) return false;
    }
    return true;
}

bool aurora_privacy_cache_query(const char *query, size_t length) {
    const size_t prefix = sizeof(cached_query) - 1;
    return query && length == prefix + 64 && !memcmp(query, cached_query, prefix) &&
           valid_image_digest(query + prefix);
}

int aurora_privacy_style_query(int preset, const char *digest, char *out, size_t capacity) {
    if (!out || !capacity) return 0;
    int n;
    if (aurora_privacy_preset_name(preset) && !digest)
        n = snprintf(out, capacity, "%s%d", preset_query, preset);
    else if (!preset && digest && strlen(digest) == 64 && valid_image_digest(digest))
        n = snprintf(out, capacity, "%s%s", cached_query, digest);
    else return 0;
    return n > 0 && (size_t)n < capacity ? n : 0;
}

static int crop_origin(double offset, int extent, int frame) {
    double origin = (extent - frame) * 0.5 - offset * frame;
    if (origin <= 0) return 0;
    if (origin >= extent - frame) return extent - frame;
    return (int)(origin + 0.5);
}

bool aurora_privacy_crop(int width, int height, double scale, double x, double y, int rect[4]) {
    if (!rect || width < 1 || height < 1 || !(scale >= 1 && scale <= 3) ||
        !isfinite(x) || !isfinite(y)) return false;
    double unit = (width / 16.0 < height / 9.0 ? width / 16.0 : height / 9.0) / scale;
    rect[2] = unit * 16 < 1 ? 1 : (int)(unit * 16 + 0.5);
    rect[3] = unit * 9 < 1 ? 1 : (int)(unit * 9 + 0.5);
    rect[0] = crop_origin(x, width, rect[2]);
    rect[1] = crop_origin(y, height, rect[3]);
    return true;
}

int aurora_privacy_request(const char *query, size_t length) {
    if (!query || length <= 7 || memcmp(query, "action=", 7)) return AURORA_PRIVACY_INVALID;
    for (int mode = AURORA_PRIVACY_OFF; mode <= AURORA_PRIVACY_STATUS; ++mode)
        if (wire_exact(query + 7, length - 7, aurora_privacy_action(mode))) return mode;
    if (wire_exact(query + 7, length - 7, aurora_privacy_appearance_action(false))) return AURORA_PRIVACY_WRITE_IMAGE;
    if (wire_exact(query + 7, length - 7, aurora_privacy_appearance_action(true))) return AURORA_PRIVACY_RESET_IMAGE;
    return AURORA_PRIVACY_INVALID;
}

const aurora_safety_option_t aurora_safety_switches[3] = {
    {AURORA_SAFETY_LOCK, "lock-on-end", "lockOnEnd", "lockAvailable", "lock-on", "lock-off"},
    {AURORA_SAFETY_MUTE, "mute", "muted", "muteAvailable", "mute-on", "mute-off"},
    {AURORA_SAFETY_RESTORE, "restore-audio", "restoreAudio", "keepMutedAvailable", "restore-on", "restore-off"}
};

static int parse_safety_action(const char *action, size_t length, int *target) {
    if (wire_exact(action, length, "status")) return AURORA_SAFETY_STATUS;
    if (wire_exact(action, length, "sas")) return AURORA_SAFETY_SAS;
    if (wire_exact(action, length, "finish")) return AURORA_SAFETY_FINISH;
    if (wire_exact(action, length, "gain-status")) return AURORA_SAFETY_GAIN_STATUS;
    for (size_t i = 0; i < sizeof(aurora_safety_switches) / sizeof(*aurora_safety_switches); ++i) {
        const aurora_safety_option_t *s = &aurora_safety_switches[i];
        if (wire_exact(action, length, s->enable)) { *target = 1; return s->id; }
        if (wire_exact(action, length, s->disable)) { *target = 0; return s->id; }
    }
    int32_t gain;
    if (action && length > 5 && !memcmp(action, "gain-", 5) &&
        aurora_parse_canonical_int(action + 5, length - 5, 0, 100, &gain)) {
        *target = gain;
        return AURORA_SAFETY_GAIN;
    }
    return AURORA_SAFETY_INVALID;
}

bool aurora_safety_action_valid(const char *action, size_t length) {
    int target;
    return parse_safety_action(action, length, &target) != AURORA_SAFETY_INVALID;
}

bool aurora_safety_request(const char *query, size_t length, aurora_safety_request_t *out) {
    static const char prefix[] = "session=";
    static const char separator[] = "&action=";
    const size_t start = sizeof(prefix) - 1;
    const size_t offset = start + 32 + sizeof(separator) - 1;
    if (!out || !query || length <= offset || memcmp(query, prefix, start) ||
        !aurora_valid_session_hex32(query + start, 32) ||
        memcmp(query + start + 32, separator, sizeof(separator) - 1)) return false;
    aurora_safety_request_t request = {.session = query + start};
    request.option = parse_safety_action(query + offset, length - offset, &request.target);
    if (request.option == AURORA_SAFETY_INVALID) return false;
    *out = request;
    return true;
}

size_t aurora_safety_encode(char *out, size_t capacity, const aurora_safety_state_t *s) {
    if (!out || !capacity || !s) return 0;
    const int n = snprintf(out, capacity, "%s %d %d %d %d %d %d", s->starting ? "starting" : "ok",
        s->muted, s->restore_audio, s->lock_on_end, s->mute_available, s->keep_muted_available, s->lock_available);
    return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}
