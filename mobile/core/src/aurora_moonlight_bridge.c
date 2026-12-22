// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_core.h"
#include "Limelight.h"

_Static_assert(ML_ERROR_TRANSPORT_LOST == AURORA_TRANSPORT_LOST, "Unexpected Moonlight transport error");

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
static SRWLOCK receive_lock = SRWLOCK_INIT;
static void lock_stats(void) { AcquireSRWLockExclusive(&receive_lock); }
static void unlock_stats(void) { ReleaseSRWLockExclusive(&receive_lock); }
#else
#include <pthread.h>
static pthread_mutex_t receive_lock = PTHREAD_MUTEX_INITIALIZER;
static void lock_stats(void) { pthread_mutex_lock(&receive_lock); }
static void unlock_stats(void) { pthread_mutex_unlock(&receive_lock); }
#endif

static aurora_receive_window_t receive_window;
static bool collecting;
static uint32_t submitted_format;
static bool have_rtt;
static uint32_t latest_rtt, latest_variance;
static struct {
    aurora_adaptive_t *policy;
    aurora_path_history_t path;
    uint32_t previous_frame, decoded;
    uint64_t missing, decode_us;
    bool poor;
    struct { uint64_t time_ms; int32_t rtt; } history[AURORA_RTT_SAMPLES];
    size_t next_point;
    aurora_network_sample_t sample;
    uint64_t observed_ms, next_query_ms, resume_ms;
    int expected_kbps;
} network;

static void reset_stats(bool enabled) {
    lock_stats();
    collecting = enabled;
    if (!enabled) submitted_format = 0;
    have_rtt = false;
    aurora_adaptive_destroy(network.policy);
    memset(&network, 0, sizeof(network));
    if (enabled) network.policy = aurora_adaptive_create();
    memset(&receive_window, 0, sizeof(receive_window));
    unlock_stats();
}

const char *aurora_ml_path_label(const char *value, int64_t requested_ms, int64_t now_ms) {
    lock_stats();
    if (collecting && value)
        aurora_path_observe(&network.path, value, strlen(value), requested_ms, now_ms);
    aurora_path_expire(&network.path, now_ms);
    const aurora_path_kind_t current = network.path.current;
    unlock_stats();
    switch (current) {
        case AURORA_PATH_DIRECT: return "P2P";
        case AURORA_PATH_DERP: return "DERP";
        case AURORA_PATH_PEER_RELAY: return u8"\u5bf9\u7aef\u4e2d\u7ee7";
        default: return "Tailscale";
    }
}

void aurora_ml_video_decoded(uint32_t decode_us) {
    lock_stats();
    if (collecting) {
        network.decoded++;
        network.decode_us += decode_us;
    }
    unlock_stats();
}

void aurora_ml_adaptive_reset(void) {
    lock_stats();
    aurora_adaptive_reset(network.policy);
    network.resume_ms = LiGetMillis() + 5000;
    network.expected_kbps = 0;
    network.next_query_ms = 0;
    unlock_stats();
}

static int adaptive_target(const char *status, size_t size, int ceiling, uint64_t now) {
    aurora_receive_rates_t rates;
    if (!network.policy || now < network.resume_ms || !have_rtt ||
        ceiling < AURORA_BITRATE_MIN_KBPS || ceiling > AURORA_BITRATE_MAX_KBPS ||
        !aurora_receive_read(&receive_window, now, &rates) ||
        network.observed_ms == receive_window.start_ms) return 0;

    aurora_bitrate_confirmation_t live;
    if (!status || aurora_wire_bitrate_reply(false, NULL, 0, 0, status, size, &live)
                       != AURORA_BITRATE_OK_STATUS) {
        if (now < network.next_query_ms) return 0;
        network.next_query_ms = now + 10000;
        return -1;
    }
    network.next_query_ms = 0;
    network.observed_ms = receive_window.start_ms;
    // A new status after a write must reflect the temporary target. If it
    // didn't stick, let the encoder settle before considering another change.
    if (network.expected_kbps && network.expected_kbps != live.requested_kbps) {
        aurora_adaptive_reset(network.policy);
        network.expected_kbps = 0;
        network.resume_ms = now + 10000;
        return 0;
    }
    if (ceiling > live.maximum_kbps) ceiling = live.maximum_kbps;
    network.expected_kbps = aurora_adaptive_suggest(network.policy, network.observed_ms, network.sample,
                                                    live.requested_kbps, live.encoder_kbps, ceiling);
    return network.expected_kbps;
}

