// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_video.h"
#include "aurora_bitrate.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32")
#endif
#else
#include <arpa/inet.h>
#endif

// Sunshine emits its local endpoint, with brackets around IPv6 literals.
static bool encrypted_endpoint(const char *url) {
    static const char prefix[] = "rtspenc://";
    if (strncmp(url, prefix, sizeof(prefix) - 1)) return false;
    const char *host = url + sizeof(prefix) - 1;
    const bool v6 = *host == '[';
    if (v6) ++host;
    const char *end = strchr(host, v6 ? ']' : ':');
    if (!end || (v6 && end[1] != ':')) return false;
    const char *port = end + (v6 ? 2 : 1);
    const char *scope = v6 ? memchr(host, '%', (size_t)(end - host)) : NULL;
    if (scope) {
        if (scope + 1 == end) return false;
        for (const char *p = scope + 1; p < end; ++p)
            if (*p < '0' || *p > '9') return false;
        end = scope;
    }
    char literal[INET6_ADDRSTRLEN];
    size_t length = (size_t)(end - host);
    if (!length || length >= sizeof(literal)) return false;
    memcpy(literal, host, length);
    literal[length] = 0;
    unsigned char address[16];
    if (inet_pton(v6 ? AF_INET6 : AF_INET, literal, address) != 1) return false;
    unsigned number = 0;
    const char *p = port;
    for (; *p >= '0' && *p <= '9'; ++p) {
        if (p - port >= 5) return false;
        number = number * 10 + (*p - '0');
    }
    // Keep the negotiated marker intact for the RTSP core, including on relay routes.
    return number > 0 && number <= 65535 && (!*p || !strcmp(p, "?auroraBatch=1"));
}

void aurora_launch_child(aurora_launch_reply_t *r, const char *name, const char *value) {
    if (!r || r->invalid) return;
    if (!name || !value) {
        r->invalid = true;
    } else if (!strcmp(name, "gamesession") || !strcmp(name, "resume")) {
        r->invalid = r->launched || r->resumed || strcmp(value, "1") != 0;
        r->resumed = !strcmp(name, "resume");
        r->launched = !r->resumed;
    } else if (!strcmp(name, "sessionUrl0")) {
        size_t length = strlen(value);
        r->invalid = r->url[0] || length >= sizeof(r->url) || !encrypted_endpoint(value);
        if (!r->invalid) memcpy(r->url, value, length + 1);
    } else if (!strcmp(name, "AuroraClientCursor")) {
        r->invalid = r->cursor_seen;
        r->cursor_seen = true;
        r->client_cursor = !strcmp(value, "1");
    }
}

const char *aurora_launch_url(const aurora_launch_reply_t *r, const char *status, bool resume) {
    if (!r || r->invalid || !status || strcmp(status, "200") || !r->url[0] ||
        !(resume ? r->resumed : r->launched)) return NULL;
    return r->url;
}

aurora_playback_action_t aurora_playback_exit(aurora_playback_stage_t stage,
    bool explicit_handoff, bool acknowledged, bool clean, bool forced) {
    if (stage == AURORA_PLAY_DRAIN) {
        if (explicit_handoff) return acknowledged ? AURORA_PLAY_START_NEW : AURORA_PLAY_END;
        if (forced) return AURORA_PLAY_DRAIN_FAILED;
        return clean ? AURORA_PLAY_START_NEW : AURORA_PLAY_DRAIN_FAILED;
    }
    if (stage == AURORA_PLAY_DISCARD)
        return forced ? AURORA_PLAY_DRAIN_FAILED : AURORA_PLAY_START_OLD;
    return acknowledged ? AURORA_PLAY_HANDOFF : AURORA_PLAY_END;
}

aurora_playback_action_t aurora_playback_failure(aurora_playback_stage_t stage,
    bool explicit_handoff, bool running, bool can_restore) {
    if (running && explicit_handoff && (stage == AURORA_PLAY_APPLY || stage == AURORA_PLAY_RESTORE))
        return AURORA_PLAY_WAIT;
    if (stage == AURORA_PLAY_APPLY && can_restore)
        return running ? AURORA_PLAY_STOP_NEW : AURORA_PLAY_START_OLD;
    return running ? AURORA_PLAY_STOP : AURORA_PLAY_END;
}

