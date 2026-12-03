// SPDX-License-Identifier: GPL-3.0-only
#ifndef AURORA_MOBILE_CORE_H
#define AURORA_MOBILE_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * 1. Aurora Network & Protocol Constants (100% aligned with desktop/)
 * ========================================================================== */

#define AURORA_PRESENCE_PORT            48988
#define AURORA_GAMESTREAM_HTTP_PORT     48989
#define AURORA_GAMESTREAM_HTTPS_PORT    48984
#define AURORA_GAMESTREAM_RTSP_PORT     49010
#define AURORA_GAMESTREAM_VIDEO_PORT    48998
#define AURORA_GAMESTREAM_CONTROL_PORT  48999
#define AURORA_GAMESTREAM_AUDIO_PORT    49000
#define AURORA_PAIRING_PORT             43826

#define AURORA_PRESENCE_PACKET_SIZE     192
#define AURORA_PRESENCE_MAGIC_LEN       17
#define AURORA_PRESENCE_NONCE_SIZE      16
#define AURORA_PRESENCE_GUID_SIZE       16
#define AURORA_PRESENCE_NAME_MAX        140

#define AURORA_SHA256_SIZE              32
#define AURORA_BRIDGE_KEY_SIZE          32
#define AURORA_PAIR_OFFER_SIZE          37
#define AURORA_HOST_IDENTITY_FRAME_SIZE 33
#define AURORA_HOST_ROUTES_LIMIT        4
#define AURORA_HOST_ROUTES_FRAME_SIZE   98
#define AURORA_CHALLENGE_SIZE           96
#define AURORA_GRANT_CHALLENGE_SIZE     195
#define AURORA_TRANSCRIPT_SIZE          150
#define AURORA_MAX_CERT_BYTES           4096
#define AURORA_MAX_SIG_BYTES            1024
#define AURORA_GRANT_INSTANCE_SIZE      12

#define AURORA_BITRATE_MIN_KBPS         500
#define AURORA_BITRATE_MAX_KBPS         150000
#define AURORA_BITRATE_MAX_REPLY_BYTES  96

/* ============================================================================
 * 2. Presence Protocol (AURORA/PRESENCE/1 over UDP 48988)
 * ========================================================================== */

typedef enum aurora_platform_e {
    AURORA_PLATFORM_UNKNOWN = 0,
    AURORA_PLATFORM_WINDOWS = 1,
    AURORA_PLATFORM_MACOS   = 2,
    AURORA_PLATFORM_ANDROID = 3,
    AURORA_PLATFORM_IOS     = 4
} aurora_platform_t;

typedef struct aurora_presence_info_s {
    uint8_t           uuid_rfc4122[16]; /* Big-endian canonical RFC 4122 UUID */
    aurora_platform_t platform;
    bool              hosting;
    char              name[AURORA_PRESENCE_NAME_MAX + 1];
} aurora_presence_info_t;

const char* aurora_platform_name(aurora_platform_t platform);

bool aurora_presence_encode_request(
    const uint8_t nonce[AURORA_PRESENCE_NONCE_SIZE],
    uint8_t       out_packet[AURORA_PRESENCE_PACKET_SIZE]);

bool aurora_presence_encode_reply(
    const uint8_t                 request_packet[AURORA_PRESENCE_PACKET_SIZE],
    const aurora_presence_info_t* local_info,
    uint8_t                       out_packet[AURORA_PRESENCE_PACKET_SIZE]);

bool aurora_presence_decode_reply(
    const uint8_t           reply_packet[AURORA_PRESENCE_PACKET_SIZE],
    size_t                  reply_len,
    const uint8_t           request_packet[AURORA_PRESENCE_PACKET_SIZE],
    const uint8_t           local_uuid_rfc4122[16],
    const char*             fallback_address,
    aurora_presence_info_t* out_info);

void aurora_uuid_format(const uint8_t uuid_rfc4122[16], char out_str[37]);
bool aurora_uuid_parse(const char* str, uint8_t out_uuid_rfc4122[16]);

/* ============================================================================
 * 3. Pairing & ClientGrant Wire Protocol (TCP 43826)
 * ========================================================================== */

typedef enum aurora_pair_request_kind_e {
    AURORA_PAIR_REQ_PAIR          = 0, /* AURORA/PAIR/1\n */
    AURORA_PAIR_REQ_HOST_IDENTITY = 1, /* AURORA/CERT/1\n */
    AURORA_PAIR_REQ_HOST_ROUTES   = 2, /* AURORA/CERT/2\n */
    AURORA_PAIR_REQ_CLIENT_GRANT  = 3  /* AURORA/AUTH/1\n */
} aurora_pair_request_kind_t;

typedef enum aurora_grant_reply_e {
    AURORA_GRANT_REPLY_INVALID     = -1,
    AURORA_GRANT_REPLY_REJECTED    = 0,
    AURORA_GRANT_REPLY_ACCEPTED    = 1,
    AURORA_GRANT_REPLY_UNSUPPORTED = 2
} aurora_grant_reply_t;

typedef struct aurora_pair_offer_s {
    bool rejected;
    char marker[33]; /* 32 lowercase hex chars + NUL */
    char pin[5];     /* 4 ASCII digits + NUL */
} aurora_pair_offer_t;