int aurora_ml_adaptive_target(const char *status, size_t size, int ceiling_kbps) {
    lock_stats();
    int target = adaptive_target(status, size, ceiling_kbps, LiGetMillis());
    unlock_stats();
    return target;
}

bool aurora_ml_performance(aurora_network_sample_t *out, int32_t *history) {
    if (!out) return false;
    lock_stats();
    const uint64_t now = LiGetMillis();
    aurora_receive_rates_t rates;
    const bool valid = collecting && aurora_receive_read(&receive_window, now, &rates);
    if (valid) {
        *out = network.sample;
        out->poor = network.poor;
        if (!have_rtt) out->rttMs = -1;
    }
    if (history) {
        for (int i = 0; i < AURORA_RTT_SAMPLES; ++i) history[i] = -1;
        // Samples are at least one second apart. Time buckets preserve gaps
        // across a stalled stream instead of stretching old data to the right.
        for (int i = 0; i < AURORA_RTT_SAMPLES; ++i) {
            const uint64_t at = network.history[i].time_ms;
            const uint64_t age = (now - at) / 1000;
            if (at && age < AURORA_RTT_SAMPLES)
                history[AURORA_RTT_SAMPLES - 1 - age] = network.history[i].rtt;
        }
    }
    unlock_stats();
    return valid;
}

bool aurora_ml_get_receive_stats(int *fps_hundredths, int *received_kbps) {
    if (!fps_hundredths || !received_kbps) return false;
    aurora_receive_rates_t rates;
    lock_stats();
    bool valid = collecting && aurora_receive_read(&receive_window, LiGetMillis(), &rates);
    unlock_stats();
    if (!valid) return false;
    *fps_hundredths = rates.fpsHundredths;
    *received_kbps = rates.receivedKbps;
    return true;
}

static aurora_ml_callbacks_t g_callbacks;
static void*                 g_user_ctx   = NULL;
static uint8_t*              g_frame_buf  = NULL;
static size_t                g_frame_cap  = 0;
static bool                  g_session_on = false;

const char* aurora_ml_get_launch_query_params(void) {
    return LiGetLaunchUrlQueryParameters();
}

int32_t aurora_ml_build_video_format_mask(
    aurora_codec_pref_t codec_pref,
    bool                enable_hdr10,
    bool                enable_yuv444,
    bool                hw_supports_av1,
    bool                hw_supports_hevc) {
    return aurora_video_decoder_formats(codec_pref, enable_hdr10, enable_yuv444,
                                        hw_supports_av1, hw_supports_hevc);
}

size_t aurora_ml_build_opus_head(
    int     channel_count,
    int     sample_rate,
    uint8_t out_header[19]) {
    if (!out_header || channel_count <= 0 || channel_count > 8 || sample_rate <= 0) {
        return 0;
    }
    memcpy(out_header, "OpusHead", 8);
    out_header[8]  = 1; /* Version 1 */
    out_header[9]  = (uint8_t)channel_count;
    out_header[10] = 0; /* Pre-skip LE16 = 0 for low-latency GameStream */
    out_header[11] = 0;
    out_header[12] = (uint8_t)(sample_rate & 0xFF);
    out_header[13] = (uint8_t)((sample_rate >> 8) & 0xFF);
    out_header[14] = (uint8_t)((sample_rate >> 16) & 0xFF);
    out_header[15] = (uint8_t)((sample_rate >> 24) & 0xFF);
    out_header[16] = 0; /* Output gain LE16 = 0 */
    out_header[17] = 0;
    out_header[18] = (channel_count <= 2) ? 0 : 1; /* Channel mapping family */
    return 19;
}