aurora_video_change_plan_t aurora_video_change_plan_build(
    bool live_controls, bool allow_format, bool same_except_bitrate,
    int requested_kbps, int saved_kbps, int live_limit_kbps) {
    const bool changed = requested_kbps != saved_kbps;
    const bool valid = requested_kbps >= AURORA_BITRATE_MIN_KBPS;
    const bool sequence = valid && requested_kbps <= live_limit_kbps;
    aurora_video_change_plan_t plan = {0};
    // Even an equal saved rate may differ from the running encoder.
    plan.try_bitrate = live_controls && same_except_bitrate && valid;
    plan.try_format = live_controls && allow_format && (!changed || sequence);
    if (plan.try_format && changed) plan.bitrate_after_format = requested_kbps;
    return plan;
}

aurora_video_format_action_t aurora_video_format_action(bool current, bool controls_available,
    bool changing_bitrate, bool privacy_allows, bool display_blocked) {
    if (!controls_available || changing_bitrate || !privacy_allows || display_blocked)
        return AURORA_VIDEO_FORMAT_BLOCKED;
    return current ? AURORA_VIDEO_FORMAT_CURRENT : AURORA_VIDEO_SWITCH_FORMAT;
}

aurora_video_replacement_action_t aurora_video_replacement_action(const char *option, bool handoff,
    bool current_quits, bool replacement_allowed, bool requested_quits, bool audio_pending) {
    if (option && (!strcmp(option, "resolution") || !strcmp(option, "fps") || !strcmp(option, "bitrate") ||
                   !strcmp(option, "chroma") || !strcmp(option, "hdr") || !strcmp(option, "video-codec") ||
                   !strcmp(option, "video-decoder") || !strcmp(option, "format")))
        return AURORA_VIDEO_KEEP_CURRENT;
    if (!handoff) {
        if (current_quits) return AURORA_VIDEO_QUITS_APP;
        if (!replacement_allowed) return AURORA_VIDEO_DISPLAY_BUSY;
        if (requested_quits) return AURORA_VIDEO_INVALID_ARGUMENTS;
    }
    if (audio_pending) return AURORA_VIDEO_AUDIO_PENDING;
    return handoff ? AURORA_VIDEO_HANDOFF : AURORA_VIDEO_REPLACE;
}

aurora_video_format_result_t aurora_video_format_result(bool applied, bool fallback,
    bool has_message, const char *option, int reported_fps, int bitrate_after_format) {
    aurora_video_format_result_t result = {AURORA_VIDEO_REJECT, 0, false};
    if (!applied) {
        result.default_error = fallback || !has_message;
        return result;
    }
    // A speculative display inventory cannot confirm cadence before commit.
    if (option && !strcmp(option, "resolution") && reported_fps >= 30 && reported_fps <= 240)
        result.effective_fps = reported_fps;
    result.commit = bitrate_after_format ? AURORA_VIDEO_REQUEST_BITRATE : AURORA_VIDEO_COMMIT_FORMAT;
    return result;
}

aurora_video_commit_t aurora_video_bitrate_result(bool applied, int bitrate_after_format) {
    if (applied) return AURORA_VIDEO_COMMIT_ALL;
    // A failed second write cannot undo a confirmed format change.
    return bitrate_after_format ? AURORA_VIDEO_COMMIT_FORMAT : AURORA_VIDEO_REJECT;
}

