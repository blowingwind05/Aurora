// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "aurora_display_wire.h"
#include <stddef.h>
#include <stdint.h>

typedef struct aurora_video_size {
    int32_t width;
    int32_t height;
} aurora_video_size_t;

// Presets describe a target height. Keep the remote display's aspect ratio,
// round both axes to even pixels and respect the negotiated frame limits.

#ifdef __cplusplus
extern "C" {
#endif

aurora_video_size_t aurora_video_size_for_height(int32_t width, int32_t height, int32_t target);

typedef struct aurora_viewport_s {
    float x;
    float y;
    float width;
    float height;
} aurora_viewport_t;

typedef struct aurora_direct_touch_s {
    bool     inside_video;
    uint16_t norm_x; /* [0..65535] */
    uint16_t norm_y; /* [0..65535] */
} aurora_direct_touch_t;

typedef struct aurora_video_pointer {
    bool inside_video;
    float x, y; // Clamped video-local coordinates, including the far edge.
    float u, v; // Same position normalized for touch and pen events.
} aurora_video_pointer_t;

// Stage dimensions and pan are in physical pixels. Fit before applying zoom.
aurora_viewport_t aurora_viewport_compute(
    float stage_w,
    float stage_h,
    int   remote_w,
    int   remote_h,
    float zoom_scale,
    float pan_x,
    float pan_y);

aurora_direct_touch_t aurora_touch_map_direct(
    const aurora_viewport_t* viewport,
    float                    touch_x,
    float                    touch_y);

aurora_video_pointer_t aurora_video_pointer_map(aurora_viewport_t viewport, float x, float y);

#define AURORA_DISPLAY_LIMIT 32

// While outputs are being restored, publish each snapshot immediately and
// keep polling until two inventories match or the platform timer expires.
enum { AURORA_TOPOLOGY_WINDOW_MS = 10000 };
typedef struct aurora_output {
    uint32_t id;
    int width, height;
    bool is_virtual, ready, selectable;
} aurora_output_t;
typedef struct aurora_topology {
    uint32_t previous, active;
    bool display_off, restoring, awaiting_baseline;
    size_t count;
    aurora_output_t outputs[AURORA_DISPLAY_LIMIT];
} aurora_topology_t;
typedef struct aurora_topology_result {
    bool borrowed, stable;
} aurora_topology_result_t;
void aurora_topology_begin(aurora_topology_t *state, uint32_t previous, bool display_off);
aurora_topology_result_t aurora_topology_observe(aurora_topology_t *state, uint32_t active,
    bool settled, bool can_select, const aurora_output_t *outputs, size_t count);

// IDs are unsigned on the wire. Zero is reserved for an absent target.
bool aurora_display_ids_valid(const uint32_t *ids, size_t count);

typedef struct aurora_display_inventory {
    uint32_t selected, pending, generation;
    bool has_pending, invalid_frame, can_select, can_configure, can_set_fps;
} aurora_display_inventory_t;
typedef struct aurora_display_capabilities {
    uint32_t active;
    bool valid, unconfirmed, can_select, can_configure, can_set_fps;
} aurora_display_capabilities_t;
// An incomplete pending switch invalidates its controls, not the inventory.
aurora_display_capabilities_t aurora_display_capabilities(
    aurora_display_inventory_t inventory, const aurora_output_t *outputs, size_t count);

// Only a settled inventory can confirm the result of a create/remove request.
bool aurora_display_change_applied(bool creating, uint32_t target, bool settled,
                                   bool present, bool is_virtual, bool ready);

typedef enum aurora_display_progress {
    AURORA_DISPLAY_WAIT = 0,
    AURORA_DISPLAY_PRESENT = 1,
    AURORA_DISPLAY_APPLIED = 2,
    AURORA_DISPLAY_REJECTED = 3,
    AURORA_DISPLAY_CONFLICT = 4,
    AURORA_DISPLAY_UNSUPPORTED = 5
} aurora_display_progress_t;

enum { AURORA_LIST = 0, AURORA_SELECT = 1, AURORA_CREATE = 2, AURORA_REMOVE = 3, AURORA_CADENCE = 4, AURORA_RESIZE = 5 };
enum { AURORA_DISPLAY_POLL_MS = 350, AURORA_INVENTORY_POLL_MS = 4000 };

bool aurora_cadence_available(bool advertised, uint32_t active, uint32_t target,
                              int active_width, int active_height, int width, int height);
// Consume the prior intent once, after a user-initiated display switch settles.
enum { AURORA_FPS_DISCARD = 0, AURORA_FPS_CONFIRMED = 1, AURORA_FPS_REQUEST = 2 };
int aurora_cadence_followup(int requested, int actual, bool supported);

// One state per operation. The transport sends the initial command once.
// After that, only a confirmed switch away from a virtual display can issue
// a second write. Everything else is a read-only inventory refresh.
typedef struct aurora_display_flow {
    uint32_t operation, target, retiring, generation;
    bool armed;
    int polls;
    int fps;
} aurora_display_flow_t;

typedef struct aurora_display_update {
    uint32_t active, pending, generation, affected;
    bool has_frame, settled, present, is_virtual, ready, can_retire;
    int video_fps;
} aurora_display_update_t;

typedef struct aurora_display_step {
    int delay_ms;
    bool present, remove, failed, busy;
} aurora_display_step_t;

aurora_display_step_t aurora_display_advance(aurora_display_flow_t *flow, aurora_display_update_t update);
// One configure write, then read-only inventory polls. Present requests a
// decoder barrier. Only a settled matching mode can complete the handoff.
aurora_display_step_t aurora_resize_advance(aurora_display_flow_t *flow, aurora_display_update_t update,
    int width, int height, int reported_width, int reported_height, uint32_t failed_id);

typedef struct aurora_format_change {
    int width, height, reported_width, reported_height;
    bool resizing, configure_reply;
    uint32_t failed_id;
    const char *status;
} aurora_format_change_t;

// A handoff waits for an explicit acknowledgment. A local replacement waits
// for the previous player to stop. Neither path ends the logical session.
typedef enum aurora_playback_stage {
    AURORA_PLAY_NORMAL, AURORA_PLAY_DRAIN, AURORA_PLAY_APPLY,
    AURORA_PLAY_DISCARD, AURORA_PLAY_RESTORE
} aurora_playback_stage_t;
typedef enum aurora_playback_action {
    AURORA_PLAY_WAIT, AURORA_PLAY_START_NEW, AURORA_PLAY_START_OLD,
    AURORA_PLAY_STOP_NEW, AURORA_PLAY_STOP, AURORA_PLAY_END, AURORA_PLAY_HANDOFF,
    AURORA_PLAY_DRAIN_FAILED
} aurora_playback_action_t;
aurora_playback_action_t aurora_playback_exit(aurora_playback_stage_t stage,
    bool explicit_handoff, bool acknowledged, bool clean, bool forced);
aurora_playback_action_t aurora_playback_failure(aurora_playback_stage_t stage,
    bool explicit_handoff, bool running, bool can_restore);

// Try a standalone live write first. Only an unavailable write may fall
// through to format negotiation or replacement of the playback process.
typedef struct aurora_video_change_plan {
    bool try_bitrate, try_format;
    int bitrate_after_format;
} aurora_video_change_plan_t;

aurora_video_change_plan_t aurora_video_change_plan_build(
    bool live_controls, bool allow_format, bool same_except_bitrate,
    int requested_kbps, int saved_kbps, int live_limit_kbps);

typedef enum aurora_video_format_action_e {
    AURORA_VIDEO_SWITCH_FORMAT, AURORA_VIDEO_FORMAT_CURRENT, AURORA_VIDEO_FORMAT_BLOCKED
} aurora_video_format_action_t;
typedef enum aurora_video_replacement_action_e {
    AURORA_VIDEO_KEEP_CURRENT, AURORA_VIDEO_QUITS_APP, AURORA_VIDEO_DISPLAY_BUSY,
    AURORA_VIDEO_INVALID_ARGUMENTS, AURORA_VIDEO_AUDIO_PENDING,
    AURORA_VIDEO_HANDOFF, AURORA_VIDEO_REPLACE
} aurora_video_replacement_action_t;

// Called with a negotiated format, before any display write.
aurora_video_format_action_t aurora_video_format_action(bool current, bool controls_available,
    bool changing_bitrate, bool privacy_allows, bool display_blocked);
// Re-evaluate guards after an unavailable format or a failed switch start.
aurora_video_replacement_action_t aurora_video_replacement_action(const char *option, bool handoff,
    bool current_quits, bool replacement_allowed, bool requested_quits, bool audio_pending);

typedef enum aurora_video_commit {
    AURORA_VIDEO_REJECT, AURORA_VIDEO_REQUEST_BITRATE,
    AURORA_VIDEO_COMMIT_FORMAT, AURORA_VIDEO_COMMIT_ALL
} aurora_video_commit_t;
typedef struct aurora_video_format_result {
    aurora_video_commit_t commit;
    int effective_fps; // zero keeps the requested preference
    bool default_error;
} aurora_video_format_result_t;

aurora_video_format_result_t aurora_video_format_result(bool applied, bool fallback,
    bool has_message, const char *option, int reported_fps, int bitrate_after_format);
aurora_video_commit_t aurora_video_bitrate_result(bool applied, int bitrate_after_format);

// A null format selects a monitor. A format also requires a confirmed viewport.
aurora_display_progress_t aurora_display_switch_observe(
    aurora_display_flow_t *flow, aurora_display_update_t update, const aurora_format_change_t *format);

// This is the monitor-selection path, not a video resize or cadence change.
// Generation and frame zero have different meanings; frame zero is valid.
aurora_display_progress_t aurora_display_observe(
    uint32_t target, uint32_t active, uint32_t pending,
    uint32_t generation, uint32_t expected_generation,
    bool has_first_frame, bool presentation_requested, bool settled);

typedef enum aurora_codec_pref_e {
    AURORA_CODEC_AUTO = 0,
    AURORA_CODEC_H264 = 1,
    AURORA_CODEC_HEVC = 2,
    AURORA_CODEC_AV1  = 3
} aurora_codec_pref_t;

/* Sunshine YUV 4:4:4 & 10-bit video format bitmasks aligned with Limelight.h / Sunshine */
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

typedef struct aurora_video_plan {
    int32_t formats, codec;
    bool hdr, yuv444;
} aurora_video_plan_t;

aurora_video_size_t aurora_video_preset(const char *key);
aurora_video_size_t aurora_video_capture(int32_t width, int32_t height, int32_t target);
enum { AURORA_HOST_HEVC = 1, AURORA_HOST_AV1 = 2, AURORA_HOST_HDR = 4, AURORA_HOST_444 = 8 };
int32_t aurora_video_features(uint32_t server);
int32_t aurora_video_matching_hdr(int32_t formats, uint32_t server);
// Mobile profiles may have no usable host dimensions before the first frame.
aurora_video_size_t aurora_video_profile_size(int32_t width, int32_t height, int32_t target);
int32_t aurora_video_offer(int32_t preference, bool hdr, bool av1, bool hevc);
aurora_video_plan_t aurora_video_plan_build(int32_t preference, uint32_t server,
    bool av1, bool hevc, bool hdr, bool yuv444);
int32_t aurora_video_decoder_formats(int32_t preference, bool hdr, bool yuv444,
                                     bool av1, bool hevc);
// Negative chroma omits mobile-specific fields.
bool aurora_video_launch_fields(char *out, size_t capacity, int width, int height,
                                int fps, bool gfe, bool hdr, int chroma);

// Shared by launch and resume. Identity and input encryption stay in the transport.
typedef struct aurora_launch_options {
    int width, height, fps;
    bool gfe, hdr;
    int chroma;
    bool sops, local_audio;
    uint32_t surround_info;
    int controller_mask; // negative when this client does not advertise controllers
    bool persist_controllers, client_cursor, display_switch, live_bitrate;
} aurora_launch_options_t;
enum { AURORA_LAUNCH_FIELDS_SIZE = 512 };

// Feed every direct scalar child of <root> in document order, including repeats.
// Zero-initialize per reply. The returned encrypted URL belongs to the reply.
typedef struct aurora_launch_reply {
    char url[128];
    bool launched, resumed, cursor_seen, client_cursor, invalid;
} aurora_launch_reply_t;
void aurora_launch_child(aurora_launch_reply_t *reply, const char *name, const char *value);
const char *aurora_launch_url(const aurora_launch_reply_t *reply, const char *status, bool resume);
bool aurora_launch_fields(char *out, size_t capacity, const aurora_launch_options_t *options);
bool aurora_mobile_launch_fields(char *out, size_t capacity, int width, int height, int fps,
                                 bool hdr, bool yuv444, bool muted, bool surround51, int controller_mask);

#ifdef __cplusplus
}
#endif