/* --- moonlight-common-c Video Callbacks --- */
static int cb_video_setup(int videoFormat, int width, int height, int redrawRate, void* context, int drFlags) {
    (void)context;
    (void)drFlags;
    if (g_frame_cap < 1024 * 1024) {
        uint8_t* next = (uint8_t*)realloc(g_frame_buf, 1024 * 1024);
        if (!next) return -1;
        g_frame_buf = next;
        g_frame_cap = 1024 * 1024;
    }
    lock_stats();
    submitted_format = (uint32_t)videoFormat;
    unlock_stats();
    if (g_callbacks.on_video_setup) {
        g_callbacks.on_video_setup(g_user_ctx, videoFormat, width, height, redrawRate);
    }
    return 0;
}

static void cb_video_start(void) { reset_stats(true); }
static void cb_video_stop(void) { reset_stats(false); }

static void cb_video_cleanup(void) {
    reset_stats(false);
    free(g_frame_buf);
    g_frame_buf = NULL;
    g_frame_cap = 0;
}

static int cb_video_submit(PDECODE_UNIT du) {
    if (!du || du->fullLength <= 0) {
        return DR_OK;
    }
    const uint64_t now = LiGetMillis();
    bool read_rtt = false;
    lock_stats();
    if (collecting) {
        const uint32_t frames = receive_window.frames;
        if (frames) network.missing += aurora_missing_frames(network.previous_frame, du->frameNumber);
        network.previous_frame = du->frameNumber;
        const uint64_t start = receive_window.start_ms;
        aurora_receive_frame(&receive_window, now, (uint32_t)du->fullLength);
        if (receive_window.start_ms != start) {
            have_rtt = false;
            read_rtt = receive_window.latest.fpsHundredths != 0;
            network.sample = (aurora_network_sample_t){
                receive_window.latest.fpsHundredths, receive_window.latest.receivedKbps,
                aurora_frame_loss(network.missing, frames + network.missing),
                aurora_average_decode_us(network.decode_us, network.decoded), 0, network.poor
            };
            network.missing = network.decode_us = network.decoded = 0;
        }
    }
    unlock_stats();
    // Only the live video callback queries ENet. Never nest the two locks.
    uint32_t rtt, variance;
    if (read_rtt && LiGetEstimatedRttInfo(&rtt, &variance)) {
        lock_stats();
        if (collecting && receive_window.start_ms == now) {
            have_rtt = true;
            latest_rtt = rtt;
            latest_variance = variance;
            network.sample.rttMs = (int)rtt;
            network.history[network.next_point].time_ms = now;
            network.history[network.next_point].rtt = (int32_t)rtt;
            network.next_point = (network.next_point + 1) % AURORA_RTT_SAMPLES;
        }
        unlock_stats();
    }
    if ((size_t)du->fullLength > g_frame_cap) {
        size_t new_cap = (size_t)du->fullLength + (256 * 1024);
        uint8_t* next = (uint8_t*)realloc(g_frame_buf, new_cap);
        if (!next) {
            return DR_NEED_IDR;
        }
        g_frame_buf = next;
        g_frame_cap = new_cap;
    }

    size_t offset = 0;
    for (PLENTRY entry = du->bufferList; entry != NULL; entry = entry->next) {
        if (entry->data && entry->length > 0 && offset + (size_t)entry->length <= g_frame_cap) {
            memcpy(g_frame_buf + offset, entry->data, (size_t)entry->length);
            offset += (size_t)entry->length;
        }
    }

    if (g_callbacks.on_video_frame) {
        lock_stats();
        submitted_format = du->videoFormat;
        unlock_stats();
        int rc = g_callbacks.on_video_frame(
            g_user_ctx,
            g_frame_buf,
            (int)offset,
            du->frameNumber,
            du->frameType == FRAME_TYPE_IDR,
            du->presentationTimeMs,
            du->frameHostProcessingLatency,
            du->hdrActive);
        return rc == 0 ? DR_OK : DR_NEED_IDR;
    }
    return DR_OK;
}

/* --- moonlight-common-c Audio Callbacks --- */
static int cb_audio_init(int audioConfiguration, const POPUS_MULTISTREAM_CONFIGURATION opusConfig, void* context, int arFlags) {
    (void)audioConfiguration;
    (void)context;
    (void)arFlags;
    if (opusConfig && g_callbacks.on_audio_setup) {
        uint8_t head[19] = {0};
        aurora_ml_build_opus_head(opusConfig->channelCount, opusConfig->sampleRate, head);
        g_callbacks.on_audio_setup(
            g_user_ctx,
            opusConfig->sampleRate,
            opusConfig->channelCount,
            opusConfig->samplesPerFrame,
            head);
    }
    return 0;
}