aurora_viewport_t aurora_viewport_compute(float stage_w, float stage_h, int remote_w,
                                          int remote_h, float zoom, float pan_x, float pan_y) {
    aurora_viewport_t vp = {0, 0, 0, 0};
    if (!isfinite(stage_w) || !isfinite(stage_h) || !isfinite(zoom) ||
        !isfinite(pan_x) || !isfinite(pan_y) || remote_w <= 0 || remote_h <= 0) return vp;
    stage_w = roundf(stage_w);
    stage_h = roundf(stage_h);
    if (stage_w <= 0 || stage_h <= 0) return vp;

    // Match Moonlight's single-precision product/division, then ceil the fitted
    // axis. An odd spare pixel belongs on the right or bottom.
    float h = ceilf(stage_w * remote_h / remote_w);
    float w = stage_w;
    if (h > stage_h) {
        w = ceilf(stage_h * remote_w / remote_h);
        h = stage_h;
    }
    zoom = fminf(4, fmaxf(1, zoom));
    vp.width = w * zoom;
    vp.height = h * zoom;
    float dx = stage_w - vp.width;
    float dy = stage_h - vp.height;
    vp.x = dx >= 0 ? floorf(dx / 2) : fminf(0, fmaxf(dx, dx / 2 + pan_x));
    vp.y = dy >= 0 ? floorf(dy / 2) : fminf(0, fmaxf(dy, dy / 2 + pan_y));
    return vp;
}

aurora_video_pointer_t aurora_video_pointer_map(aurora_viewport_t vp, float x, float y) {
    aurora_video_pointer_t p = {false, 0, 0, 0, 0};
    if (!(vp.width > 0 && vp.height > 0) || !isfinite(x) || !isfinite(y)) return p;
    p.inside_video = x >= vp.x && x <= vp.x + vp.width && y >= vp.y && y <= vp.y + vp.height;
    p.x = fminf(vp.width, fmaxf(0, x - vp.x));
    p.y = fminf(vp.height, fmaxf(0, y - vp.y));
    p.u = p.x / vp.width;
    p.v = p.y / vp.height;
    return p;
}

aurora_direct_touch_t aurora_touch_map_direct(const aurora_viewport_t *vp, float x, float y) {
    aurora_direct_touch_t result = {false, 0, 0};
    if (!vp) return result;
    aurora_video_pointer_t p = aurora_video_pointer_map(*vp, x, y);
    result.inside_video = p.inside_video;
    result.norm_x = (uint16_t)lroundf(p.u * 65535.0f);
    result.norm_y = (uint16_t)lroundf(p.v * 65535.0f);
    return result;
}

bool aurora_cadence_available(bool advertised, uint32_t active, uint32_t target,
                              int active_width, int active_height, int width, int height) {
    return advertised && target && active == target && width == active_width && height == active_height &&
           aurora_video_dimensions_valid(width, height);
}

int aurora_cadence_followup(int requested, int actual, bool supported) {
    if (requested < 30 || requested > 240) return AURORA_FPS_DISCARD;
    if (actual == requested) return AURORA_FPS_CONFIRMED;
    return supported ? AURORA_FPS_REQUEST : AURORA_FPS_DISCARD;
}

aurora_video_size_t aurora_video_size_for_height(int32_t width, int32_t height, int32_t target) {
    aurora_video_size_t result = {0, 0};
    if (width <= 0 || height <= 0 || target <= 0) return result;
    const double low_w = 320.0 / width, low_h = 200.0 / height;
    const double high_w = 7680.0 / width, high_h = 4320.0 / height;
    const double low = low_w > low_h ? low_w : low_h;
    const double high = high_w < high_h ? high_w : high_h;
    if (low > high) return result;
    const double wanted = (double)target / height;
    const double scale = wanted < low ? low : (wanted > high ? high : wanted);
    result.width = (int32_t)(width * scale / 2 + 0.5) * 2;
    result.height = (int32_t)(height * scale / 2 + 0.5) * 2;
    return result;
}

void aurora_topology_begin(aurora_topology_t *s, uint32_t previous, bool off) {
    const bool restoring = !off && s->display_off;
    *s = (aurora_topology_t){.previous=previous, .display_off=off,
                            .restoring=restoring, .awaiting_baseline=off && !previous};
}

