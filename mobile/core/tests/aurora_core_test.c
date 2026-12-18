// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_core.h"
#include "PlatformCrypto.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>



static void test_touch_and_route_engine(void) {
    aurora_viewport_t vp = aurora_viewport_compute(2400.0f, 1080.0f, 1920, 1080, 1.0f, 0.0f, 0.0f);
    assert(vp.width == 1920.0f && vp.height == 1080.0f && vp.x == 240.0f);

    aurora_direct_touch_t dt = aurora_touch_map_direct(&vp, 1200.0f, 540.0f);
    assert(dt.inside_video);
    assert(dt.norm_x >= 32766 && dt.norm_x <= 32769);
    assert(dt.norm_y >= 32766 && dt.norm_y <= 32769);

    aurora_touchpad_state_t pad;
    aurora_touchpad_init(&pad, 1.35f);
    /* Sub-pixel accumulation: tiny 0.2dp steps eventually emit 1px delta */
    int total_dx = 0;
    for (int i = 0; i < 10; ++i) {
        aurora_mouse_delta_t d = aurora_touchpad_step(&pad, 0.2f, 0.0f, 16.0f, 1920, 800.0f);
        total_dx += d.dx;
    }
    assert(total_dx >= 3);

    aurora_route_candidate_t routes[2] = {
        { AURORA_ROUTE_TAILNET, true, true, 38, 4, 0, 3 },
        { AURORA_ROUTE_LAN,     true, true, 4,  1, 0, 3 }
    };
    assert(aurora_route_select_best(routes, 2) == 1);
    assert(aurora_route_initial(true, true, 0) == AURORA_ROUTE_LAN);
    assert(aurora_route_initial(true, true, 1) == AURORA_ROUTE_TAILNET);
    assert(aurora_route_initial(false, true, 0) == AURORA_ROUTE_TAILNET);
    assert(aurora_route_initial(false, false, 0) == AURORA_ROUTE_NONE);
    assert(aurora_route_delay(true, 7500, -1) == 500);
    assert(aurora_route_delay(true, 8500, 600) == 600);
    assert(aurora_route_delay(false, 0, 0) == 30000);
    aurora_route_quality_t far = {3, 100}, near = {3, 80}, weak = {2, 5}, lan = {3, 50};
    assert(aurora_route_better(far, near));
    assert(!aurora_route_better(far, weak));
    assert(aurora_route_compare(far, lan, NULL, true, false).stop_comparison);
    assert(!aurora_route_compare(far, near, NULL, true, false).prefer);
    assert(aurora_route_compare(far, near, NULL, true, true).prefer);
    assert(aurora_route_should_migrate(&routes[0], 0, &routes[1], true));
    assert(!aurora_route_should_migrate(&routes[0], 0, &routes[1], false)); /* Blocked by privacy screen */
}

