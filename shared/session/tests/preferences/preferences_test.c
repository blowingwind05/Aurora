// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_preferences.h"
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    CHECK(aurora_preference_valid("capture-system-keys", "never"));
    CHECK(aurora_preference_valid("capture-system-keys", "fullscreen"));
    char line[AURORA_SETTING_LINE_MAX + 1];
    aurora_preference_record_t record;
    size_t n = aurora_reconfigure_write(line, sizeof(line), "fps", "120");
    CHECK(n && !strcmp(line, "aurora-stream-reconfigure/1\tfps\t120\n"));
    CHECK(aurora_reconfigure_parse(line, n - 1, &record));
    CHECK(!strcmp(record.key, "fps") && !strcmp(record.value, "120"));
    CHECK(!aurora_reconfigure_parse(line, n, &record));
    line[n - 2] = 0;
    CHECK(!aurora_reconfigure_parse(line, n - 1, &record));
    CHECK(!aurora_reconfigure_write(line, sizeof(line), "fps", "030"));
    CHECK(!aurora_reconfigure_write(line, sizeof(line), "display-mode", "fullscreen"));
    CHECK(!aurora_reconfigure_write(line, 5, "fps", "60"));
    static const struct { const char *key, *expected; } defaults[] = {
        {"resolution", "host"}, {"fps", "60"}, {"chroma", "420"}, {"bitrate", NULL},
        {"display-mode", "windowed"}, {"vsync", "on"}, {"frame-pacing", "off"},
        {"audio-config", "stereo"}, {"audio-on-host", "off"}, {"mute-on-focus-loss", "off"},
        {"keep-awake", "on"}, {"absolute-mouse", "on"}, {"clipboard-sync", "on"},
        {"capture-system-keys", "always"}, {"touchscreen-trackpad", "off"},
        {"mouse-buttons-swap", "off"}, {"reverse-scroll-direction", "off"},
        {"swap-gamepad-buttons", "off"}, {"background-gamepad", "off"},
        {"video-decoder", "auto"}, {"video-codec", "auto"}, {"hdr", "off"},
        {"performance-overlay", "off"}, {"game-optimization", "on"}, {"quit-after", "off"},
        {"mute", NULL}, {"restore-audio", NULL}, {"capture-audio-gain", NULL}, {"privacy-mode", NULL}
    };
    const size_t count = sizeof(defaults) / sizeof(defaults[0]);
    for (size_t i = 0; i < count; ++i) {
        const aurora_preference_spec_t *spec = aurora_preference_find(defaults[i].key);
        CHECK(spec && aurora_preference_at(i));
        CHECK(aurora_preference_find(aurora_preference_at(i)->key) == aurora_preference_at(i));
        if (defaults[i].expected) {
            CHECK(spec->default_value && !strcmp(spec->default_value, defaults[i].expected));
            CHECK(aurora_preference_valid(spec->key, spec->default_value));
        } else {
            CHECK(!spec->default_value);
        }
        for (size_t j = 0; j < spec->choice_count; ++j)
            CHECK(aurora_preference_valid(spec->key, spec->choices[j]));
        CHECK(!aurora_preference_valid(spec->key, ""));
        CHECK(!aurora_preference_valid(spec->key, NULL));
        CHECK(!aurora_preference_valid(spec->key, "--invalid"));
    }
    CHECK(!aurora_preference_at(count) && !aurora_preference_find(NULL));
    CHECK(!aurora_preference_find("auto-unlock") && !aurora_preference_find("lock-on-end"));
    CHECK(!aurora_preference_valid("unknown", "off"));
    CHECK(!aurora_preference_valid("fps", "060"));
    CHECK(!aurora_preference_valid("absolute-mouse", "off"));
    CHECK(!aurora_preference_valid("mute-on-focus-loss", "on"));
    CHECK(aurora_preference_valid("mute-on-focus-loss", "off"));
    CHECK(!aurora_preference_valid("video-codec", "hevc"));
    CHECK(!aurora_preference_valid("video-codec", "H.264"));
    CHECK(!aurora_preference_valid("video-codec", "AV1"));
    CHECK(!aurora_preference_valid("video-decoder", "software"));
    CHECK(aurora_preference_valid("video-codec", "auto"));
    CHECK(aurora_preference_valid("video-decoder", "auto"));
    CHECK(aurora_preference_valid("privacy-mode", "screensaver"));
    CHECK(!aurora_preference_find("privacy-mode")->launch_option);
    CHECK(!aurora_preference_find("clipboard-sync")->launch_option);
    CHECK(aurora_preference_find("vsync")->scope == AURORA_PREF_STARTUP);
    CHECK(aurora_preference_find("hdr")->scope == AURORA_PREF_VIDEO);
    CHECK(aurora_preference_find("audio-config")->scope == AURORA_PREF_PLAYBACK);
    CHECK(aurora_preference_find("mute")->scope == AURORA_PREF_SESSION);

    const aurora_preference_spec_t *rate = aurora_preference_find("bitrate");
    const aurora_preference_spec_t *gain = aurora_preference_find("capture-audio-gain");
    CHECK(rate->minimum == 500 && rate->maximum == 150000 && rate->launch_option);
    CHECK(gain->minimum == 0 && gain->maximum == 100 && !gain->launch_option);
    CHECK(aurora_preference_valid(rate->key, "500") && aurora_preference_valid(rate->key, "150000"));
    CHECK(!aurora_preference_valid(rate->key, "499") && !aurora_preference_valid(rate->key, "150001"));
    CHECK(aurora_preference_valid(gain->key, "0") && aurora_preference_valid(gain->key, "100"));
    CHECK(!aurora_preference_valid(gain->key, "101"));
    const char *invalid[] = {"-0", "00", " 1", "2 ", "1.0", "1e1", "+50", "075", "5\n", "4294967297"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
        CHECK(!aurora_preference_valid(gain->key, invalid[i]));
    CHECK(aurora_preference_default_kbps(NULL, NULL) == 10000);
    CHECK(aurora_preference_default_kbps("invalid", "30") == 5000);
    CHECK(aurora_preference_default_kbps("1920x1080", "030") == 20000);
    CHECK(aurora_preference_default_kbps("3840x2160", "30") == 40000);
    return 0;
}