static void cb_audio_start(void) {}
static void cb_audio_stop(void) {}
static void cb_audio_cleanup(void) {}

static void cb_audio_decode_play(char* sampleData, int sampleLength) {
    if (sampleData && sampleLength > 0 && g_callbacks.on_audio_opus) {
        g_callbacks.on_audio_opus(g_user_ctx, (const uint8_t*)sampleData, sampleLength);
    }
}

/* --- moonlight-common-c Connection Listener Callbacks --- */
static void cb_stage_starting(int stage) {
    if (g_callbacks.on_stage) {
        g_callbacks.on_stage(g_user_ctx, stage, LiGetStageName(stage), 0, false);
    }
}

static void cb_stage_complete(int stage) {
    if (g_callbacks.on_stage) {
        g_callbacks.on_stage(g_user_ctx, stage, LiGetStageName(stage), 0, true);
    }
}

static void cb_stage_failed(int stage, int errorCode) {
    if (g_callbacks.on_stage) {
        g_callbacks.on_stage(g_user_ctx, stage, LiGetStageName(stage), errorCode, false);
    }
}

static void cb_conn_started(void) {
    g_session_on = true;
}

static void cb_conn_terminated(int errorCode) {
    reset_stats(false);
    g_session_on = false;
    if (g_callbacks.on_terminated) {
        g_callbacks.on_terminated(g_user_ctx, errorCode);
    }
}

static void cb_conn_status(int connectionStatus) {
    lock_stats();
    network.poor = connectionStatus == CONN_STATUS_POOR;
    unlock_stats();
    if (g_callbacks.on_conn_status) {
        g_callbacks.on_conn_status(g_user_ctx, connectionStatus);
    }
}

static void cb_rumble(unsigned short controllerNumber, unsigned short lowFreqMotor, unsigned short highFreqMotor) {
    if (g_callbacks.on_rumble) {
        g_callbacks.on_rumble(g_user_ctx, controllerNumber, lowFreqMotor, highFreqMotor);
    }
}

static void cb_hdr_mode(bool hdrEnabled) {
    if (g_callbacks.on_hdr_mode) {
        g_callbacks.on_hdr_mode(g_user_ctx, hdrEnabled);
    }
}

static void cb_motion_state(uint16_t controllerNumber, uint8_t motionType, uint16_t reportRateHz) {
    if (g_callbacks.on_motion_state) {
        g_callbacks.on_motion_state(g_user_ctx, controllerNumber, motionType, reportRateHz);
    }
}

