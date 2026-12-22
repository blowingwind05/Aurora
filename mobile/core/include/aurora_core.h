// SPDX-License-Identifier: GPL-3.0-only
#ifndef AURORA_MOBILE_CORE_H
#define AURORA_MOBILE_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../../../shared/protocol/aurora_bitrate.h"
#include "../../../shared/protocol/aurora_identity.h"
#include "../../../shared/protocol/aurora_presence.h"
#include "../../../shared/protocol/aurora_session.h"
#include "../../../shared/protocol/aurora_video.h"
#include "../../../shared/session/aurora_adaptive.h"
#include "../../../shared/session/aurora_preferences.h"
#include "../../../shared/session/aurora_clipboard.h"
#include "../../../shared/session/aurora_unlock.h"
#include "../../../shared/session/aurora_route.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * 1. Aurora Network & Protocol Constants (100% aligned with desktop/)
 * ========================================================================== */

#define AURORA_GAMESTREAM_HTTP_PORT     48989
#define AURORA_GAMESTREAM_HTTPS_PORT    48984
#define AURORA_GAMESTREAM_RTSP_PORT     49010
#define AURORA_GAMESTREAM_VIDEO_PORT    48998
#define AURORA_GAMESTREAM_CONTROL_PORT  48999
#define AURORA_GAMESTREAM_AUDIO_PORT    49000
#define AURORA_PAIRING_PORT             43826


/* Mobile touchpad state. Network protocols are declared by the shared headers above. */

typedef struct aurora_touchpad_state_s {
    float sensitivity;   /* Default: 1.35f */
    float accel_low;     /* Default: 0.28f */
    float accel_high;    /* Default: 0.52f */
    float knee_dp_per_ms;/* Default: 0.85f */
    float cap_dp_per_ms; /* Default: 3.60f */
    float rem_x;
    float rem_y;
    float scroll_rem_y;
} aurora_touchpad_state_t;

typedef struct aurora_mouse_delta_s {
    int16_t dx;
    int16_t dy;
} aurora_mouse_delta_t;

void aurora_touchpad_init(aurora_touchpad_state_t* state, float sensitivity);
void aurora_touchpad_reset_Gesture(aurora_touchpad_state_t* state);

aurora_mouse_delta_t aurora_touchpad_step(
    aurora_touchpad_state_t* state,
    float                    delta_dp_x,
    float                    delta_dp_y,
    float                    dt_ms,
    int                      remote_width,
    float                    stage_width_dp);

int16_t aurora_touchpad_scroll(
    aurora_touchpad_state_t* state,
    float                    delta_dp_y,
    bool                     natural_scroll);

/* Route selection and recovery live in the shared session core. */

/* ============================================================================
 * 7. Upstream moonlight-common-c-aurora + Sunshine Pro Streaming Bridge
 * ========================================================================== */

/* Touch & Pen constants aligned with Limelight.h */
#define AURORA_TOUCH_HOVER        0x00
#define AURORA_TOUCH_DOWN         0x01
#define AURORA_TOUCH_UP           0x02
#define AURORA_TOUCH_MOVE         0x03
#define AURORA_TOUCH_CANCEL       0x04
#define AURORA_TOUCH_BUTTON_ONLY  0x05
#define AURORA_TOUCH_HOVER_LEAVE  0x06
#define AURORA_TOUCH_CANCEL_ALL   0x07

#define AURORA_PEN_TOOL_PEN       0x01
#define AURORA_PEN_TOOL_ERASER    0x02

#define AURORA_MOTION_ACCEL       0x01
#define AURORA_MOTION_GYRO        0x02