aurora_topology_result_t aurora_topology_observe(aurora_topology_t *s, uint32_t active,
    bool settled, bool can_select, const aurora_output_t *outputs, size_t count) {
    aurora_topology_result_t result = {0};
    const size_t last_count = s->count;
    s->count = 0;
    if (!settled || !active || !outputs || !count || count > AURORA_DISPLAY_LIMIT) return result;
    if (s->display_off) {
        if (count != 1) return result;
        const bool baseline = s->awaiting_baseline;
        s->awaiting_baseline = false;
        if (!outputs[0].is_virtual) {
            // An older host may report its borrowed output as physical.
            if (active == s->previous || baseline) return result;
            result.borrowed = true;
        }
    } else if (s->restoring && (!s->previous || active == s->previous) && !can_select) {
        bool physical = false;
        for (size_t i = 0; i < count; ++i)
            if (outputs[i].id == active && !outputs[i].is_virtual) physical = true;
        if (!physical) return result;
    }
    result.stable = last_count == count && active == s->active;
    for (size_t i = 0; i < count; ++i) {
        aurora_output_t next = outputs[i];
        if (result.borrowed) next.is_virtual = true;
        const aurora_output_t *old = &s->outputs[i];
        if (old->id != next.id || old->is_virtual != next.is_virtual ||
            old->width != next.width || old->height != next.height ||
            old->ready != next.ready || old->selectable != next.selectable)
            result.stable = false;
        s->outputs[i] = next;
    }
    s->active = active;
    s->count = count;
    return result;
}

aurora_display_capabilities_t aurora_display_capabilities(
    aurora_display_inventory_t request, const aurora_output_t *outputs, size_t count) {
    aurora_display_capabilities_t result = {0};
    if (!outputs || !count || count > AURORA_DISPLAY_LIMIT) return result;
    uint32_t ids[AURORA_DISPLAY_LIMIT];
    bool found_pending = false;
    for (size_t i = 0; i < count; ++i) {
        ids[i] = outputs[i].id;
        if (ids[i] == request.pending) found_pending = true;
        if (ids[i] == request.selected && outputs[i].ready) result.active = ids[i];
    }
    if (!aurora_display_ids_valid(ids, count)) return (aurora_display_capabilities_t){0};
    result.valid = true;
    result.unconfirmed = request.has_pending && (!found_pending || !request.generation ||
        request.invalid_frame || (request.pending == request.selected && !request.can_configure));
    result.can_select = request.can_select && !result.unconfirmed;
    result.can_configure = result.active && request.can_configure && !result.unconfirmed;
    result.can_set_fps = result.can_configure && request.can_set_fps;
    return result;
}

bool aurora_display_ids_valid(const uint32_t *ids, size_t count) {
    if (!ids || !count || count > AURORA_DISPLAY_LIMIT) return false;
    for (size_t i = 0; i < count; ++i) {
        if (!ids[i]) return false;
        for (size_t j = 0; j < i; ++j)
            if (ids[i] == ids[j]) return false;
    }
    return true;
}

bool aurora_display_change_applied(bool creating, uint32_t target, bool settled,
                                   bool present, bool is_virtual, bool ready) {
    if (!target || !settled) return false;
    return creating ? present && is_virtual && ready : !present;
}

aurora_display_progress_t aurora_display_observe(
    uint32_t target, uint32_t active, uint32_t pending,
    uint32_t generation, uint32_t expected_generation,
    bool has_first_frame, bool presentation_requested, bool settled) {
    if (!target || !active) return AURORA_DISPLAY_WAIT;
    if (!pending) {
        if (target != active) return AURORA_DISPLAY_REJECTED;
        return settled ? AURORA_DISPLAY_APPLIED : AURORA_DISPLAY_WAIT;
    }
    if (pending != target || !generation || (expected_generation && expected_generation != generation))
        return AURORA_DISPLAY_CONFLICT;
    return has_first_frame && !presentation_requested ? AURORA_DISPLAY_PRESENT : AURORA_DISPLAY_WAIT;
}