int aurora_ml_start_session(
    const aurora_ml_session_config_t* cfg,
    const aurora_ml_callbacks_t*      callbacks,
    void*                             user_context) {
    if (!cfg || !cfg->address || cfg->width <= 0 || cfg->height <= 0 || cfg->fps <= 0) {
        return -1;
    }
    // An explicit 444 plan names exactly one base profile. Do not promote
    // the legacy AVC default, a fallback mask or a mismatched bit depth.
    if (cfg->yuv444_enabled && (!cfg->supported_video_formats ||
            aurora_video_base_format(cfg->supported_video_formats) != (uint32_t)cfg->supported_video_formats ||
            aurora_video_format_hdr(cfg->supported_video_formats) != cfg->hdr_enabled)) {
        return -1;
    }
    if (g_session_on) {
        aurora_ml_stop_session();
    }

    if (callbacks) {
        g_callbacks = *callbacks;
    } else {
        memset(&g_callbacks, 0, sizeof(g_callbacks));
    }
    g_user_ctx = user_context;

    SERVER_INFORMATION server_info;
    LiInitializeServerInformation(&server_info);
    server_info.address               = cfg->address;
    server_info.serverInfoAppVersion  = (cfg->app_version && cfg->app_version[0]) ? cfg->app_version : "7.1.431.-1";
    server_info.serverInfoGfeVersion  = (cfg->gfe_version && cfg->gfe_version[0]) ? cfg->gfe_version : "3.23.0.74";
    server_info.rtspSessionUrl        = cfg->rtsp_session_url;
    server_info.serverCodecModeSupport = cfg->server_codec_support != 0 ? cfg->server_codec_support : SCM_H264;
    server_info.auroraRelayBasePort   = cfg->aurora_relay_base_port;

    STREAM_CONFIGURATION stream_cfg;
    LiInitializeStreamConfiguration(&stream_cfg);
    stream_cfg.width                 = cfg->width;
    stream_cfg.height                = cfg->height;
    stream_cfg.fps                   = cfg->fps;
    stream_cfg.bitrate               = cfg->bitrate_kbps > 0 ? cfg->bitrate_kbps : 20000;
    stream_cfg.packetSize            = cfg->packet_size > 0 ? cfg->packet_size : (cfg->remote_stream ? 1024 : 1392);
    stream_cfg.streamingRemotely     = cfg->remote_stream ? STREAM_CFG_REMOTE : STREAM_CFG_AUTO;
    stream_cfg.audioConfiguration    = cfg->surround_51 ? AUDIO_CONFIGURATION_51_SURROUND : AUDIO_CONFIGURATION_STEREO;
    stream_cfg.supportedVideoFormats = cfg->supported_video_formats != 0 ? cfg->supported_video_formats : VIDEO_FORMAT_H264;
    stream_cfg.auroraYuv444 = cfg->yuv444_enabled;
    stream_cfg.clientRefreshRateX100 = cfg->client_refresh_x100 > 0 ? cfg->client_refresh_x100 : (cfg->fps * 100);
    stream_cfg.colorSpace            = cfg->hdr_enabled ? COLORSPACE_REC_2020 : COLORSPACE_REC_709;
    stream_cfg.colorRange            = cfg->full_color_range ? COLOR_RANGE_FULL : COLOR_RANGE_LIMITED;
    stream_cfg.encryptionFlags       = ENCFLG_ALL;
    stream_cfg.requireEncryption     = cfg->require_all_encryption;
    memcpy(stream_cfg.remoteInputAesKey, cfg->ri_aes_key, 16);
    memcpy(stream_cfg.remoteInputAesIv,  cfg->ri_aes_iv,  16);

    DECODER_RENDERER_CALLBACKS video_cbs;
    LiInitializeVideoCallbacks(&video_cbs);
    video_cbs.setup            = cb_video_setup;
    video_cbs.start            = cb_video_start;
    video_cbs.stop             = cb_video_stop;
    video_cbs.cleanup          = cb_video_cleanup;
    video_cbs.submitDecodeUnit = cb_video_submit;
    video_cbs.capabilities     = CAPABILITY_DIRECT_SUBMIT |
                                 CAPABILITY_REFERENCE_FRAME_INVALIDATION_AVC |
                                 CAPABILITY_REFERENCE_FRAME_INVALIDATION_HEVC |
                                 CAPABILITY_REFERENCE_FRAME_INVALIDATION_AV1;

    AUDIO_RENDERER_CALLBACKS audio_cbs;
    LiInitializeAudioCallbacks(&audio_cbs);
    audio_cbs.init                = cb_audio_init;
    audio_cbs.start               = cb_audio_start;
    audio_cbs.stop                = cb_audio_stop;
    audio_cbs.cleanup             = cb_audio_cleanup;
    audio_cbs.decodeAndPlaySample = cb_audio_decode_play;
    audio_cbs.capabilities        = CAPABILITY_DIRECT_SUBMIT | CAPABILITY_SUPPORTS_ARBITRARY_AUDIO_DURATION;

    CONNECTION_LISTENER_CALLBACKS conn_cbs;
    LiInitializeConnectionCallbacks(&conn_cbs);
    conn_cbs.stageStarting          = cb_stage_starting;
    conn_cbs.stageComplete          = cb_stage_complete;
    conn_cbs.stageFailed            = cb_stage_failed;
    conn_cbs.connectionStarted      = cb_conn_started;
    conn_cbs.connectionTerminated   = cb_conn_terminated;
    conn_cbs.connectionStatusUpdate = cb_conn_status;
    conn_cbs.rumble                 = cb_rumble;
    conn_cbs.setHdrMode             = cb_hdr_mode;
    conn_cbs.setMotionEventState    = cb_motion_state;

    int rc = LiStartConnection(&server_info, &stream_cfg, &conn_cbs, &video_cbs, &audio_cbs, NULL, 0, NULL, 0);
    if (rc == 0) {
        g_session_on = true;
    }
    return rc;
}

