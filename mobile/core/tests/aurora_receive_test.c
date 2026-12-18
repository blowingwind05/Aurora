// SPDX-License-Identifier: GPL-3.0-only
// Exercise the real video callbacks with a deterministic clock and transport.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#define LiGetMillis sample_time
#define LiGetEstimatedRttInfo sample_rtt
#include "../src/aurora_moonlight_bridge.c"

static uint64_t now;
static uint32_t latency = 18;
uint64_t sample_time(void) { return now; }
bool sample_rtt(uint32_t *r, uint32_t *v) {
    *r = latency;
    *v = 2;
    return true;
}

static int number;
static void deliver(uint64_t ms, int skip) {
    now = ms;
    number += skip + 1;
    DECODE_UNIT frame = {0};
    frame.frameNumber = number;
    frame.fullLength = 25025;
    assert(cb_video_submit(&frame) == DR_OK);
    aurora_ml_video_decoded(2100);
}

static void next_second(int skip) {
    uint64_t start = now;
    for (int i = 1; i <= 60; ++i) deliver(start + i * 1000 / 60, i == 1 ? skip : 0);
}

int main(void) {
    const char status[] = "status abcdef0123456789abcdef0123456789 20000 16000 25000 4";
    const char reduced[] = "status abcdef0123456789abcdef0123456789 13500 10800 25000 5";
    int fps, rate;
    uint32_t rtt;
    cb_video_start();
    assert(aurora_ml_weak_ms() == -1);
    cb_conn_status(CONN_STATUS_POOR);
    now = 8000;
    cb_conn_status(CONN_STATUS_POOR);
    assert(aurora_ml_weak_ms() == 8000);
    cb_conn_status(CONN_STATUS_OKAY);
    assert(aurora_ml_weak_ms() == -1);
    now = 0;
    assert(!strcmp(aurora_ml_path_label(NULL, 0, 0), "Tailscale"));
    assert(!strcmp(aurora_ml_path_label("derp", 100, 200), "DERP"));
    assert(!strcmp(aurora_ml_path_label("direct", 3100, 3300), "P2P"));
    assert(!strcmp(aurora_ml_path_label("derp", 200, 3400), "P2P"));
    assert(!strcmp(aurora_ml_path_label(NULL, 0, 11300), "Tailscale"));
    assert(!strcmp(aurora_ml_path_label("direct", 12100, 12200), "P2P"));
    for (int i = 0; i < 60; i++) deliver(i * 1001 / 60, 0);
    assert(!aurora_ml_get_receive_stats(&fps, &rate));
    assert(!aurora_ml_adaptive_target(NULL, 0, 20000));
    deliver(1001, 0);
    assert(aurora_ml_get_receive_stats(&fps, &rate) && fps == 5994 && rate == 12000);
    assert(aurora_ml_get_rtt_info(&rtt, NULL) && rtt == 18);
    assert(aurora_ml_adaptive_target(NULL, 0, 20000) == -1);
    assert(!aurora_ml_adaptive_target("busy", 4, 20000));
    assert(!aurora_ml_adaptive_target(status, strlen(status), 20000));
    latency = 118;
    next_second(3);
    assert(!aurora_ml_adaptive_target(status, strlen(status), 20000));
    assert(!aurora_ml_adaptive_target(status, strlen(status), 20000));
    next_second(3);
    assert(aurora_ml_adaptive_target(status, strlen(status), 20000) == 13500);
    latency = 18;
    for (int i = 0; i < 5; ++i) {
        next_second(0);
        assert(!aurora_ml_adaptive_target(reduced, strlen(reduced), 14000));
    }
    next_second(0);
    assert(aurora_ml_adaptive_target(reduced, strlen(reduced), 14000) == 14000);
    // The next read still reports the old rate. Don't keep writing every second.
    next_second(0);
    assert(!aurora_ml_adaptive_target(reduced, strlen(reduced), 14000));
    next_second(0);
    assert(!aurora_ml_adaptive_target(NULL, 0, 14000));
    aurora_ml_adaptive_reset();
    next_second(0);
    assert(!aurora_ml_adaptive_target(NULL, 0, 20000));
    now += 3000;
    assert(!aurora_ml_get_receive_stats(&fps, &rate) && !aurora_ml_get_rtt_info(&rtt, NULL));
    deliver(now, 0);
    next_second(0);
    assert(aurora_ml_adaptive_target(NULL, 0, 20000) == -1);
    cb_video_stop();
    cb_video_cleanup();
    cb_video_start();
    assert(!strcmp(aurora_ml_path_label(NULL, 0, 12500), "Tailscale"));
    assert(!aurora_ml_get_receive_stats(&fps, &rate) && !aurora_ml_get_rtt_info(&rtt, NULL));
    assert(!aurora_ml_adaptive_target(status, strlen(status), 20000));
    cb_video_stop();
    return 0;
}