aurora_display_progress_t aurora_display_switch_observe(
    aurora_display_flow_t *flow, aurora_display_update_t u, const aurora_format_change_t *format) {
    if (!u.active) return AURORA_DISPLAY_WAIT;
    if (format && flow->target != u.active) return AURORA_DISPLAY_CONFLICT;
    if (format && !u.pending) {
        const char *status = format->status ? format->status : "";
        const bool same_size = format->reported_width == format->width &&
                               format->reported_height == format->height;
        if (!flow->generation) {
            // An already-active mode has no new frame boundary for a prepared decoder.
            if (format->configure_reply && !u.generation && u.settled && u.affected == flow->target &&
                same_size && u.video_fps == flow->fps) return AURORA_DISPLAY_UNSUPPORTED;
            if (!strcmp(status, "unsupported") || !strcmp(status, "mode-unavailable") ||
                !strcmp(status, "switch-unavailable") || !strcmp(status, "incompatible-aspect"))
                return AURORA_DISPLAY_UNSUPPORTED;
            if (!strcmp(status, "busy") || !strcmp(status, "not-ready") || !strcmp(status, "invalid-request"))
                return AURORA_DISPLAY_REJECTED;
        } else if (!flow->armed && format->failed_id == flow->target) {
            return AURORA_DISPLAY_UNSUPPORTED;
        }
        if (!flow->armed || !u.settled) return AURORA_DISPLAY_WAIT;
        if ((u.generation && u.generation != flow->generation) || (format->reported_width && !same_size))
            return AURORA_DISPLAY_CONFLICT;
        if (!aurora_video_format_valid(format->reported_width, format->reported_height, u.video_fps))
            return AURORA_DISPLAY_WAIT;
        // A different cadence cannot invalidate an already presented viewport.
        return format->resizing || u.video_fps == flow->fps ? AURORA_DISPLAY_APPLIED : AURORA_DISPLAY_REJECTED;
    }
    const uint32_t target = flow->operation == AURORA_SELECT || format ? flow->target : u.pending;
    const aurora_display_progress_t progress = aurora_display_observe(
        target, u.active, u.pending, u.generation, flow->generation, u.has_frame, flow->armed, u.settled);
    if (u.pending && progress != AURORA_DISPLAY_CONFLICT) flow->generation = u.generation;
    return progress;
}

aurora_display_step_t aurora_resize_advance(aurora_display_flow_t *flow, aurora_display_update_t u,
    int width, int height, int reported_width, int reported_height, uint32_t failed_id) {
    aurora_display_step_t step = {.delay_ms = AURORA_INVENTORY_POLL_MS};
    if (!flow || flow->operation != AURORA_RESIZE || !flow->target ||
        !aurora_video_format_valid(width, height, flow->fps)) {
        step.failed = true;
        return step;
    }
    const aurora_format_change_t format = {
        width, height, reported_width, reported_height, true, flow->polls == 0, failed_id, NULL
    };
    const aurora_display_progress_t progress = aurora_display_switch_observe(flow, u, &format);
    if (progress == AURORA_DISPLAY_PRESENT) {
        flow->armed = step.present = true;
    } else if (progress != AURORA_DISPLAY_WAIT || (failed_id == flow->target && !u.pending) ||
               flow->polls >= 52) {
        step.failed = progress != AURORA_DISPLAY_APPLIED;
        *flow = (aurora_display_flow_t){0};
        return step;
    }
    ++flow->polls;
    step.busy = true;
    step.delay_ms = AURORA_DISPLAY_POLL_MS;
    return step;
}

