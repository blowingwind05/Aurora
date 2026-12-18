// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_core.h"

#include <math.h>

// Mobile touchpad integration. Shared viewport and input transforms live in aurora_video.

void aurora_touchpad_init(aurora_touchpad_state_t* state, float sensitivity) {
    if (!state) return;
    state->sensitivity    = (sensitivity > 0.1f) ? sensitivity : 1.35f;
    state->accel_low      = 0.28f;
    state->accel_high     = 0.52f;
    state->knee_dp_per_ms = 0.85f;
    state->cap_dp_per_ms  = 3.60f;
    state->rem_x          = 0.0f;
    state->rem_y          = 0.0f;
    state->scroll_rem_y   = 0.0f;
}

void aurora_touchpad_reset_Gesture(aurora_touchpad_state_t* state) {
    if (!state) return;
    state->rem_x        = 0.0f;
    state->rem_y        = 0.0f;
    state->scroll_rem_y = 0.0f;
}

aurora_mouse_delta_t aurora_touchpad_step(
    aurora_touchpad_state_t* state,
    float                    delta_dp_x,
    float                    delta_dp_y,
    float                    dt_ms,
    int                      remote_width,
    float                    stage_width_dp
) {
    aurora_mouse_delta_t out = { 0, 0 };
    if (!state) return out;
    if (dt_ms < 1.0f) dt_ms = 1.0f;
    if (dt_ms > 100.0f) dt_ms = 100.0f;

    float dist_dp  = hypotf(delta_dp_x, delta_dp_y);
    float speed    = dist_dp / dt_ms;
    float low_part = fminf(speed, state->knee_dp_per_ms);
    float hi_part  = fmaxf(0.0f, fminf(speed, state->cap_dp_per_ms) - state->knee_dp_per_ms);

    float resolution_scale = 1.6f;
    if (remote_width > 0 && stage_width_dp > 100.0f) {
        resolution_scale = fmaxf(1.15f, fminf(3.2f, ((float)remote_width / stage_width_dp) * 0.62f));
    }

    float gain = state->sensitivity * resolution_scale *
                 (1.0f + state->accel_low * low_part + state->accel_high * hi_part);

    float exact_x = delta_dp_x * gain + state->rem_x;
    float exact_y = delta_dp_y * gain + state->rem_y;

    float trunc_x = truncf(exact_x);
    float trunc_y = truncf(exact_y);

    state->rem_x = exact_x - trunc_x;
    state->rem_y = exact_y - trunc_y;

    if (trunc_x >  4096.0f) trunc_x =  4096.0f;
    if (trunc_x < -4096.0f) trunc_x = -4096.0f;
    if (trunc_y >  4096.0f) trunc_y =  4096.0f;
    if (trunc_y < -4096.0f) trunc_y = -4096.0f;

    out.dx = (int16_t)trunc_x;
    out.dy = (int16_t)trunc_y;
    return out;
}

int16_t aurora_touchpad_scroll(
    aurora_touchpad_state_t* state,
    float                    delta_dp_y,
    bool                     natural_scroll
) {
    if (!state) return 0;
    /* GameStream high-res wheel: 120 units = 1 standard notch */
    float signed_dp = natural_scroll ? delta_dp_y : -delta_dp_y;
    float exact = signed_dp * 4.5f + state->scroll_rem_y;
    float whole = truncf(exact);
    state->scroll_rem_y = exact - whole;
    if (whole >  1200.0f) whole =  1200.0f;
    if (whole < -1200.0f) whole = -1200.0f;
    return (int16_t)whole;
}
