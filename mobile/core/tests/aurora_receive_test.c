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
static int check_format(void* ctx, const uint8_t* data, int len, int index, bool idr,
                        uint32_t pts, uint16_t latency_ms, bool hdr) {
    assert(aurora_ml_current_video_format() == AURORA_VF_AV1_HIGH10_444);
    return 0;
}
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
    assert(cb_video_setup(AURORA_VF_H264_MAIN, 1920, 1080, 60, NULL, 0) == 0);
    assert(aurora_ml_current_video_format() == AURORA_VF_H264_MAIN);
    g_callbacks.on_video_frame = check_format;
    DECODE_UNIT unit = {0};
    unit.fullLength = 1;
    unit.videoFormat = AURORA_VF_AV1_HIGH10_444;
    assert(cb_video_submit(&unit) == DR_OK);
    g_callbacks.on_video_frame = NULL;
    cb_video_cleanup();
    assert(aurora_ml_current_video_format() == 0);
    const char status[] = "status abcdef0123456789abcdef0123456789 20000 16000 25000 4";
    const char reduced[] = "status abcdef0123456789abcdef0123456789 13500 10800 25000 5";
    int fps, rate;
    aurora_network_sample_t snapshot;
    int32_t history[AURORA_RTT_SAMPLES];
    uint32_t rtt;
    cb_video_start();
    cb_conn_status(CONN_STATUS_POOR);
    assert(network.poor);
    cb_conn_status(CONN_STATUS_OKAY);
    assert(!network.poor);
    now = 0;
    assert(!strcmp(aurora_ml_path_label(NULL, 0, 0), "Tailscale"));
    assert(!strcmp(aurora_ml_path_label("derp", 100, 200), u8"Tailscale \u00b7 DERP"));
    assert(!strcmp(aurora_ml_path_label("direct", 3100, 3300), u8"Tailscale \u00b7 P2P"));
    assert(!strcmp(aurora_ml_path_label("derp", 200, 3400), u8"Tailscale \u00b7 P2P"));
    assert(!strcmp(aurora_ml_path_label(NULL, 0, 11300), "Tailscale"));
    assert(!strcmp(aurora_ml_path_label("direct", 12100, 12200), u8"Tailscale \u00b7 P2P"));
    for (int i = 0; i < 60; i++) deliver(i * 1001 / 60, 0);
    assert(!aurora_ml_get_receive_stats(&fps, &rate));
    assert(!aurora_ml_adaptive_target(NULL, 0, 20000));
    deliver(1001, 0);
    assert(aurora_ml_get_receive_stats(&fps, &rate) && fps == 5994 && rate == 12000);
    assert(aurora_ml_get_rtt_info(&rtt, NULL) && rtt == 18);
    assert(aurora_ml_performance(&snapshot, history));
    assert(snapshot.fpsHundredths == fps && snapshot.receivedKbps == rate);
    assert(snapshot.decodeUs == 2100 && snapshot.lossHundredths == 0 && snapshot.rttMs == 18);
    assert(history[30] == 18 && history[29] == -1);
    cb_conn_status(CONN_STATUS_POOR);
    assert(aurora_ml_performance(&snapshot, NULL) && snapshot.poor);
    cb_conn_status(CONN_STATUS_OKAY);
    assert(aurora_ml_adaptive_target(NULL, 0, 20000) == -1);
    assert(!aurora_ml_adaptive_target("busy", 4, 20000));
    assert(!aurora_ml_adaptive_target(status, strlen(status), 20000));
    latency = 118;
    next_second(3);
    assert(aurora_ml_performance(&snapshot, history) && !snapshot.poor);
    assert(snapshot.lossHundredths == 476 && history[29] == 18 && history[30] == 118);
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
    assert(!aurora_ml_performance(&snapshot, history));
    assert(history[30] == -1 && history[29] == -1 && history[27] == 18);
    assert(!aurora_ml_get_receive_stats(&fps, &rate) && !aurora_ml_get_rtt_info(&rtt, NULL));
    deliver(now, 0);
    next_second(0);
    assert(aurora_ml_adaptive_target(NULL, 0, 20000) == -1);
    assert(aurora_ml_performance(&snapshot, history));
    assert(history[30] == 18 && history[29] == -1 && history[26] == 18);
    cb_video_stop();
    cb_video_cleanup();
    cb_video_start();
    assert(!aurora_ml_performance(&snapshot, history));
    for (int i = 0; i < AURORA_RTT_SAMPLES; i++) assert(history[i] == -1);
    assert(!strcmp(aurora_ml_path_label(NULL, 0, 12500), "Tailscale"));
    assert(!aurora_ml_get_receive_stats(&fps, &rate) && !aurora_ml_get_rtt_info(&rtt, NULL));
    assert(!aurora_ml_adaptive_target(status, strlen(status), 20000));
    cb_video_stop();
    return 0;
}