aurora_display_step_t aurora_display_advance(aurora_display_flow_t *flow, aurora_display_update_t u) {
    aurora_display_step_t step = {0};
    if (flow->operation == AURORA_CADENCE) {
        // A different refresh rate from the monitor is fine. Confirm the encoder rate.
        const bool applied = u.settled && !u.pending && u.active == flow->target && u.video_fps == flow->fps;
        step.failed = !applied && ((u.active && u.active != flow->target) || ++flow->polls >= 15);
        step.busy = !applied && !step.failed;
        if (!step.busy) *flow = (aurora_display_flow_t){0};
        step.delay_ms = step.busy ? AURORA_DISPLAY_POLL_MS : AURORA_INVENTORY_POLL_MS;
        return step;
    }
    if (flow->operation == AURORA_CREATE && !flow->target && !flow->polls)
        flow->target = u.affected;
    const bool selecting = flow->operation == AURORA_SELECT;
    const aurora_display_progress_t progress = aurora_display_switch_observe(flow, u, NULL);
    if (!u.pending && u.settled) {
        flow->generation = 0;
        flow->armed = false;
    } else if (progress == AURORA_DISPLAY_PRESENT) {
        step.present = flow->armed = true;
    }
    if (flow->operation != AURORA_LIST) {
        const bool done = selecting ? progress == AURORA_DISPLAY_APPLIED :
            aurora_display_change_applied(flow->operation == AURORA_CREATE, flow->target,
                                          u.settled && !u.pending, u.present, u.is_virtual, u.ready);
        if (done && selecting && flow->retiring && flow->retiring != u.active && u.can_retire) {
            const uint32_t old = flow->retiring;
            *flow = (aurora_display_flow_t){AURORA_REMOVE, old, 0, 0, false, 0, 0};
            step.remove = step.busy = true;
            return step;
        }
        if (done || (selecting && progress == AURORA_DISPLAY_REJECTED) || ++flow->polls >= 25) {
            step.failed = !done || flow->retiring != 0;
            *flow = (aurora_display_flow_t){0};
        }
    }
    step.busy = flow->operation != AURORA_LIST || u.pending != 0;
    step.delay_ms = step.busy ? AURORA_DISPLAY_POLL_MS : AURORA_INVENTORY_POLL_MS;
    return step;
}

aurora_video_size_t aurora_video_preset(const char *key) {
    static const struct {
        const char *key;
        aurora_video_size_t size;
    } presets[] = {
        {"1280x720", {1280, 720}}, {"1920x1080", {1920, 1080}},
        {"2560x1440", {2560, 1440}}, {"3840x2160", {3840, 2160}}
    };
    for (size_t i = 0; key && i < sizeof(presets) / sizeof(*presets); ++i)
        if (!strcmp(key, presets[i].key)) return presets[i].size;
    aurora_video_size_t empty = {0, 0};
    return empty;
}

aurora_video_size_t aurora_video_capture(int32_t width, int32_t height, int32_t target) {
    aurora_video_size_t size = {0, 0};
    if (width < 2 || height < 2 || width > 8192 || height > 8192 ||
        width * height > 7680 * 4320) return size;
    if (target) return aurora_video_size_for_height(width, height, target);
    size.width = width & ~1;
    size.height = height & ~1;
    return size;
}

// Auto prefers AV1, then HEVC, then H.264 when available.
// Desktop manual modes allow software decoding. Mobile supplies hardware only.
int32_t aurora_video_offer(int32_t preference, bool hdr, bool av1, bool hevc) {
    int32_t mask = AURORA_VF_H264_MAIN;
    if (hevc && (preference == AURORA_CODEC_AUTO || preference == AURORA_CODEC_HEVC ||
                 preference == AURORA_CODEC_AV1))
        mask |= AURORA_VF_H265_MAIN | (hdr ? AURORA_VF_H265_MAIN10 : 0);
    if (av1 && (preference == AURORA_CODEC_AUTO || preference == AURORA_CODEC_AV1))
        mask |= AURORA_VF_AV1_MAIN8 | (hdr ? AURORA_VF_AV1_MAIN10 : 0);
    return mask;
}

// Sunshine SCM flags differ from the client's Limelight video format bits.
enum {
    HOST_HEVC = 0x100, HOST_HEVC10 = 0x200, HOST_AV1 = 0x10000, HOST_AV110 = 0x20000,
    HOST_444_H264 = 0x40000, HOST_444_HEVC = 0x80000, HOST_444_HEVC10 = 0x100000,
    HOST_444_AV1 = 0x200000, HOST_444_AV110 = 0x400000
};