static void test_nist_aes_gcm_and_cbc_crypto(void) {
    /* NIST SP 800-38D Test Case 2 (128-bit key, 96-bit / 12-byte IV) */
    uint8_t key0[16] = {0};
    uint8_t iv12[12] = {0};
    uint8_t pt16[16] = {0};
    uint8_t ct16[16] = {0};
    uint8_t tag16[16] = {0};
    int out_len = 0;

    PPLT_CRYPTO_CONTEXT enc = PltCreateCryptoContext();
    PPLT_CRYPTO_CONTEXT dec = PltCreateCryptoContext();
    assert(enc != NULL && dec != NULL);

    assert(PltEncryptMessage(enc, ALGORITHM_AES_GCM, 0, key0, 16, iv12, 12, tag16, 16, pt16, 16, ct16, &out_len));
    assert(out_len == 16);
    const uint8_t expected_ct_tc2[16] = {
        0x03,0x88,0xda,0xce,0x60,0xb6,0xa3,0x92,0xf3,0x28,0xc2,0xb9,0x71,0xb2,0xfe,0x78
    };
    const uint8_t expected_tag_tc2[16] = {
        0xab,0x6e,0x47,0xd4,0x2c,0xec,0x13,0xbd,0xf5,0x3a,0x67,0xb2,0x12,0x57,0xbd,0xdf
    };
    assert(memcmp(ct16, expected_ct_tc2, 16) == 0);
    assert(memcmp(tag16, expected_tag_tc2, 16) == 0);

    uint8_t recovered[16] = {0xFF};
    assert(PltDecryptMessage(dec, ALGORITHM_AES_GCM, 0, key0, 16, iv12, 12, tag16, 16, ct16, 16, recovered, &out_len));
    assert(out_len == 16 && memcmp(recovered, pt16, 16) == 0);

    /* Tampered tag MUST be rejected */
    tag16[3] ^= 0x01;
    assert(!PltDecryptMessage(dec, ALGORITHM_AES_GCM, 0, key0, 16, iv12, 12, tag16, 16, ct16, 16, recovered, &out_len));

    /* 16-byte IV GCM roundtrip (used by moonlight-common-c InputStream.c) */
    uint8_t iv16[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    const char* msg = "AuroraMoonlightInput16ByteIV";
    uint8_t ct_var[64] = {0}, dec_var[64] = {0}, tag_var[16] = {0};
    assert(PltEncryptMessage(enc, ALGORITHM_AES_GCM, 0, key0, 16, iv16, 16, tag_var, 16,
                             (uint8_t*)msg, (int)strlen(msg), ct_var, &out_len));
    assert(PltDecryptMessage(dec, ALGORITHM_AES_GCM, 0, key0, 16, iv16, 16, tag_var, 16,
                             ct_var, out_len, dec_var, &out_len));
    assert((size_t)out_len == strlen(msg) && memcmp(dec_var, msg, strlen(msg)) == 0);

    /* AES-128-CBC + PKCS#7 roundtrip (used by AudioStream.c) */
    PltDestroyCryptoContext(enc);
    PltDestroyCryptoContext(dec);
    enc = PltCreateCryptoContext();
    dec = PltCreateCryptoContext();
    uint8_t cbc_buf[32];
    memset(cbc_buf, 0, sizeof(cbc_buf));
    memcpy(cbc_buf, "OpusFrame19ByteTest", 19);
    uint8_t cbc_ct[32] = {0}, cbc_pt[32] = {0};
    assert(PltEncryptMessage(enc, ALGORITHM_AES_CBC, CIPHER_FLAG_RESET_IV | CIPHER_FLAG_PAD_TO_BLOCK_SIZE,
                             key0, 16, iv16, 16, NULL, 0, cbc_buf, 19, cbc_ct, &out_len));
    assert(out_len == 32);
    assert(PltDecryptMessage(dec, ALGORITHM_AES_CBC, CIPHER_FLAG_RESET_IV | CIPHER_FLAG_FINISH,
                             key0, 16, iv16, 16, NULL, 0, cbc_ct, 32, cbc_pt, &out_len));
    assert(out_len == 19 && memcmp(cbc_pt, "OpusFrame19ByteTest", 19) == 0);

    PltDestroyCryptoContext(enc);
    PltDestroyCryptoContext(dec);
}

static void test_moonlight_bridge_wol_and_vkplan(void) {
    /* Verify real upstream moonlight-common-c linkage */
    const char* launch_q = aurora_ml_get_launch_query_params();
    assert(launch_q != NULL && strlen(launch_q) > 0);
    char fields[AURORA_LAUNCH_FIELDS_SIZE];
    assert(aurora_mobile_launch_fields(fields, sizeof(fields), 2560, 1440, 144, true, true, true, true, 1));
    assert(strstr(fields, "&localAudioPlayMode=0&surroundAudioInfo=4128774"));
    assert(strstr(fields, "&remoteControllersBitmap=1&gcmap=1&gcpersist=0"));
    assert(strstr(fields, "&auroraClientCursor=1&auroraDisplaySwitch=1&auroraVideoBitrateLimitKbps=150000"));
    assert(aurora_mobile_launch_fields(fields, sizeof(fields), 1920, 1200, 60, false, false, false, false, -1));
    assert(strstr(fields, "&localAudioPlayMode=1&surroundAudioInfo=196610"));
    assert(!strstr(fields, "gcmap"));
    assert(!aurora_mobile_launch_fields(fields, 64, 1920, 1200, 60, false, false, false, false, -1));

    /* Verify YUV 4:4:4 + HDR10 format bitmask */
    int32_t mask = aurora_ml_build_video_format_mask(AURORA_CODEC_AUTO, true, true, true, true);
    assert((mask & AURORA_VF_AV1_HIGH10_444) != 0);
    assert((mask & AURORA_VF_H265_REXT10_444) != 0);
    assert((mask & AURORA_VF_H264_HIGH8_444) != 0);

    /* Verify RFC 7845 OpusHead header */
    uint8_t opus_head[19];
    assert(aurora_ml_build_opus_head(2, 48000, opus_head) == 19);
    assert(memcmp(opus_head, "OpusHead", 8) == 0);
    assert(opus_head[9] == 2);
    assert(opus_head[12] == 0x80 && opus_head[13] == 0xBB); /* 48000 = 0x0000BB80 LE */

    /* Verify Wake-on-LAN Magic Packet */
    uint8_t mac[6];
    uint8_t wol[AURORA_WOL_PACKET_SIZE];
    assert(aurora_wol_parse_mac("AA:BB:CC:11:22:33", mac));
    assert(aurora_wol_build_magic_packet(mac, wol));
    for (int i = 0; i < 6; ++i) assert(wol[i] == 0xFF);
    assert(memcmp(wol + 6, mac, 6) == 0);
    assert(memcmp(wol + 96, mac, 6) == 0);

    /* Verify vkplan 8-direction WASD + Sprint lock wheel */
    assert(aurora_vk_wheel_resolve(0.05f, -0.05f, 0.18f, 1.15f) == AURORA_VK_WHEEL_NONE);
    assert(aurora_vk_wheel_resolve(0.0f, -0.8f, 0.18f, 1.15f) == AURORA_VK_WHEEL_W);
    assert(aurora_vk_wheel_resolve(0.0f, -1.30f, 0.18f, 1.15f) == (AURORA_VK_WHEEL_W | AURORA_VK_WHEEL_SPRINT));
    assert(aurora_vk_wheel_resolve(0.7f, -0.7f, 0.18f, 1.15f) == (AURORA_VK_WHEEL_W | AURORA_VK_WHEEL_D));
}

int main(void) {
    int fps, kbps;
    assert(!aurora_ml_get_receive_stats(&fps, &kbps));
    assert(!aurora_ml_get_rtt_info(NULL, NULL));
    test_touch_and_route_engine();
    test_nist_aes_gcm_and_cbc_crypto();
    test_moonlight_bridge_wol_and_vkplan();
    printf("aurora_core_test: ALL PASSED (including moonlight-common-c-aurora + NIST AES-GCM)\n");
    return 0;
}