typedef struct aurora_ml_session_config_s {
    const char* address;
    const char* app_version;          /* e.g. "7.1.431.-1" from /serverinfo */
    const char* gfe_version;          /* e.g. "3.23.0.74" from /serverinfo */
    const char* rtsp_session_url;     /* sessionUrl0 from /launch or /resume */
    int32_t     server_codec_support; /* ServerCodecModeSupport from /serverinfo */
    uint16_t    aurora_relay_base_port; /* Local tsnet GameStream relay base, or 0 for direct */

    int32_t     width;
    int32_t     height;
    int32_t     fps;
    int32_t     bitrate_kbps;
    int32_t     packet_size;          /* Default 1392 on LAN/IPv6, 1024 over relay */
    int32_t     client_refresh_x100;  /* e.g. 12000 for 120.00 Hz */
    int32_t     supported_video_formats;
    bool        hdr_enabled;
    bool        yuv444_enabled;
    bool        full_color_range;
    bool        surround_51;
    bool        remote_stream;
    bool        require_all_encryption;

    uint8_t     ri_aes_key[16];
    uint8_t     ri_aes_iv[16];
} aurora_ml_session_config_t;

// video_format is the negotiated full AURORA_VF_* bit, including sampling.
// Use it directly, without reapplying the launch preference.
typedef void (*aurora_ml_video_setup_fn)(void* ctx, int video_format, int width, int height, int fps);
typedef int  (*aurora_ml_video_frame_fn)(void* ctx, const uint8_t* data, int length,
                                         int frame_number, bool is_idr, uint32_t pts_ms,
                                         uint16_t host_latency_tenth_ms, bool hdr_active);
typedef void (*aurora_ml_audio_setup_fn)(void* ctx, int sample_rate, int channels,
                                         int samples_per_frame, const uint8_t opus_head[19]);
typedef void (*aurora_ml_audio_opus_fn)(void* ctx, const uint8_t* opus_packet, int length);
typedef void (*aurora_ml_stage_fn)(void* ctx, int stage, const char* stage_name, int error_code, bool completed);
typedef void (*aurora_ml_terminated_fn)(void* ctx, int error_code);
typedef void (*aurora_ml_conn_status_fn)(void* ctx, int status); /* 0 = okay, 1 = poor */
typedef void (*aurora_ml_rumble_fn)(void* ctx, uint16_t controller_num, uint16_t low_freq, uint16_t high_freq);
typedef void (*aurora_ml_hdr_mode_fn)(void* ctx, bool enabled);
typedef void (*aurora_ml_motion_state_fn)(void* ctx, uint16_t controller_num, uint8_t motion_type, uint16_t rate_hz);

typedef struct aurora_ml_callbacks_s {
    aurora_ml_video_setup_fn  on_video_setup;
    aurora_ml_video_frame_fn  on_video_frame;
    aurora_ml_audio_setup_fn  on_audio_setup;
    aurora_ml_audio_opus_fn   on_audio_opus;
    aurora_ml_stage_fn        on_stage;
    aurora_ml_terminated_fn   on_terminated;
    aurora_ml_conn_status_fn  on_conn_status;
    aurora_ml_rumble_fn       on_rumble;
    aurora_ml_hdr_mode_fn     on_hdr_mode;
    aurora_ml_motion_state_fn on_motion_state;
} aurora_ml_callbacks_t;

const char* aurora_ml_get_launch_query_params(void);

int32_t aurora_ml_build_video_format_mask(
    aurora_codec_pref_t codec_pref,
    bool                enable_hdr10,
    bool                enable_yuv444,
    bool                hw_supports_av1,
    bool                hw_supports_hevc);

size_t aurora_ml_build_opus_head(
    int     channel_count,
    int     sample_rate,
    uint8_t out_header[19]);

int aurora_ml_start_session(
    const aurora_ml_session_config_t* cfg,
    const aurora_ml_callbacks_t*      callbacks,
    void*                             user_context);

void aurora_ml_stop_session(void);
void aurora_ml_interrupt_session(void);
void aurora_ml_request_idr(void);

int aurora_ml_send_mouse_move(int16_t dx, int16_t dy);
int aurora_ml_send_mouse_position(int16_t x, int16_t y, int16_t ref_w, int16_t ref_h);
int aurora_ml_send_mouse_button(bool pressed, int button);
int aurora_ml_send_scroll_highres(int16_t vertical, int16_t horizontal);