aurora_video_plan_t aurora_video_plan_build(int32_t preference, uint32_t server,
    bool av1, bool hevc, bool hdr, bool yuv444) {
    aurora_video_plan_t plan = {0};
    // Intersect profiles before choosing a family. An AV1 420 path must not
    // displace HEVC 444, and two independent HDR/444 bits do not imply HDR 444.
    const uint32_t local = (uint32_t)aurora_video_decoder_formats(AURORA_CODEC_AUTO, true, true, av1, hevc);
    uint32_t available = local & aurora_video_formats_for_server(server);
    if (!server) available = AURORA_VF_H264_MAIN;
    if (preference == AURORA_CODEC_H264)
        available &= AURORA_VF_H264_MAIN | AURORA_VF_H264_HIGH8_444;
    else if (preference == AURORA_CODEC_HEVC)
        available &= ~(AURORA_VF_AV1_MAIN8 | AURORA_VF_AV1_MAIN10 | AURORA_VF_AV1_HIGH8_444 | AURORA_VF_AV1_HIGH10_444);
    // No user action ordering at first launch. Prefer HDR on a real conflict,
    // then try SDR 444, then the baseline. Live changes never silently fall back.
    uint32_t chosen = aurora_video_pick_format(available, 0, hdr, yuv444 ? 444 : 420, true);
    if (!chosen && yuv444) chosen = aurora_video_pick_format(available, 0, false, 444, false);
    if (!chosen) chosen = aurora_video_pick_format(available, 0, false, 420, false);
    if (!chosen) return plan;
    plan.codec = aurora_video_format_codec(chosen);
    plan.hdr = aurora_video_format_hdr(chosen);
    plan.yuv444 = aurora_video_format_chroma(chosen) == 444;
    // The SDP sampling attribute applies to the entire offer. Do not let
    // DESCRIBE select a fallback family with a different 444 profile.
    if (plan.yuv444) {
        plan.formats = (int32_t)aurora_video_base_format(chosen);
        return plan;
    }
    // Legacy RTSP advertises base profiles. Do not offer a higher-priority
    // family than the selected one or it can silently defeat the selection.
    plan.formats = aurora_video_offer(plan.codec, plan.hdr,
        (available & (AURORA_VF_AV1_MAIN8 | AURORA_VF_AV1_MAIN10 | AURORA_VF_AV1_HIGH8_444 | AURORA_VF_AV1_HIGH10_444)) != 0,
        (available & (AURORA_VF_H265_MAIN | AURORA_VF_H265_MAIN10 | AURORA_VF_H265_REXT8_444 | AURORA_VF_H265_REXT10_444)) != 0);
    if (!(available & (AURORA_VF_H265_MAIN10 | AURORA_VF_H265_REXT10_444))) plan.formats &= ~AURORA_VF_H265_MAIN10;
    if (!(available & (AURORA_VF_AV1_MAIN10 | AURORA_VF_AV1_HIGH10_444))) plan.formats &= ~AURORA_VF_AV1_MAIN10;
    return plan;
}

bool aurora_video_launch_fields(char *out, size_t capacity, int width, int height,
                                int fps, bool gfe, bool hdr, int chroma) {
    if (!out || !capacity || width <= 0 || height <= 0 || fps <= 0) return false;
    // GFE SOPS falls back to 720p60 if the requested rate exceeds 60.
    int n = snprintf(out, capacity, "&mode=%dx%dx%d%s%s", width, height, gfe && fps > 60 ? 0 : fps,
        hdr ? "&hdrMode=1&clientHdrCapVersion=0&clientHdrCapSupportedFlagsInUint32=0"
              "&clientHdrCapMetaDataId=NV_STATIC_METADATA_TYPE_1&clientHdrCapDisplayData=0x0x0x0x0x0x0x0x0x0x0"
            : (chroma < 0 ? "" : "&hdrMode=0"),
        chroma < 0 ? "" : (chroma ? "&chromaSamplingType=1" : "&chromaSamplingType=0"));
    return n > 0 && (size_t)n < capacity;
}

