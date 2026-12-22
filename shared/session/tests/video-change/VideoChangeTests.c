// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_video.h"
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void) {
    CHECK(aurora_playback_exit(AURORA_PLAY_DRAIN, false, false, true, false) == AURORA_PLAY_START_NEW);
    CHECK(aurora_playback_exit(AURORA_PLAY_DRAIN, false, false, false, false) == AURORA_PLAY_DRAIN_FAILED);
    CHECK(aurora_playback_exit(AURORA_PLAY_DRAIN, true, true, false, false) == AURORA_PLAY_START_NEW);
    CHECK(aurora_playback_exit(AURORA_PLAY_DRAIN, true, false, true, false) == AURORA_PLAY_END);
    CHECK(aurora_playback_exit(AURORA_PLAY_NORMAL, true, true, false, false) == AURORA_PLAY_HANDOFF);
    CHECK(aurora_playback_exit(AURORA_PLAY_DISCARD, false, false, false, true) == AURORA_PLAY_DRAIN_FAILED);
    CHECK(aurora_playback_exit(AURORA_PLAY_DISCARD, false, false, false, false) == AURORA_PLAY_START_OLD);
    CHECK(aurora_playback_failure(AURORA_PLAY_APPLY, true, true, true) == AURORA_PLAY_WAIT);
    CHECK(aurora_playback_failure(AURORA_PLAY_APPLY, false, true, true) == AURORA_PLAY_STOP_NEW);
    CHECK(aurora_playback_failure(AURORA_PLAY_APPLY, false, false, true) == AURORA_PLAY_START_OLD);
    CHECK(aurora_playback_failure(AURORA_PLAY_RESTORE, false, false, true) == AURORA_PLAY_END);
    CHECK(aurora_playback_failure(AURORA_PLAY_APPLY, false, true, false) == AURORA_PLAY_STOP);
    aurora_video_change_plan_t p = aurora_video_change_plan_build(true, false, true, 500, 500, 0);
    CHECK(p.try_bitrate && !p.try_format && !p.bitrate_after_format);
    p = aurora_video_change_plan_build(true, true, true, 499, 500, 25000);
    CHECK(!p.try_bitrate && !p.try_format && !p.bitrate_after_format);
    p = aurora_video_change_plan_build(true, true, false, 0, 0, 0);
    CHECK(!p.try_bitrate && p.try_format && !p.bitrate_after_format);
    p = aurora_video_change_plan_build(true, true, false, 25000, 20000, 25000);
    CHECK(!p.try_bitrate && p.try_format && p.bitrate_after_format == 25000);
    p = aurora_video_change_plan_build(true, true, false, 25001, 20000, 25000);
    CHECK(!p.try_bitrate && !p.try_format && !p.bitrate_after_format);
    p = aurora_video_change_plan_build(true, true, true, 25001, 20000, 25000);
    CHECK(p.try_bitrate && !p.try_format);
    p = aurora_video_change_plan_build(false, true, true, 15000, 20000, 25000);
    CHECK(!p.try_bitrate && !p.try_format && !p.bitrate_after_format);

    CHECK(aurora_video_format_action(false, true, false, true, false) == AURORA_VIDEO_SWITCH_FORMAT);
    CHECK(aurora_video_format_action(true, true, false, true, false) == AURORA_VIDEO_FORMAT_CURRENT);
    CHECK(aurora_video_format_action(true, false, false, true, false) == AURORA_VIDEO_FORMAT_BLOCKED);
    CHECK(aurora_video_format_action(true, true, true, true, false) == AURORA_VIDEO_FORMAT_BLOCKED);
    CHECK(aurora_video_format_action(true, true, false, false, false) == AURORA_VIDEO_FORMAT_BLOCKED);
    CHECK(aurora_video_format_action(true, true, false, true, true) == AURORA_VIDEO_FORMAT_BLOCKED);

    const char *format_keys[] = {"hdr", "chroma", "format", "video-codec", "video-decoder"};
    for (size_t i = 0; i < sizeof(format_keys) / sizeof(*format_keys); ++i) {
        CHECK(aurora_video_replacement_action(format_keys[i], true, false, true, false, false) == AURORA_VIDEO_KEEP_CURRENT);
        CHECK(aurora_video_replacement_action(format_keys[i], false, false, true, false, false) == AURORA_VIDEO_KEEP_CURRENT);
    }
    CHECK(aurora_video_replacement_action("fps", false, true, false, true, true) == AURORA_VIDEO_KEEP_CURRENT);
    CHECK(aurora_video_replacement_action("resolution", true, false, true, false, false) == AURORA_VIDEO_KEEP_CURRENT);
    CHECK(aurora_video_replacement_action("bitrate", false, false, true, false, false) == AURORA_VIDEO_KEEP_CURRENT);
    CHECK(aurora_video_replacement_action("", false, true, false, true, true) == AURORA_VIDEO_QUITS_APP);
    CHECK(aurora_video_replacement_action("", false, false, false, true, true) == AURORA_VIDEO_DISPLAY_BUSY);
    CHECK(aurora_video_replacement_action("", false, false, true, true, true) == AURORA_VIDEO_INVALID_ARGUMENTS);
    CHECK(aurora_video_replacement_action("", false, false, true, false, true) == AURORA_VIDEO_AUDIO_PENDING);
    CHECK(aurora_video_replacement_action("", true, true, false, true, true) == AURORA_VIDEO_AUDIO_PENDING);
    CHECK(aurora_video_replacement_action("", true, true, false, true, false) == AURORA_VIDEO_HANDOFF);
    CHECK(aurora_video_replacement_action("", false, false, true, false, false) == AURORA_VIDEO_REPLACE);
    CHECK(aurora_video_replacement_action("fps-extra", false, false, true, false, false) == AURORA_VIDEO_REPLACE);

    aurora_video_format_result_t r = aurora_video_format_result(false, false, true, "resolution", 120, 15000);
    CHECK(r.commit == AURORA_VIDEO_REJECT && !r.effective_fps && !r.default_error);
    CHECK(aurora_video_format_result(false, true, true, "", 0, 0).default_error);
    CHECK(aurora_video_format_result(false, false, false, "", 0, 0).default_error);
    r = aurora_video_format_result(true, false, false, "resolution", 120, 15000);
    CHECK(r.commit == AURORA_VIDEO_REQUEST_BITRATE && r.effective_fps == 120);
    CHECK(aurora_video_bitrate_result(false, 15000) == AURORA_VIDEO_COMMIT_FORMAT);
    CHECK(aurora_video_bitrate_result(false, 0) == AURORA_VIDEO_REJECT);
    CHECK(aurora_video_bitrate_result(true, 15000) == AURORA_VIDEO_COMMIT_ALL);
    CHECK(aurora_video_bitrate_result(true, 0) == AURORA_VIDEO_COMMIT_ALL);
    for (int fps = 29; fps <= 241; ++fps) {
        r = aurora_video_format_result(true, false, false, "resolution", fps, 0);
        CHECK(r.commit == AURORA_VIDEO_COMMIT_FORMAT);
        CHECK(r.effective_fps == (fps >= 30 && fps <= 240 ? fps : 0));
        CHECK(!aurora_video_format_result(true, false, false, "fps", fps, 0).effective_fps);
    }
    return 0;
}