void aurora_ml_stop_session(void) {
    LiStopConnection();
    g_session_on = false;
}

void aurora_ml_interrupt_session(void) {
    LiInterruptConnection();
}

void aurora_ml_request_idr(void) {
    LiRequestIdrFrame();
}

int aurora_ml_send_mouse_move(int16_t dx, int16_t dy) {
    return LiSendMouseMoveEvent(dx, dy);
}

int aurora_ml_send_mouse_position(int16_t x, int16_t y, int16_t ref_w, int16_t ref_h) {
    return LiSendMousePositionEvent(x, y, ref_w, ref_h);
}

int aurora_ml_send_mouse_button(bool pressed, int button) {
    return LiSendMouseButtonEvent(pressed ? BUTTON_ACTION_PRESS : BUTTON_ACTION_RELEASE, button);
}

int aurora_ml_send_scroll_highres(int16_t vertical, int16_t horizontal) {
    int rc = 0;
    if (vertical != 0) {
        rc = LiSendHighResScrollEvent(vertical);
    }
    if (horizontal != 0) {
        int hrc = LiSendHighResHScrollEvent(horizontal);
        if (rc == 0) rc = hrc;
    }
    return rc;
}

int aurora_ml_send_touch(
    uint8_t  event_type,
    uint32_t pointer_id,
    float    norm_x,
    float    norm_y,
    float    pressure,
    float    area_major,
    float    area_minor,
    uint16_t rotation) {
    float cx = norm_x < 0.0f ? 0.0f : (norm_x > 1.0f ? 1.0f : norm_x);
    float cy = norm_y < 0.0f ? 0.0f : (norm_y > 1.0f ? 1.0f : norm_y);
    // Direct mouse input is a separate mode. Never silently inject a click
    // when a stale native contact arrives while switching connections.
    return LiSendTouchEvent(event_type, pointer_id, cx, cy, pressure, area_major, area_minor, rotation);
}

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
    uint8_t  tilt) {
    float cx = norm_x < 0.0f ? 0.0f : (norm_x > 1.0f ? 1.0f : norm_x);
    float cy = norm_y < 0.0f ? 0.0f : (norm_y > 1.0f ? 1.0f : norm_y);
    return LiSendPenEvent(event_type, tool_type, pen_buttons, cx, cy, pressure, area_major, area_minor, rotation, tilt);
}

int aurora_ml_send_key(int16_t vk_code, bool pressed, uint8_t modifiers, bool non_normalized) {
    return LiSendKeyboardEvent2(
        vk_code,
        pressed ? KEY_ACTION_DOWN : KEY_ACTION_UP,
        (char)modifiers,
        non_normalized ? SS_KBE_FLAG_NON_NORMALIZED : 0);
}

int aurora_ml_send_utf8(const char* utf8, size_t len) {
    if (!utf8 || len == 0) return -1;
    return LiSendUtf8TextEvent(utf8, (unsigned int)len);
}

int aurora_ml_send_gamepad(
    int16_t controller_num,
    int16_t active_mask,
    int32_t button_flags,
    uint8_t left_trigger,
    uint8_t right_trigger,
    int16_t left_stick_x,
    int16_t left_stick_y,
    int16_t right_stick_x,
    int16_t right_stick_y) {
    return LiSendMultiControllerEvent(
        controller_num, active_mask, button_flags,
        left_trigger, right_trigger,
        left_stick_x, left_stick_y, right_stick_x, right_stick_y);
}

int aurora_ml_send_gamepad_arrival(
    uint8_t  controller_num,
    uint16_t active_mask,
    uint8_t  controller_type,
    uint32_t supported_buttons,
    uint16_t capabilities) {
    return LiSendControllerArrivalEvent(
        controller_num, active_mask, controller_type, supported_buttons, capabilities);
}

int aurora_ml_send_gamepad_motion(
    uint8_t controller_num,
    uint8_t motion_type,
    float   x,
    float   y,
    float   z) {
    return LiSendControllerMotionEvent(controller_num, motion_type, x, y, z);
}