bool aurora_launch_fields(char *out, size_t capacity, const aurora_launch_options_t *o) {
    if (!o || !aurora_video_launch_fields(out, capacity, o->width, o->height, o->fps,
                                         o->gfe, o->hdr, o->chroma)) return false;
    char controllers[96] = "";
    if (o->controller_mask >= 0) {
        int n = snprintf(controllers, sizeof(controllers), "&remoteControllersBitmap=%d&gcmap=%d&gcpersist=%d",
                         o->controller_mask, o->controller_mask, o->persist_controllers);
        if (n < 0 || (size_t)n >= sizeof(controllers)) return false;
    }
    const size_t used = strlen(out);
    int n = snprintf(out + used, capacity - used,
        "&additionalStates=1&sops=%d&localAudioPlayMode=%d&surroundAudioInfo=%u%s%s%s",
        o->sops, o->local_audio, (unsigned)o->surround_info, controllers,
        o->client_cursor ? "&auroraClientCursor=1" : "",
        o->display_switch ? "&auroraDisplaySwitch=1" : "");
    if (n < 0 || (size_t)n >= capacity - used) return false;
    if (!o->live_bitrate || o->gfe) return true;
    const size_t offset = used + (size_t)n;
    n = snprintf(out + offset, capacity - offset, "&auroraVideoBitrateLimitKbps=%d", AURORA_BITRATE_MAX_KBPS);
    return n > 0 && (size_t)n < capacity - offset;
}

bool aurora_mobile_launch_fields(char *out, size_t capacity, int width, int height, int fps,
                                 bool hdr, bool yuv444, bool muted, bool surround51, int controller_mask) {
    const aurora_launch_options_t options = {
        width, height, fps, false, hdr, yuv444, false, !muted,
        surround51 ? 0x003F0006u : 0x00030002u, controller_mask, false, true, true, true
    };
    return aurora_launch_fields(out, capacity, &options);
}

// Compatibility API reports decoder capabilities before server negotiation.
int32_t aurora_video_decoder_formats(int32_t preference, bool hdr, bool yuv444,
                                     bool av1, bool hevc) {
    // This legacy API enumerates all local decoders for auto, and just the
    // preferred available family for manual queries. It is not a launch offer.
    int32_t mask = aurora_video_offer(preference, hdr, av1, hevc);
    if (preference != AURORA_CODEC_AUTO) {
        if (mask & AURORA_VF_AV1_MAIN8) mask &= AURORA_VF_AV1_MAIN8 | AURORA_VF_AV1_MAIN10;
        else if (mask & AURORA_VF_H265_MAIN) mask &= ~AURORA_VF_H264_MAIN;
    }
    if (!yuv444) return mask;
    if (mask & AURORA_VF_H264_MAIN) mask |= AURORA_VF_H264_HIGH8_444;
    if (mask & AURORA_VF_H265_MAIN) mask |= AURORA_VF_H265_REXT8_444;
    if (mask & AURORA_VF_H265_MAIN10) mask |= AURORA_VF_H265_REXT10_444;
    if (mask & AURORA_VF_AV1_MAIN8) mask |= AURORA_VF_AV1_HIGH8_444;
    if (mask & AURORA_VF_AV1_MAIN10) mask |= AURORA_VF_AV1_HIGH10_444;
    return mask;
}

int32_t aurora_video_features(uint32_t server) {
    int32_t features = 0;
    if (server & (HOST_HEVC | HOST_HEVC10)) features |= AURORA_HOST_HEVC;
    if (server & (HOST_AV1 | HOST_AV110)) features |= AURORA_HOST_AV1;
    if (server & (HOST_HEVC10 | HOST_AV110)) features |= AURORA_HOST_HDR;
    if (server & (HOST_444_H264 | HOST_444_HEVC | HOST_444_HEVC10 | HOST_444_AV1 | HOST_444_AV110))
        features |= AURORA_HOST_444;
    return features;
}

int32_t aurora_video_matching_hdr(int32_t formats, uint32_t server) {
    int32_t matched = 0;
    if (server & HOST_HEVC10) matched |= formats & AURORA_VF_H265_MAIN10;
    if (server & HOST_AV110) matched |= formats & AURORA_VF_AV1_MAIN10;
    return matched;
}

aurora_video_size_t aurora_video_profile_size(int32_t width, int32_t height, int32_t target) {
    aurora_video_size_t size = aurora_video_capture(width >= 2 ? width : 1920,
                                                   height >= 2 ? height : 1080, target);
    return size.width ? size : aurora_video_capture(1920, 1080, target);
}
