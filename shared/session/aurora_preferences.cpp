// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_preferences.h"
#include "aurora_adaptive.h"
#include "../protocol/aurora_bitrate.h"
#include "../protocol/aurora_video.h"

#include <charconv>
#include <cstdio>
#include <string_view>
#include <cstdlib>
#include <cstring>
#include <iterator>

bool aurora_native_touch_available(const char *platform, bool supported)
{
    if (!supported || !platform) return false;
    std::string_view name(platform);
    constexpr std::string_view windows = "windows";
    if (name.size() != windows.size()) return false;
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if ((c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c) != windows[i]) return false;
    }
    return true;
}

namespace {
constexpr const char *enabled[] = {"on", "off"};
constexpr const char *disabled[] = {"off", "on"};
constexpr const char *absolute[] = {"on"};
constexpr const char *alwaysOff[] = {"off"};
constexpr const char *resolutions[] = {"host", "1280x720", "1920x1080", "2560x1440", "3840x2160"};
constexpr const char *chroma[] = {"420", "444"};
constexpr const char *rates[] = {"60", "30", "120", "144"};
constexpr const char *display[] = {"windowed", "fullscreen", "borderless"};
constexpr const char *audio[] = {"stereo", "5.1-surround", "7.1-surround"};
// Forward system shortcuts in focused windowed and full-screen sessions.
constexpr const char *keys[] = {"always", "fullscreen", "never"};
// Keep the internal flags to override stale preferences in standalone players.
constexpr const char *automatic[] = {"auto"};
constexpr const char *privacy[] = {"off", "screensaver", "display-off"};

template<size_t N>
constexpr aurora_preference_spec_t option(const char *key, const char *const (&values)[N],
                                         aurora_preference_scope_t scope = AURORA_PREF_STARTUP)
{
    return {key, scope, true, values[0], values, N, 0, 0};
}

// Remote state is absent until explicitly set. Never assume the first choice.
template<size_t N>
constexpr aurora_preference_spec_t remote(const char *key, const char *const (&values)[N])
{
    return {key, AURORA_PREF_SESSION, false, nullptr, values, N, 0, 0};
}

constexpr aurora_preference_spec_t specs[] = {
    option("resolution", resolutions, AURORA_PREF_VIDEO),
    option("fps", rates, AURORA_PREF_VIDEO),
    {"chroma", AURORA_PREF_VIDEO, false, chroma[0], chroma, std::size(chroma), 0, 0},
    {"bitrate", AURORA_PREF_VIDEO, true, nullptr, nullptr, 0,
     AURORA_BITRATE_MIN_KBPS, AURORA_BITRATE_MAX_KBPS},
    option("display-mode", display, AURORA_PREF_SESSION),
    option("vsync", enabled),
    option("frame-pacing", disabled),
    option("audio-config", audio, AURORA_PREF_PLAYBACK),
    option("audio-on-host", disabled, AURORA_PREF_PLAYBACK),
    // Override any saved player preference when launching AuroraStream.
    option("mute-on-focus-loss", alwaysOff, AURORA_PREF_SESSION),
    option("keep-awake", enabled),
    // Ignore relative-mode overrides even in legacy device profiles.
    option("absolute-mouse", absolute, AURORA_PREF_PLAYBACK),
    {"clipboard-sync", AURORA_PREF_SESSION, false, enabled[0], enabled, std::size(enabled), 0, 0},
    option("capture-system-keys", keys),
    option("touchscreen-trackpad", disabled),
    option("mouse-buttons-swap", disabled, AURORA_PREF_SESSION),
    option("reverse-scroll-direction", disabled, AURORA_PREF_SESSION),
    option("swap-gamepad-buttons", disabled),
    option("background-gamepad", disabled),
    option("video-decoder", automatic),
    option("video-codec", automatic, AURORA_PREF_VIDEO),
    option("hdr", disabled, AURORA_PREF_VIDEO),
    option("performance-overlay", disabled, AURORA_PREF_SESSION),
    option("game-optimization", enabled),
    option("quit-after", disabled),
    remote("mute", disabled),
    remote("restore-audio", disabled),
    remote("privacy-mode", privacy),
    {"capture-audio-gain", AURORA_PREF_SESSION, false, nullptr, nullptr, 0, 0, 100},
};
} // namespace

const aurora_preference_spec_t *aurora_preference_at(size_t index)
{
    return index < std::size(specs) ? &specs[index] : nullptr;
}

const aurora_preference_spec_t *aurora_preference_find(const char *key)
{
    if (key)
        for (const auto &spec : specs)
            if (std::strcmp(key, spec.key) == 0)
                return &spec;
    return nullptr;
}

bool aurora_preference_valid(const char *key, const char *value)
{
    const auto *spec = aurora_preference_find(key);
    if (!spec || !value || !*value)
        return false;
    if (spec->choices) {
        for (size_t i = 0; i < spec->choice_count; ++i)
            if (std::strcmp(value, spec->choices[i]) == 0)
                return true;
        return false;
    }
    if (value[0] == '0' && value[1])
        return false;
    unsigned number = 0;
    const auto end = value + std::strlen(value);
    const auto result = std::from_chars(value, end, number);
    return result.ec == std::errc{} && result.ptr == end &&
           number >= unsigned(spec->minimum) && number <= unsigned(spec->maximum);
}

bool aurora_preference_playback(const char *key)
{
    const auto *spec = aurora_preference_find(key);
    return spec && (spec->scope == AURORA_PREF_VIDEO || spec->scope == AURORA_PREF_PLAYBACK);
}

bool aurora_reconfigure_parse(const char *line, size_t size, aurora_preference_record_t *record)
{
    constexpr std::string_view prefix = AURORA_RECONFIGURE_PREFIX;
    if (!line || !record || size > AURORA_SETTING_LINE_MAX || size <= prefix.size() ||
        std::memchr(line, 0, size)) return false;
    std::string_view fields(line, size);
    if (fields.substr(0, prefix.size()) != prefix) return false;
    fields.remove_prefix(prefix.size());
    const auto separator = fields.find('\t');
    if (separator == std::string_view::npos) return false;
    const auto key = fields.substr(0, separator);
    const auto value = fields.substr(separator + 1);
    for (const auto &spec : specs) {
        if (key != spec.key || !aurora_preference_playback(spec.key)) continue;
        aurora_preference_record_t parsed{};
        parsed.key = spec.key;
        std::memcpy(parsed.value, value.data(), value.size());
        if (!aurora_preference_valid(parsed.key, parsed.value)) return false;
        *record = parsed;
        return true;
    }
    return false;
}

size_t aurora_reconfigure_write(char *out, size_t capacity, const char *key, const char *value)
{
    if (!out || !capacity || !aurora_preference_playback(key) || !aurora_preference_valid(key, value))
        return 0;
    const int n = std::snprintf(out, capacity, AURORA_RECONFIGURE_PREFIX "%s\t%s\n", key, value);
    return n > 0 && n <= AURORA_SETTING_LINE_MAX && size_t(n) < capacity ? size_t(n) : 0;
}

int aurora_preference_default_kbps(const char *resolution, const char *fps)
{
    if (!aurora_preference_valid("resolution", resolution))
        resolution = resolutions[0];
    if (!aurora_preference_valid("fps", fps))
        fps = rates[0];
    return aurora_default_bitrate(aurora_video_preset(resolution).height, std::atoi(fps));
}
