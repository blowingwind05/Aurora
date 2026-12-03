// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_core.h"
#include "PlatformCrypto.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_presence_roundtrip_and_dotnet_guid(void) {
    uint8_t nonce[AURORA_PRESENCE_NONCE_SIZE] = {
        0x10,0x20,0x30,0x40,0x50,0x60,0x70,0x80,
        0x90,0xA0,0xB0,0xC0,0xD0,0xE0,0xF0,0x01
    };
    uint8_t req[AURORA_PRESENCE_PACKET_SIZE];
    assert(aurora_presence_encode_request(nonce, req));
    assert(memcmp(req, "AURORA/PRESENCE/1", 17) == 0);
    assert(req[17] == 1);

    aurora_presence_info_t host_info;
    memset(&host_info, 0, sizeof(host_info));
    assert(aurora_uuid_parse("00112233-4455-6677-8899-aabbccddeeff", host_info.uuid_rfc4122));
    host_info.platform = AURORA_PLATFORM_WINDOWS;
    host_info.hosting  = true;
    strcpy(host_info.name, "书房主机");

    uint8_t reply[AURORA_PRESENCE_PACKET_SIZE];
    assert(aurora_presence_encode_reply(req, &host_info, reply));
    /* Verify .NET little-endian first 3 GUID fields at offset 34 */
    const uint8_t expected_wire_guid[16] = {
        0x33, 0x22, 0x11, 0x00,
        0x55, 0x44,
        0x77, 0x66,
        0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF
    };
    assert(memcmp(reply + 34, expected_wire_guid, 16) == 0);

    uint8_t local_uuid[16];
    assert(aurora_uuid_parse("11111111-2222-3333-4444-555555555555", local_uuid));

    aurora_presence_info_t decoded;
    assert(aurora_presence_decode_reply(reply, sizeof(reply), req, local_uuid, "192.168.1.36", &decoded));
    char uuid_str[37];
    aurora_uuid_format(decoded.uuid_rfc4122, uuid_str);
    assert(strcmp(uuid_str, "00112233-4455-6677-8899-aabbccddeeff") == 0);
    assert(decoded.platform == AURORA_PLATFORM_WINDOWS);
    assert(decoded.hosting == true);
    assert(strcmp(decoded.name, "书房主机") == 0);

    /* Self-UUID reply must be rejected */
    assert(!aurora_presence_decode_reply(reply, sizeof(reply), req, host_info.uuid_rfc4122, "192.168.1.36", &decoded));
}

static void test_pairing_and_grant_wire(void) {
    uint8_t frame[256];
    assert(aurora_pairing_request_frame(AURORA_PAIR_REQ_CLIENT_GRANT, frame, sizeof(frame)) == 14);
    assert(memcmp(frame, "AURORA/AUTH/1\n", 14) == 0);

    /* Offer frame */
    uint8_t raw_offer[AURORA_PAIR_OFFER_SIZE];
    raw_offer[0] = 1;
    memcpy(raw_offer + 1, "0123456789abcdef0123456789abcdef", 32);
    memcpy(raw_offer + 33, "7392", 4);
    aurora_pair_offer_t offer;
    assert(aurora_pairing_parse_offer(raw_offer, sizeof(raw_offer), &offer));
    assert(!offer.rejected);
    assert(strcmp(offer.pin, "7392") == 0);

    /* ClientProof 150-byte transcript */
    uint8_t challenge[AURORA_CHALLENGE_SIZE];
    uint8_t cert_hash[AURORA_SHA256_SIZE];
    memset(challenge, 0xAA, sizeof(challenge));
    memset(cert_hash, 0xBB, sizeof(cert_hash));
    uint8_t transcript[AURORA_TRANSCRIPT_SIZE];
    assert(aurora_client_proof_build_transcript(challenge, cert_hash, transcript));
    assert(memcmp(transcript, "aurora-client-proof/1\0", 22) == 0);
    assert(transcript[22] == 0xAA && transcript[118] == 0xBB);
}

static void test_bitrate_v2_protocol(void) {
    char query[128];
    assert(aurora_bitrate_build_query(NULL, 0, 0, query, sizeof(query)) == 13);
    assert(strcmp(query, "action=status") == 0);

    const char* sess = "abcdef0123456789abcdef0123456789";
    assert(aurora_bitrate_build_query(sess, 25000, 4, query, sizeof(query)) > 0);
    assert(strcmp(query, "action=set&session=abcdef0123456789abcdef0123456789&revision=4&kbps=25000") == 0);

    const char* reply = "applied abcdef0123456789abcdef0123456789 25000 24800 100000 5\n";
    aurora_bitrate_confirmation_t conf;
    aurora_bitrate_status_t st = aurora_bitrate_parse_response(true, sess, 25000, 4, reply, strlen(reply), &conf);
    assert(st == AURORA_BITRATE_OK_APPLIED);
    assert(conf.encoder_kbps == 24800 && conf.revision == 5);
}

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
    test_presence_roundtrip_and_dotnet_guid();
    test_pairing_and_grant_wire();
    test_bitrate_v2_protocol();
    test_touch_and_route_engine();
    test_nist_aes_gcm_and_cbc_crypto();
    test_moonlight_bridge_wol_and_vkplan();
    printf("aurora_core_test: ALL PASSED (including moonlight-common-c-aurora + NIST AES-GCM)\n");
    return 0;
}