typedef struct aurora_host_routes_s {
    uint8_t cert_sha256[AURORA_SHA256_SIZE];
    uint8_t ipv6_count;
    uint8_t public_ipv6[AURORA_HOST_ROUTES_LIMIT][16];
    bool    supports_client_grant;
    bool    has_grant_instance;
    uint8_t grant_instance[AURORA_GRANT_INSTANCE_SIZE];
} aurora_host_routes_t;

typedef struct aurora_grant_challenge_s {
    uint8_t              challenge[AURORA_CHALLENGE_SIZE];
    aurora_host_routes_t routes;
} aurora_grant_challenge_t;

size_t aurora_pairing_request_frame(
    aurora_pair_request_kind_t kind,
    uint8_t*                   out_buf,
    size_t                     out_cap);

size_t aurora_pairing_dial_proof_message(
    const uint8_t challenge[AURORA_BRIDGE_KEY_SIZE],
    uint8_t*      out_buf,
    size_t        out_cap);

bool aurora_pairing_parse_offer(
    const uint8_t*       frame,
    size_t               frame_len,
    aurora_pair_offer_t* out_offer);

bool aurora_pairing_parse_host_identity(
    const uint8_t* frame,
    size_t         frame_len,
    uint8_t        out_cert_sha256[AURORA_SHA256_SIZE]);

bool aurora_pairing_parse_host_routes(
    const uint8_t*        frame,
    size_t                frame_len,
    aurora_host_routes_t* out_routes);

bool aurora_pairing_parse_grant_challenge(
    const uint8_t*            frame,
    size_t                    frame_len,
    aurora_grant_challenge_t* out_offer);

bool aurora_client_proof_build_transcript(
    const uint8_t challenge[AURORA_CHALLENGE_SIZE],
    const uint8_t client_cert_sha256[AURORA_SHA256_SIZE],
    uint8_t       out_transcript[AURORA_TRANSCRIPT_SIZE]);

size_t aurora_pairing_encode_grant_proof(
    const uint8_t* cert_pem,
    size_t         cert_len,
    const uint8_t* signature,
    size_t         sig_len,
    uint8_t*       out_buf,
    size_t         out_cap);

aurora_grant_reply_t aurora_pairing_parse_grant_reply(
    const uint8_t* frame,
    size_t         frame_len);

/* ============================================================================
 * 4. Live Video Bitrate v2 Protocol (aurora-video-bitrate-v2)
 * ========================================================================== */

typedef enum aurora_bitrate_status_e {
    AURORA_BITRATE_INVALID     = 0,
    AURORA_BITRATE_OK_STATUS   = 1,
    AURORA_BITRATE_OK_APPLIED  = 2,
    AURORA_BITRATE_UNSUPPORTED = 3,
    AURORA_BITRATE_UNAVAILABLE = 4,
    AURORA_BITRATE_BUSY        = 5,
    AURORA_BITRATE_PENDING     = 6,
    AURORA_BITRATE_EXPIRED     = 7,
    AURORA_BITRATE_STALE       = 8,
    AURORA_BITRATE_FAILED      = 9,
    AURORA_BITRATE_REJECTED    = 10
} aurora_bitrate_status_t;

typedef struct aurora_bitrate_confirmation_s {
    aurora_bitrate_status_t status;
    char                    session[33];
    int32_t                 requested_kbps;
    int32_t                 encoder_kbps;
    int32_t                 maximum_kbps;
    uint32_t                revision;
} aurora_bitrate_confirmation_t;

size_t aurora_bitrate_build_query(
    const char* session_hex32, /* NULL or empty for status query */
    int32_t     kbps,
    uint32_t    revision,
    char*       out_query,
    size_t      out_cap);

aurora_bitrate_status_t aurora_bitrate_parse_response(
    bool                           was_set_request,
    const char*                    expected_session_hex32,
    int32_t                        expected_kbps,
    uint32_t                       expected_prev_revision,
    const char*                    raw_line,
    size_t                         raw_len,
    aurora_bitrate_confirmation_t* out_conf);

/* ============================================================================
 * 5. UU-Grade Dual-Mode Touchpad & Viewport Coordinate Engine
 * ========================================================================== */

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

/* ============================================================================
 * 6. Smart Multi-Path Route Scoring & Weak-Network Hysteresis
 * ========================================================================== */

typedef enum aurora_route_kind_e {
    AURORA_ROUTE_NONE       = 0,
    AURORA_ROUTE_LAN        = 1,
    AURORA_ROUTE_TAILNET    = 2,
    AURORA_ROUTE_PUBLIC_V6  = 3
} aurora_route_kind_t;

typedef struct aurora_route_candidate_s {
    aurora_route_kind_t kind;
    bool                reachable;
    bool                cert_verified;
    uint32_t            median_rtt_ms;
    uint32_t            jitter_ms;
    uint8_t             loss_percent; /* 0..100 */
    uint8_t             probe_successes;
} aurora_route_candidate_t;

/* Returns index of best candidate, or -1 if none is usable. */
int aurora_route_select_best(
    const aurora_route_candidate_t* candidates,
    size_t                          count);

bool aurora_route_should_migrate(
    const aurora_route_candidate_t* active_route,
    uint32_t                        degraded_duration_ms,
    const aurora_route_candidate_t* challenger,
    bool                            privacy_allows_replacement);

/* ============================================================================
 * 7. Upstream moonlight-common-c-aurora + Sunshine Pro Streaming Bridge
 * ========================================================================== */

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
bool     aurora_ml_get_rtt_info(uint32_t* out_rtt_ms, uint32_t* out_variance_ms);
uint32_t aurora_ml_get_host_features(void);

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
