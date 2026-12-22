// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Physical host OS, not the OS running the controller.
bool aurora_native_touch_available(const char *platform, bool supported);

// Video changes are also playback changes. All but STARTUP can be set in-session.
typedef enum aurora_preference_scope {
    AURORA_PREF_STARTUP,
    AURORA_PREF_SESSION,
    AURORA_PREF_PLAYBACK,
    AURORA_PREF_VIDEO
} aurora_preference_scope_t;

typedef struct aurora_preference_spec {
    const char *key;
    aurora_preference_scope_t scope;
    bool launch_option;
    const char *default_value; // NULL if unset or computed (bitrate).
    const char *const *choices; // NULL for canonical unsigned decimal strings.
    size_t choice_count;
    int minimum, maximum; // Inclusive, only for numeric options.
} aurora_preference_spec_t;

// Immutable, process-lifetime storage. Unknown keys and out-of-range indices return NULL.
const aurora_preference_spec_t *aurora_preference_at(size_t index);
const aurora_preference_spec_t *aurora_preference_find(const char *key);
bool aurora_preference_valid(const char *key, const char *value);
bool aurora_preference_playback(const char *key);
// The control channel dispatches complete records without a trailing newline.
#define AURORA_RECONFIGURE_PREFIX "aurora-stream-reconfigure/1\t"
enum { AURORA_SETTING_LINE_MAX = 128 };
typedef struct aurora_preference_record {
    const char *key; // borrowed from the immutable preference table
    char value[AURORA_SETTING_LINE_MAX + 1];
} aurora_preference_record_t;
bool aurora_reconfigure_parse(const char *line, size_t size, aurora_preference_record_t *record);
size_t aurora_reconfigure_write(char *out, size_t capacity, const char *key, const char *value);
// Missing or invalid presets independently fall back to their defaults.
int aurora_preference_default_kbps(const char *resolution, const char *fps);

#ifdef __cplusplus
}
#endif