int aurora_ml_send_display_barrier(uint32_t generation, uint32_t presented_frame) {
    return LiSendAuroraDisplayBarrier(generation, presented_frame);
}

int aurora_ml_prepare_video_format(uint32_t format) {
    return LiPrepareAuroraVideoFormat(format);
}

int aurora_ml_commit_video_format(uint32_t format, uint32_t first_frame) {
    return LiCommitAuroraVideoFormat(format, first_frame);
}

uint32_t aurora_ml_current_video_format(void) {
    lock_stats();
    uint32_t format = submitted_format;
    unlock_stats();
    return format;
}

bool aurora_ml_get_rtt_info(uint32_t* out_rtt_ms, uint32_t* out_variance_ms) {
    aurora_receive_rates_t rates;
    lock_stats();
    bool valid = have_rtt && aurora_receive_read(&receive_window, LiGetMillis(), &rates);
    if (valid) {
        if (out_rtt_ms) *out_rtt_ms = latest_rtt;
        if (out_variance_ms) *out_variance_ms = latest_variance;
    }
    unlock_stats();
    return valid;
}

bool aurora_ml_supports_native_touch(void) {
    return (LiGetHostFeatureFlags() & LI_FF_PEN_TOUCH_EVENTS) != 0;
}

uint32_t aurora_ml_get_host_features(void) {
    return LiGetHostFeatureFlags();
}

/* --- Wake-on-LAN & vkplan Wheel Resolver --- */
static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool aurora_wol_parse_mac(const char* mac_str, uint8_t out_mac[6]) {
    if (!mac_str || !out_mac) return false;
    int idx = 0;
    const char* p = mac_str;
    while (*p && idx < 6) {
        while (*p == ':' || *p == '-' || *p == ' ') ++p;
        if (!p[0] || !p[1]) return false;
        int hi = hex_nibble(p[0]);
        int lo = hex_nibble(p[1]);
        if (hi < 0 || lo < 0) return false;
        out_mac[idx++] = (uint8_t)((hi << 4) | lo);
        p += 2;
    }
    while (*p == ' ') ++p;
    return idx == 6 && *p == '\0';
}

bool aurora_wol_build_magic_packet(const uint8_t mac[6], uint8_t out_packet[AURORA_WOL_PACKET_SIZE]) {
    if (!mac || !out_packet) return false;
    bool all_zero = true;
    for (int i = 0; i < 6; ++i) {
        if (mac[i] != 0) all_zero = false;
    }
    if (all_zero) return false;

    memset(out_packet, 0xFF, 6);
    for (int rep = 0; rep < 16; ++rep) {
        memcpy(out_packet + 6 + rep * 6, mac, 6);
    }
    return true;
}

uint32_t aurora_vk_wheel_resolve(
    float dx_norm,
    float dy_norm,
    float deadzone,
    float sprint_threshold) {
    float mag = sqrtf(dx_norm * dx_norm + dy_norm * dy_norm);
    float dz  = deadzone > 0.02f ? deadzone : 0.18f;
    if (mag < dz) {
        return AURORA_VK_WHEEL_NONE;
    }

    /* Angle in degrees: 0 = Right (+X), 90 = Down (+Y), -90 = Up (-Y) */
    float deg = atan2f(dy_norm, dx_norm) * (180.0f / 3.14159265358979323846f);
    uint32_t mask = 0;

    /* 8-direction overlapping 67.5-degree sectors centered on cardinal axes */
    if (deg >= -157.5f && deg <= -22.5f) {
        mask |= AURORA_VK_WHEEL_W;
    }
    if (deg >= 22.5f && deg <= 157.5f) {
        mask |= AURORA_VK_WHEEL_S;
    }
    if (deg >= -67.5f && deg <= 67.5f) {
        mask |= AURORA_VK_WHEEL_D;
    }
    if (deg >= 112.5f || deg <= -112.5f) {
        mask |= AURORA_VK_WHEEL_A;
    }

    if (sprint_threshold > dz && mag >= sprint_threshold && (mask & AURORA_VK_WHEEL_W)) {
        mask |= AURORA_VK_WHEEL_SPRINT;
    }
    return mask;
}