int aurora_ml_send_touch(
    uint8_t  event_type,
    uint32_t pointer_id,
    float    norm_x,
    float    norm_y,
    float    pressure,
    float    area_major,
    float    area_minor,
    uint16_t rotation);

int aurora_ml_send_pen(
    uint8_t  event_type,
    uint8_t  tool_type,
    uint8_t  pen_buttons,
    float    norm_x,
    float    norm_y,
    float    pressure,
    float    area_major,
    float    area_minor,
    uint16_t rotation,
    uint8_t  tilt);

int aurora_ml_send_key(int16_t vk_code, bool pressed, uint8_t modifiers, bool non_normalized);
int aurora_ml_send_utf8(const char* utf8, size_t len);

int aurora_ml_send_gamepad(
    int16_t  controller_num,
    int16_t  active_mask,
    int32_t  button_flags,
    uint8_t  left_trigger,
    uint8_t  right_trigger,
    int16_t  left_stick_x,
    int16_t  left_stick_y,
    int16_t  right_stick_x,
    int16_t  right_stick_y);

int aurora_ml_send_gamepad_arrival(
    uint8_t  controller_num,
    uint16_t active_mask,
    uint8_t  controller_type,
    uint32_t supported_buttons,
    uint16_t capabilities);

int aurora_ml_send_gamepad_motion(
    uint8_t controller_num,
    uint8_t motion_type,
    float   x,
    float   y,
    float   z);

int      aurora_ml_send_display_barrier(uint32_t generation, uint32_t presented_frame);
// Full AURORA_VF_* bit, including chroma. Prepare before configure (0 cancels).
// Commit with firstFrame from the host. Both calls return zero on success.
int      aurora_ml_prepare_video_format(uint32_t format);
int      aurora_ml_commit_video_format(uint32_t format, uint32_t first_frame);
// In on_video_frame this is the submitted frame's format, not a presentation ACK.
uint32_t aurora_ml_current_video_format(void);
bool     aurora_ml_get_rtt_info(uint32_t* out_rtt_ms, uint32_t* out_variance_ms);
bool     aurora_ml_get_receive_stats(int *fps_hundredths, int *received_kbps);
// Atomic snapshot of the last complete window, with optional oldest-to-newest
// RTT history. Missing RTT/decode data and holes in the timeline are -1.
#define AURORA_RTT_SAMPLES 31
bool aurora_ml_performance(aurora_network_sample_t *out, int32_t *history);
// Poll once per receive window. -1 requests a fresh status, 0 holds, a
// positive result is temporary and must use the supplied status revision.
int      aurora_ml_adaptive_target(const char *status, size_t size, int ceiling_kbps);
void     aurora_ml_adaptive_reset(void); // Manual settings take precedence.
void     aurora_ml_video_decoded(uint32_t decode_us);
// UTF-8 static label for an embedded Tailscale route. NULL only checks expiry.
const char *aurora_ml_path_label(const char *value, int64_t requested_ms, int64_t now_ms);
uint32_t aurora_ml_get_host_features(void);
bool aurora_ml_supports_native_touch(void);

/* ============================================================================
 * 8. Wake-on-LAN Magic Packet & UU-Grade vkplan Wheel Vector Engine
 * ========================================================================== */

#define AURORA_WOL_PACKET_SIZE 102

#define AURORA_VK_WHEEL_NONE   0x00u
#define AURORA_VK_WHEEL_W      0x01u
#define AURORA_VK_WHEEL_A      0x02u
#define AURORA_VK_WHEEL_S      0x04u
#define AURORA_VK_WHEEL_D      0x08u
#define AURORA_VK_WHEEL_SPRINT 0x10u

bool aurora_wol_parse_mac(const char* mac_str, uint8_t out_mac[6]);
bool aurora_wol_build_magic_packet(const uint8_t mac[6], uint8_t out_packet[AURORA_WOL_PACKET_SIZE]);

uint32_t aurora_vk_wheel_resolve(
    float dx_norm,
    float dy_norm,
    float deadzone,
    float sprint_threshold);

#ifdef __cplusplus
}
#endif

#endif /* AURORA_MOBILE_CORE_H */
