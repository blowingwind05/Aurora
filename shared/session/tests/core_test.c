// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_session.h"
#include "aurora_preferences.h"
#include "aurora_identity.h"
#include "aurora_video.h"
#include "aurora_presence.h"
#include "aurora_route.h"
#include "aurora_adaptive.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void test_pairing_and_grant_wire(void) {
    uint8_t scope[AURORA_GRANT_SCOPE_MAX];
    const char expected[] = "aurora-tailnet-scope/1\0\0\x10" "9007199254740993"
                            "\0\x07network\0\x09host-node\0\x0b" "client-node";
    assert(aurora_grant_scope(9007199254740993LL, "network", 7, "host-node", 9,
                               "client-node", 11, scope, sizeof(scope)) == sizeof(expected) - 1);
    assert(!memcmp(scope, expected, sizeof(expected) - 1));
    assert(!aurora_grant_scope(1, "net", 3, "a", 1, "a", 1, scope, sizeof(scope)));
    assert(!aurora_grant_scope(1, "n\0t", 3, "a", 1, "b", 1, scope, sizeof(scope)));
    assert(!aurora_grant_scope(1, "net", 3, "a", 1, "b", 1, scope, 4));
    assert(aurora_grant_delay_ms(true, 0) == 210000);
    assert(aurora_grant_delay_ms(true, 209999) == 1);
    assert(aurora_grant_delay_ms(true, 210000) == 0);
    assert(aurora_grant_delay_ms(false, 0) == 5000);
    assert(aurora_grant_delay_ms(false, INT64_MAX) == 0);
    assert(aurora_grant_delay_ms(true, -1) == 0);
    char hex[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    uint8_t digest[AURORA_SHA256_SIZE];
    assert(aurora_certificate_pin(hex, 64, true, digest) && digest[0] == 1 && digest[31] == 239);
    hex[63] = 'F';
    assert(aurora_certificate_pin(hex, 64, false, digest) && digest[31] == 239);
    assert(!aurora_certificate_pin(hex, 64, true, NULL));
    assert(!aurora_certificate_pin(hex, 63, false, NULL));
    assert(!aurora_certificate_pin(hex, 65, false, NULL));
    memset(digest, 42, sizeof(digest));
    hex[40] = 0;
    assert(!aurora_certificate_pin(hex, 64, false, digest) && digest[0] == 42);
    hex[40] = ' ';
    assert(!aurora_certificate_pin(hex, 64, false, NULL));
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
    assert(aurora_wire_client_proof(challenge, cert_hash, transcript));
    assert(memcmp(transcript, "aurora-client-proof/1\0", 22) == 0);
    assert(transcript[22] == 0xAA && transcript[118] == 0xBB);
}

static void test_bitrate_v2_protocol(void) {
    char query[128];
    assert(aurora_wire_bitrate_query(NULL, 0, 0, query, sizeof(query)) == 13);
    assert(strcmp(query, "action=status") == 0);

    const char* sess = "abcdef0123456789abcdef0123456789";
    assert(aurora_wire_bitrate_query(sess, 25000, 4, query, sizeof(query)) > 0);
    assert(strcmp(query, "action=set&session=abcdef0123456789abcdef0123456789&revision=4&kbps=25000") == 0);

    const char* reply = "applied abcdef0123456789abcdef0123456789 25000 24800 100000 5\n";
    aurora_bitrate_confirmation_t conf;
    aurora_bitrate_status_t st = aurora_wire_bitrate_reply(true, sess, 25000, 4, reply, strlen(reply), &conf);
    assert(st == AURORA_BITRATE_OK_APPLIED);
    assert(conf.encoder_kbps == 24800 && conf.revision == 5);
    const char status[] = "status abcdef0123456789abcdef0123456789 20000 16000 25000 4";
    assert(aurora_bitrate_plan(status, strlen(status), 30000, query, sizeof(query)) == 25000);
    assert(strcmp(query, "action=set&session=abcdef0123456789abcdef0123456789&revision=4&kbps=25000") == 0);
    assert(aurora_bitrate_confirm(status, strlen(status), 30000, reply, strlen(reply)) == 25000);
    assert(!aurora_bitrate_confirm(status, strlen(status), 20000, reply, strlen(reply)));
    const char rounded[] = "applied abcdef0123456789abcdef0123456789 25000 25001 25000 5";
    assert(aurora_bitrate_confirm(status, strlen(status), 25000, rounded, strlen(rounded)) == 25000);
    assert(!aurora_bitrate_plan(status, strlen(status), 30000, query, 4));
    const char stale[] = "applied abcdef0123456789abcdef0123456789 25000 24000 25000 4";
    assert(!aurora_bitrate_confirm(status, strlen(status), 25000, stale, strlen(stale)));
    assert(!aurora_bitrate_confirm(status, strlen(status), 25000, "busy", 4));
    const char applied[] = "status abcdef0123456789abcdef0123456789 25000 24999 25000 5";
    const char wrong_session[] = "status 00000000000000000000000000000000 25000 24999 25000 5";
    const char superseded[] = "status abcdef0123456789abcdef0123456789 25000 24999 25000 6";
    assert(aurora_bitrate_step(499) == 500 && aurora_bitrate_step(12750) == 13000);
    assert(aurora_bitrate_step(INT32_MAX) == 150000);
    assert(aurora_rate_preview(20000, 0, 20100) == 0);
    assert(aurora_rate_preview(20000, 21500, 20000) == 20000);
    assert(aurora_rate_preview(20000, 21500, 21400) == 0);
    assert(aurora_rate_finish(18000, 21500, 21500) == AURORA_RATE_SUPERSEDED);
    assert(aurora_rate_finish(18000, 18000, 0) == 0);
    assert(aurora_rate_finish(30000, 30000, 25000) == 25000);
    assert(aurora_bitrate_reconcile(status, strlen(status), 30000, reply, strlen(reply), 0) == 25000);
    assert(aurora_bitrate_reconcile(status, strlen(status), 30000, "pending", 7, 0) == -350);
    assert(aurora_bitrate_reconcile(status, strlen(status), 30000, NULL, 0, 1) == -700);
    assert(aurora_bitrate_reconcile(status, strlen(status), 30000, status, strlen(status), 2) == -1400);
    assert(aurora_bitrate_reconcile(status, strlen(status), 30000, applied, strlen(applied), 3) == 25000);
    assert(!aurora_bitrate_reconcile(status, strlen(status), 30000, NULL, 0, 4));
    assert(!aurora_bitrate_reconcile(status, strlen(status), 30000, wrong_session, strlen(wrong_session), 1));
    assert(!aurora_bitrate_reconcile(status, strlen(status), 30000, superseded, strlen(superseded), 1));
    assert(!aurora_bitrate_reconcile(status, strlen(status), 30000, "rejected", 8, 0));
}

static void test_launch_capabilities(void) {
    char *fields[64] = {0};
    char id[] = "host", name[] = "test", paired[] = "1", version[] = "1.0";
    char app[] = "881448767", batch[] = "1", invalid[] = "2147483648";
    const size_t count = aurora_serverinfo_count();
    assert(count <= 64);
    size_t app_index = count;
    for (size_t i = 0; i < count; ++i) {
        const char *field = aurora_serverinfo_name(i);
        if (!strcmp(field, "uniqueid")) fields[i] = id;
        if (!strcmp(field, "hostname")) fields[i] = name;
        if (!strcmp(field, "PairStatus")) fields[i] = paired;
        if (!strcmp(field, "appversion")) fields[i] = version;
        if (!strcmp(field, "AuroraDesktopAppId")) { fields[i] = app; app_index = i; }
        if (!strcmp(field, "AuroraRtspBatch")) fields[i] = batch;
    }
    aurora_serverinfo result = {0};
    assert(aurora_serverinfo_normalize(fields, count, 48989, 0, &result));
    assert(result.desktop_app_id == 881448767 && result.rtsp_batch);
    paired[0] = '0';
    assert(aurora_serverinfo_normalize(fields, count, 48989, 0, &result));
    assert(!result.desktop_app_id && !result.rtsp_batch);
    paired[0] = '1';
    fields[app_index] = invalid;
    assert(aurora_serverinfo_normalize(fields, count, 48989, 0, &result));
    assert(!result.desktop_app_id);
}

static void test_presence_roundtrip_and_dotnet_guid(void) {
    uint8_t nonce[AURORA_PRESENCE_NONCE_SIZE] = {
        0x10,0x20,0x30,0x40,0x50,0x60,0x70,0x80,
        0x90,0xA0,0xB0,0xC0,0xD0,0xE0,0xF0,0x01
    };
    uint8_t req[AURORA_PRESENCE_PACKET_SIZE];
    assert(aurora_presence_encode_request(nonce, req));
    assert(memcmp(req, "AURORA/PRESENCE/1", 17) == 0);
    assert(req[17] == 1);
    assert(!memcmp(req + 34, "AWP1", 4));

    aurora_presence_info_t host_info;
    memset(&host_info, 0, sizeof(host_info));
    assert(aurora_uuid_parse("00112233-4455-6677-8899-aabbccddeeff", host_info.uuid_rfc4122));
    host_info.platform = AURORA_PLATFORM_WINDOWS;
    host_info.hosting  = true;
    strcpy(host_info.name, "书房主机");

    uint8_t reply[AURORA_PRESENCE_PACKET_SIZE];
    assert(aurora_presence_encode_reply(req, &host_info, reply));
    strcpy(host_info.wallpaper_revision, "0123456789abcdef");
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
    assert(strcmp(decoded.wallpaper_revision, "0123456789abcdef") == 0);
    char uuid_str[37];
    aurora_uuid_format(decoded.uuid_rfc4122, uuid_str);
    assert(strcmp(uuid_str, "00112233-4455-6677-8899-aabbccddeeff") == 0);
    assert(decoded.platform == AURORA_PLATFORM_WINDOWS);
    assert(decoded.hosting == true);
    assert(strcmp(decoded.name, "书房主机") == 0);

    /* Self-UUID reply must be rejected */
    assert(!aurora_presence_decode_reply(reply, sizeof(reply), req, host_info.uuid_rfc4122, "192.168.1.36", &decoded));

    uint8_t *raw = reply + PRESENCE_NAME_OFFSET;
    memset(raw, 0, AURORA_PRESENCE_NAME_MAX);
    memcpy(raw, "\xc2\x85Studio\xe3\x80\x80", 11);
    assert(aurora_presence_decode_reply(reply, sizeof(reply), req, local_uuid, "fallback", &decoded));
    assert(!strcmp(decoded.name, "Studio"));
    memset(raw, 0, AURORA_PRESENCE_NAME_MAX);
    memcpy(raw, "A\tB", 3);
    assert(aurora_presence_decode_reply(reply, sizeof(reply), req, local_uuid, "fallback", &decoded));
    assert(!strcmp(decoded.name, "fallback"));
    memset(raw, 0, AURORA_PRESENCE_NAME_MAX);
    memcpy(raw, "\xe2\x82", 2);
    assert(aurora_presence_decode_reply(reply, sizeof(reply), req, local_uuid, "", &decoded));
    assert(!strcmp(decoded.name, "\xef\xbf\xbd"));
    char truncated[4];
    assert(aurora_presence_name_encode("a\xe9\x9b\xaa", 4, truncated, 3) == 1);
    assert(aurora_presence_name_encode("a\xe9\x9b\xaa", 4, truncated, 4) == 4);
}

static void test_privacy_session(void) {
    aurora_privacy_session_t s = aurora_privacy_initial();
    assert(!aurora_privacy_begin(&s, AURORA_PRIVACY_WRITE_IMAGE, true, true));
    assert(!aurora_privacy_begin(&s, AURORA_PRIVACY_ON, false, true));
    assert(!aurora_privacy_begin(&s, AURORA_PRIVACY_DISPLAY_OFF, true, false));
    const int retry[] = {350, 700, 1400, 2800, 0};
    for (int i = 0; i < 5; ++i) {
        uint64_t id = aurora_privacy_begin(&s, AURORA_PRIVACY_STATUS, true, true);
        assert(id && !aurora_privacy_begin(&s, AURORA_PRIVACY_ON, true, true));
        assert(aurora_privacy_finish(&s, id, AURORA_PRIVACY_UNAVAILABLE, 10).accepted);
        assert(aurora_privacy_next_read(&s, 10) == retry[i]);
    }
    uint64_t id = aurora_privacy_begin(&s, AURORA_PRIVACY_DISPLAY_OFF, true, true);
    assert(aurora_privacy_finish(&s, id, AURORA_PRIVACY_DISPLAY_OFF, 20).applied);
    assert(!aurora_privacy_begin(&s, AURORA_PRIVACY_DISPLAY_OFF, true, true));
    id = aurora_privacy_begin(&s, AURORA_PRIVACY_ON, true, true);
    assert(!aurora_privacy_finish(&s, id, AURORA_PRIVACY_INVALID, 30).mismatch);
    assert(aurora_privacy_next_read(&s, 31) == 750);
    id = aurora_privacy_begin(&s, AURORA_PRIVACY_STATUS, true, true);
    assert(aurora_privacy_finish(&s, id, AURORA_PRIVACY_UNAVAILABLE, 22030).mismatch);
    assert(aurora_privacy_next_read(&s, 22030) == 350);
    id = aurora_privacy_begin(&s, AURORA_PRIVACY_STATUS, true, true);
    assert(aurora_privacy_finish(&s, id, AURORA_PRIVACY_OFF, 23000).accepted);
    id = aurora_privacy_begin(&s, AURORA_PRIVACY_WRITE_IMAGE, true, true);
    assert(aurora_privacy_finish(&s, id, AURORA_PRIVACY_IMAGE_READY, 23001).receipt == AURORA_PRIVACY_IMAGE_FAILED);
    assert(!aurora_privacy_finish(&s, id, AURORA_PRIVACY_SAVED, 23002).accepted);
    id = aurora_privacy_begin(&s, AURORA_PRIVACY_WRITE_IMAGE, true, true);
    aurora_privacy_revoke(&s);
    uint64_t next = aurora_privacy_begin(&s, AURORA_PRIVACY_STATUS, true, true);
    assert(!aurora_privacy_finish(&s, id, AURORA_PRIVACY_SAVED_LIVE, 24000).accepted);
    assert(aurora_privacy_finish(&s, next, AURORA_PRIVACY_UNSUPPORTED, 24001).accepted);
    assert(s.mode == AURORA_PRIVACY_INVALID);
    next = aurora_privacy_begin(&s, AURORA_PRIVACY_STATUS, true, true);
    assert(aurora_privacy_finish(&s, next, AURORA_PRIVACY_UNSUPPORTED, 24002).accepted);
    assert(s.mode == AURORA_PRIVACY_UNSUPPORTED && !aurora_privacy_next_read(&s, 24002));
    assert(!aurora_privacy_begin(&s, AURORA_PRIVACY_ON, true, true));
    assert(aurora_privacy_http_mode(404, NULL, 0, false) == AURORA_PRIVACY_INVALID);
    assert(aurora_privacy_http_mode(200, "unsupported", 11, true) == AURORA_PRIVACY_INVALID);
    assert(aurora_privacy_http_save(204, 0, "live-update", 11) == AURORA_PRIVACY_SAVED_LIVE);
    assert(aurora_privacy_http_save(204, 1, NULL, 0) == AURORA_PRIVACY_IMAGE_FAILED);
    assert(aurora_privacy_http_save(-1, 0, NULL, 0) == AURORA_PRIVACY_UNCONFIRMED);
}

static void test_safety_decisions(void) {
    const char sas_query[] = "session=0123456789abcdef0123456789abcdef&action=sas";
    aurora_safety_request_t one_shot = {0};
    assert(aurora_safety_action_valid("sas", 3));
    assert(!aurora_safety_action_valid("sas\0", 4));
    assert(!aurora_safety_action_valid("sas&action=sas", 14));
    assert(aurora_safety_request(sas_query, sizeof(sas_query) - 1, &one_shot));
    assert(one_shot.option == AURORA_SAFETY_SAS && one_shot.target == 0);
    assert(!aurora_safety_action(AURORA_SAFETY_SAS, 1, NULL));
    assert(!aurora_safety_request(sas_query, sizeof(sas_query), &one_shot));
    for (int i = 0; i < 3; ++i) {
        const aurora_safety_option_t *s = &aurora_safety_switches[i];
        assert(aurora_safety_action_valid(s->enable, strlen(s->enable)));
        assert(aurora_safety_action_valid(s->disable, strlen(s->disable)));
    }
    assert(aurora_safety_action_valid("gain-0", 6));
    assert(aurora_safety_action_valid("gain-100", 8));
    assert(!aurora_safety_action_valid("gain-01", 7));
    assert(!aurora_safety_action_valid("gain-101", 8));
    assert(!aurora_safety_action_valid("finish\0x", 8));
    char command[16];
    assert(!strcmp(aurora_safety_action(AURORA_SAFETY_RESTORE, 0, command), "restore-off"));
    assert(!strcmp(aurora_safety_action(AURORA_SAFETY_GAIN, 0, command), "gain-0"));
    assert(!aurora_safety_action(AURORA_SAFETY_MUTE, 2, command));
    assert(!aurora_safety_action(AURORA_SAFETY_GAIN, 101, command));
    assert(!aurora_safety_action(-1, 1, command));

    aurora_safety_state_t state = {0};
    int gain = -1;
    assert(aurora_safety_response("ok 0 1 0 1 0 1", 14, &state, &gain) == AURORA_SAFE_OK);
    assert(aurora_safety_view(&state, -1, AURORA_SAFETY_LOCK, 1, false).change);
    assert(!aurora_safety_view(&state, -1, AURORA_SAFETY_MUTE, 1, true).available);
    assert(!aurora_safety_view(&state, -1, AURORA_SAFETY_RESTORE, 0, false).change);
    assert(aurora_safety_view(NULL, 100, AURORA_SAFETY_GAIN, 0, false).change);
    assert(aurora_safety_pending(NULL, AURORA_SAFETY_LOCK, 1, 1, false, false) == AURORA_SAFE_WAIT);
    assert(aurora_safety_pending(&state, AURORA_SAFETY_LOCK, 1, 2, false, false) == AURORA_SAFE_SEND);
    assert(aurora_safety_pending(&state, AURORA_SAFETY_LOCK, 1, 3, false, false) == AURORA_SAFE_DROP);
    assert(aurora_safety_pending(&state, AURORA_SAFETY_LOCK, 1, 1, true, false) == AURORA_SAFE_DROP);
    assert(aurora_safety_pending(&state, AURORA_SAFETY_LOCK, 0, 3, true, false) == AURORA_SAFE_APPLIED);

    aurora_safety_step_t x = {0};
    x.policy = AURORA_SAFE_DESKTOP;
    x.option = AURORA_SAFETY_GAIN;
    x.reply = AURORA_SAFE_UNSUPPORTED;
    assert(aurora_safety_decide(x, NULL, -1).refresh);
    x.previous_unsupported = true;
    assert(aurora_safety_decide(x, NULL, -1).unsupported);
    x.phase = AURORA_SAFE_WRITE;
    x.target = 0;
    x.reply = AURORA_SAFE_GAIN;
    assert(!aurora_safety_decide(x, NULL, 1).confirmed);
    assert(aurora_safety_decide(x, NULL, 0).matched);

    x.policy = AURORA_SAFE_ANDROID;
    x.reply = AURORA_SAFE_PENDING;
    for (int i = 0; i < 4; ++i) {
        x.attempt = i;
        assert(aurora_safety_decide(x, NULL, -1).delay_ms == (350 << i));
    }
    x.attempt = 4;
    assert(aurora_safety_decide(x, NULL, -1).refresh);
    x.policy = AURORA_SAFE_IOS;
    x.attempt = 0;
    x.reply = AURORA_SAFE_FAILED;
    assert(aurora_safety_decide(x, NULL, -1).delay_ms == 350);
    x.phase = AURORA_SAFE_VERIFY;
    x.original = AURORA_SAFE_FAILED;
    x.reply = AURORA_SAFE_GAIN;
    assert(!aurora_safety_decide(x, NULL, 0).matched);
    x.original = AURORA_SAFE_MISSING;
    assert(aurora_safety_decide(x, NULL, 0).matched);
    x.phase = AURORA_SAFE_READ;
    x.reply = AURORA_SAFE_MISSING;
    x.missing = 4;
    assert(!aurora_safety_decide(x, NULL, -1).delay_ms);
}

static void test_session_safety(void) {
    aurora_safety_state_t state;
    assert(aurora_safety_parse("ok 1 0 1 0 1 1", 14, &state));
    assert(state.muted && !state.restore_audio && state.lock_on_end && !state.mute_available);
    assert(state.keep_muted_available && state.lock_available && !state.starting);
    assert(aurora_safety_parse("starting 0 1 0 0 0 1", 20, &state) && state.starting);
    assert(!aurora_safety_parse("ok 1 0 1 2 1 1", 14, &state));
    assert(!aurora_safety_parse("ok 1 0 1 0 1 1\n", 15, &state));
    const char *modes[] = {"off", "on", "display-off"};
    for (int i = 0; i < 3; ++i) {
        assert(!strcmp(aurora_privacy_action(i), modes[i]));
        assert(aurora_privacy_parse(modes[i], strlen(modes[i]), false) == i);
    }
    assert(!strcmp(aurora_privacy_action(AURORA_PRIVACY_STATUS), "status"));
    assert(!aurora_privacy_action(AURORA_PRIVACY_INVALID));
    assert(aurora_privacy_parse("unsupported", 11, true) == AURORA_PRIVACY_UNSUPPORTED);
    assert(aurora_privacy_parse("unsupported", 11, false) == AURORA_PRIVACY_INVALID);
    assert(aurora_privacy_parse("unavailable", 11, false) == AURORA_PRIVACY_UNAVAILABLE);
    assert(aurora_privacy_parse("on\0x", 4, false) == AURORA_PRIVACY_INVALID);
    assert(!strcmp(aurora_privacy_appearance_action(true), "reset"));
    assert(!strcmp(aurora_privacy_appearance_action(false), "save"));
    assert(aurora_privacy_save_result(0, "saved", 5) == AURORA_PRIVACY_SAVED);
    assert(aurora_privacy_save_result(0, "saved-live", 10) == AURORA_PRIVACY_SAVED_LIVE);
    assert(aurora_privacy_save_result(204, NULL, 0) == AURORA_PRIVACY_SAVED);
    assert(!aurora_privacy_save_result(204, "x", 1));
    assert(!aurora_privacy_save_result(200, NULL, 0));
    assert(!aurora_privacy_save_result(0, "saved!", 6));
    assert(aurora_gain_parse("gain 0", 6) == 0 && aurora_gain_parse("gain 100", 8) == 100);
    assert(aurora_gain_parse("gain 01", 7) < 0 && aurora_gain_parse("gain 101", 8) < 0);
    assert(aurora_retry_delay_ms(4, false) == 4000 && aurora_retry_delay_ms(4, true) == 0);
}

static void test_adaptive_rate(void) {
    assert(aurora_missing_frames(300, 304) == 3);
    assert(!aurora_missing_frames(300, 300) && !aurora_missing_frames(300, 1));
    assert(aurora_missing_frames(UINT32_MAX - 1, 1) == 2); // UINT32_MAX and 0
    assert(aurora_missing_frames(UINT32_MAX, 0) == 0);
    assert(aurora_frame_loss(3, 60) == 500 && aurora_frame_loss(0, 0) == -1);
    assert(aurora_average_decode_us(2900, 2) == 1450 && aurora_average_decode_us(0, 0) == -1);
    aurora_adaptive_t *state = aurora_adaptive_create();
    assert(state);
    aurora_network_sample_t good = {6000, 14000, 0, 2000, 20, false};
    aurora_network_sample_t delayed = good;
    delayed.rttMs = 120;
    assert(!aurora_adaptive_suggest(state, 0, good, 18000, 15000, 18000));
    assert(!aurora_adaptive_suggest(state, 1000, delayed, 18000, 15000, 18000));
    assert(aurora_adaptive_suggest(state, 2000, delayed, 18000, 15000, 18000) == 14400);
    aurora_adaptive_reset(state);
    assert(!aurora_adaptive_suggest(state, 0, delayed, 18000, 15000, 18000));
    assert(!aurora_adaptive_suggest(state, 1000, delayed, 18000, 15000, 18000));
    aurora_adaptive_destroy(state);
}

static void test_display_inventory(void) {
    const uint32_t ids[] = {42, UINT32_MAX};
    const uint32_t duplicate[] = {42, 42};
    assert(aurora_display_ids_valid(ids, 2));
    assert(!aurora_display_ids_valid(duplicate, 2));
    assert(!aurora_display_ids_valid(ids, 0));
    assert(!aurora_display_ids_valid(ids, 33));
    assert(aurora_display_observe(17, 42, 17, 99, 0, false, false, false) == AURORA_DISPLAY_WAIT);
    assert(aurora_display_observe(17, 42, 17, 99, 99, true, false, false) == AURORA_DISPLAY_PRESENT);
    assert(aurora_display_observe(17, 42, 17, 99, 99, true, true, false) == AURORA_DISPLAY_WAIT);
    assert(aurora_display_observe(17, 42, 17, 98, 99, true, false, false) == AURORA_DISPLAY_CONFLICT);
    assert(aurora_display_observe(17, 42, 18, 99, 0, true, false, false) == AURORA_DISPLAY_CONFLICT);
    assert(aurora_display_observe(17, 17, 0, 0, 99, false, true, true) == AURORA_DISPLAY_APPLIED);
    assert(aurora_display_observe(17, 42, 0, 0, 0, false, false, false) == AURORA_DISPLAY_REJECTED);
    assert(!aurora_display_change_applied(true, 17, true, true, false, true));
    assert(aurora_display_change_applied(true, 17, true, true, true, true));
    assert(!aurora_display_change_applied(false, 17, false, false, false, false));
    assert(aurora_display_change_applied(false, 17, true, false, false, false));

    aurora_display_flow_t flow = {AURORA_SELECT, 42, 17, 0, false, 0};
    aurora_display_update_t update = {17, 42, 10, 0, true, false, false, false, false, false};
    assert(aurora_display_advance(&flow, update).present);
    assert(!aurora_display_advance(&flow, update).present);
    update = (aurora_display_update_t){.active=42, .settled=true, .can_retire=true};
    aurora_display_step_t step = aurora_display_advance(&flow, update);
    assert(step.remove && step.busy && flow.target == 17 && !step.delay_ms);
    update.present = true;
    step = aurora_display_advance(&flow, update);
    assert(!step.remove && step.busy);
    update.present = false;
    step = aurora_display_advance(&flow, update);
    assert(!step.failed && !step.busy && !step.remove);
    flow = (aurora_display_flow_t){.operation=AURORA_SELECT, .target=42, .retiring=17};
    update.can_retire = false;
    step = aurora_display_advance(&flow, update);
    assert(step.failed && !step.remove);
    flow = (aurora_display_flow_t){.operation=AURORA_CREATE};
    update = (aurora_display_update_t){.affected=8};
    for (int n = 0; n < 24; ++n) assert(aurora_display_advance(&flow, update).busy);
    assert(aurora_display_advance(&flow, update).failed);
    assert(!aurora_display_advance(&flow, update).failed);
    aurora_display_query_t q;
    assert(aurora_display_query_build("create", UINT32_MAX, 0, 0, 0, &q));
    assert(!strcmp(q.path, "aurora-session-displays-v2"));
    assert(!strcmp(q.query, "operation=create&request=4294967295"));
    assert(!strcmp(q.legacy_query, "operation=create"));
    assert(!aurora_display_query_build("remove", 0, 0, 0, 0, &q));
    assert(!aurora_display_query_build("cadence", 42, 1921, 1200, 120, &q));
    assert(!aurora_display_query_build("cadence", 42, 1920, 1200, 241, &q));
    assert(aurora_display_query_build("cadence", 42, 1920, 1200, 120, &q));
    assert(!strcmp(q.query, "operation=cadence&id=42&width=1920&height=1200&fps=120"));
    assert(!*q.legacy_query);
    assert(aurora_cadence_followup(120, 120, false) == AURORA_FPS_CONFIRMED);
    assert(aurora_cadence_followup(120, 60, true) == AURORA_FPS_REQUEST);
    assert(aurora_cadence_followup(120, 60, false) == AURORA_FPS_DISCARD);
    assert(aurora_cadence_followup(0, 0, true) == AURORA_FPS_DISCARD);
    aurora_format_change_t change = {1920, 1200, 1920, 1200, true, true, 0, "ok"};
    flow = (aurora_display_flow_t){.operation=AURORA_SELECT, .target=42, .fps=120};
    update = (aurora_display_update_t){.active=42, .affected=42, .settled=true, .video_fps=120};
    assert(aurora_display_switch_observe(&flow, update, &change) == AURORA_DISPLAY_UNSUPPORTED);
    update.pending = 42;
    update.generation = 9;
    update.has_frame = true;
    assert(aurora_display_switch_observe(&flow, update, &change) == AURORA_DISPLAY_PRESENT);
    flow.armed = true;
    update.pending = 0;
    update.video_fps = 60;
    assert(aurora_display_switch_observe(&flow, update, &change) == AURORA_DISPLAY_APPLIED);
    change.resizing = false;
    assert(aurora_display_switch_observe(&flow, update, &change) == AURORA_DISPLAY_REJECTED);
    update.generation = 10;
    assert(aurora_display_switch_observe(&flow, update, &change) == AURORA_DISPLAY_CONFLICT);
    assert(aurora_display_query_build("configure", 42, 1728, 1080, 60, &q));
    assert(!strcmp(q.query, "operation=configure&id=42&width=1728&height=1080&fps=60"));
    aurora_display_flow_t resize = {.operation=AURORA_RESIZE, .target=42, .fps=60};
    flow = resize;
    update = (aurora_display_update_t){0};
    assert(aurora_resize_advance(&flow, update, 1728, 1080, 0, 0, 0).busy);
    update = (aurora_display_update_t){.active=42, .pending=42, .generation=7, .has_frame=true, .video_fps=60};
    assert(aurora_resize_advance(&flow, update, 1728, 1080, 1920, 1200, 0).present);
    assert(flow.armed && flow.generation == 7);
    assert(!aurora_resize_advance(&flow, update, 1728, 1080, 1728, 1080, 0).present);
    aurora_display_flow_t stale = flow;
    update.pending = 0;
    update.settled = true;
    update.video_fps = 59;
    aurora_display_step_t outcome = aurora_resize_advance(&flow, update, 1728, 1080, 1728, 1080, 0);
    assert(!outcome.busy && !outcome.failed && !outcome.present);
    update.generation = 8;
    assert(aurora_resize_advance(&stale, update, 1728, 1080, 1728, 1080, 0).failed);
    flow = resize;
    update.pending = 41;
    assert(aurora_resize_advance(&flow, update, 1728, 1080, 1728, 1080, 0).failed);
    flow = resize;
    update = (aurora_display_update_t){.active=42};
    assert(aurora_resize_advance(&flow, update, 1728, 1080, 0, 0, 42).failed);
    flow = resize;
    for (int i = 0; i < 52; ++i)
        assert(aurora_resize_advance(&flow, update, 1728, 1080, 0, 0, 0).busy);
    assert(aurora_resize_advance(&flow, update, 1728, 1080, 0, 0, 0).failed);
    assert(!aurora_cadence_available(false,42,42,1920,1200,1920,1200));
    assert(!aurora_cadence_available(true,42,42,1920,1200,1920,1080));
    assert(aurora_cadence_available(true,42,42,1920,1200,1920,1200));
    flow = (aurora_display_flow_t){.operation=AURORA_CADENCE, .target=42, .fps=120};
    update = (aurora_display_update_t){.active=42, .settled=true, .video_fps=60};
    assert(aurora_display_advance(&flow, update).busy);
    update.video_fps = 120;
    step = aurora_display_advance(&flow, update);
    assert(!step.busy && !step.failed && !step.present && flow.operation == AURORA_LIST);
    flow = (aurora_display_flow_t){.operation=AURORA_CADENCE, .target=42, .fps=60};
    for (int n = 0; n < 14; ++n) assert(aurora_display_advance(&flow, update).busy);
    assert(aurora_display_advance(&flow, update).failed);
    flow = (aurora_display_flow_t){.operation=AURORA_CADENCE, .target=17, .fps=120};
    assert(aurora_display_advance(&flow, update).failed);
}

static void test_video_size(void) {
    aurora_video_size_t size = aurora_video_size_for_height(1920, 1200, 720);
    assert(size.width == 1152 && size.height == 720);
    size = aurora_video_size_for_height(3440, 1440, 1080);
    assert(size.width == 2580 && size.height == 1080);
    size = aurora_video_size_for_height(1080, 1920, 1440);
    assert(size.width == 810 && size.height == 1440);
    assert(!aurora_video_size_for_height(1920, 0, 1080).width);
}

static void test_viewport_desktop_parity(void) {
    const int sources[][2] = {{1920,1080}, {1080,1920}, {3440,1440}, {7680,2160}, {1024,768}};
    for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); ++i) {
        const int sw = sources[i][0], sh = sources[i][1];
        for (int w = 1; w <= 4096; w += 37) {
            for (int h = 1; h <= 2160; h += 31) {
                // Original StreamUtils::scaleSourceToDestinationSurface.
                int dh = (int)ceilf((float)w * sh / sw);
                int dw = (int)ceilf((float)h * sw / sh);
                if (dh > h) dh = h;
                else dw = w;
                aurora_viewport_t vp = aurora_viewport_compute(w, h, sw, sh, 1, 0, 0);
                assert(vp.width == dw && vp.height == dh);
                assert(vp.x == (w - dw) / 2 && vp.y == (h - dh) / 2);
                aurora_video_pointer_t edge = aurora_video_pointer_map(vp, vp.x + dw, vp.y);
                assert(edge.inside_video && edge.x == dw && edge.u == 1 && edge.v == 0);
                edge = aurora_video_pointer_map(vp, vp.x - 1, vp.y + dh + 1);
                assert(!edge.inside_video && edge.x == 0 && edge.y == dh && edge.u == 0 && edge.v == 1);
            }
        }
    }
    aurora_viewport_t vp = aurora_viewport_compute(1001, 800, 1920, 1080, 2, 9999, -9999);
    assert(vp.x == 0 && vp.y == -328 && vp.width == 2002 && vp.height == 1128);
    aurora_video_pointer_t p = aurora_video_pointer_map(vp, 500.5f, 236);
    assert(p.inside_video && p.u == 0.25f && p.v == 0.5f);
    vp = aurora_viewport_compute(0, 800, 1920, 1080, 1, 0, 0);
    assert(!vp.width && !aurora_video_pointer_map(vp, 0, 0).inside_video);
}

static void test_presence_catalog(void) {
    assert(aurora_presence_identity(0, 0, 9) == 9);
    assert(aurora_presence_identity(0, 2, 9) == 2);
    assert(aurora_presence_identity(1, 2, 9) == 0);
    const aurora_presence_candidate items[] = {
        {1, 0, false, true, false},  /* first LAN address */
        {1, 4, false, true, true},   /* reachable server wins */
        {1, 4, false, true, true},   /* equal rank preserves order */
        {1, 5, true, true, true},    /* conflicting server cannot consume LAN */
        {1, 4, true, false, false},  /* cached peer joins live LAN */
        {1, 4, true, true, false},   /* cannot reuse consumed LAN */
        {2, 7, false, false, false}, /* failed saved address */
        {2, 7, true, false, true},   /* successful mesh probe */
        {3, 8, true, false, false},  /* offline */
        {0, 9, true, true, true},    /* no known identity */
        {4, 0, false, true, false},  /* LAN announcement only */
    };
    aurora_presence_row rows[11];
    assert(aurora_presence_merge(NULL, 0, true, NULL) == 0);
    assert(aurora_presence_merge(items, 11, false, rows) == 6);
    assert(rows[0].mesh == 3 && rows[0].lan == -1);
    assert(rows[1].primary == 1 && rows[1].mesh == 4 && rows[1].can_stream);
    assert(rows[2].lan == -1 && rows[2].online && !rows[2].can_stream);
    assert(rows[3].primary == 7 && rows[3].lan == -1 && rows[3].online);
    assert(rows[4].primary == 8 && !rows[4].online && !rows[4].can_stream);
    assert(rows[5].primary == 10 && rows[5].online && !rows[5].can_stream);
    assert(aurora_presence_merge(items, 11, true, rows) == 5);
    assert(rows[1].primary == 1 && rows[1].mesh == 4);

    aurora_presence_candidate catalog[] = {
        {1, 4, true, false, false}, {1, 0, true, false, false},
        {2, 4, true, false, false}, {1, 5, true, true, true},
        {0, 0, true, false, false}, {0, 7, true, false, false}
    };
    int32_t indices[6];
    assert(aurora_presence_forget(catalog, 6, 0, indices) == 3);
    assert(indices[0] == 0 && indices[1] == 1 && indices[2] == 2);
    assert(!aurora_presence_forget(catalog, 6, 3, indices));
    assert(!aurora_presence_forget(catalog, 6, 4, indices));
    assert(!aurora_presence_forget(catalog, 6, 6, indices));
    assert(aurora_presence_forget(catalog, 6, 5, indices) == 1 && indices[0] == 5);
    catalog[1].live = true;
    assert(!aurora_presence_forget(catalog, 6, 0, indices));
    catalog[1].live = false;
    catalog[2].stream = true;
    assert(!aurora_presence_forget(catalog, 6, 0, indices));
}

static void test_route_planning(void) {
    assert(!strcmp(aurora_tailnet_path_label(AURORA_PATH_DIRECT), u8"Tailscale \u00b7 P2P"));
    assert(!strcmp(aurora_tailnet_path_label(AURORA_PATH_DERP), u8"Tailscale \u00b7 DERP"));
    assert(!strcmp(aurora_tailnet_path_label(AURORA_PATH_PEER_RELAY), u8"Tailscale \u00b7 Peer Relay"));
    assert(!strcmp(aurora_tailnet_path_label(AURORA_PATH_UNKNOWN), "Tailscale"));
    aurora_path_history_t history = {0};
    assert(aurora_path_observe(&history, "derp", 4, 0, 10));
    assert(aurora_path_observe(&history, "direct", 6, 3000, 3500));
    assert(!aurora_path_observe(&history, "derp", 4, 100, 3600));
    assert(history.current == AURORA_PATH_DIRECT && history.first == AURORA_PATH_DERP);
    assert(!aurora_path_observe(&history, "direct", 6, 6000, 6400));
    assert(history.stable == AURORA_PATH_DIRECT && aurora_path_expire(&history, 14400));
    assert(history.current == AURORA_PATH_UNKNOWN);
    aurora_receive_window_t window = {0};
    aurora_receive_rates_t rates;
    for (int i = 0; i < 60; ++i) aurora_receive_frame(&window, i * 1001 / 60, 25025);
    assert(!aurora_receive_read(&window, 999, &rates));
    aurora_receive_frame(&window, 1001, 50000);
    assert(aurora_receive_read(&window, 1001, &rates));
    assert(rates.fpsHundredths == 5994 && rates.receivedKbps == 12000);
    aurora_receive_frame(&window, 2001, 100);
    assert(aurora_receive_read(&window, 2001, &rates));
    assert(rates.fpsHundredths == 100 && rates.receivedKbps == 400);
    assert(!aurora_receive_read(&window, 5001, &rates));
    aurora_receive_frame(&window, 5001, 200);
    assert(!aurora_receive_read(&window, 5001, &rates));
    aurora_connection_report_t sent = {1920, 1200, 2, {5994, 12300, 12, -1, 24, true}}, received;
    char line[AURORA_CONNECTION_REPORT_LIMIT + 1];
    const size_t length = aurora_connection_write(line, sizeof(line), &sent);
    assert(length && !strcmp(line, "aurora-connection/1,1920,1200,2,5994,12300,12,-1,24,1"));
    assert(aurora_connection_parse(line, length, &received));
    assert(received.height == 1200 && received.network.poor && received.network.decodeUs == -1);
    assert(!aurora_connection_parse(line, length - 1, &received));
    assert(!aurora_connection_parse(line, length + 1, &received));
    assert(!aurora_connection_write(line, 8, &sent));
    assert(!aurora_route_ipv6_egress(NULL));
    assert(!aurora_route_ipv6_egress("invalid"));
    assert(!aurora_route_ipv6_egress("[::1]"));
    assert(!aurora_route_ipv6_egress("fe80::1"));
    assert(!aurora_route_ipv6_egress("fd00::1"));
    assert(!aurora_route_ipv6_egress("::ffff:192.0.2.1"));
    aurora_route_plan_t plan = aurora_route_plan_build(AURORA_ROUTE_LAN, true, true, 0, false);
    assert(plan.enabled && plan.try_tailnet && plan.try_public && plan.delay_ms == 30000);
    plan = aurora_route_plan_build(AURORA_ROUTE_TAILNET, true, true, 0, false);
    assert(plan.discover_lan && plan.try_public && !plan.try_tailnet);
    plan = aurora_route_plan_build(AURORA_ROUTE_PUBLIC_V6, true, false, 0, false);
    assert(plan.discover_lan && plan.try_tailnet && !plan.try_public);
    plan = aurora_route_plan_build(AURORA_ROUTE_LAN, true, true, 12000, true);
    assert(plan.discover_lan && plan.try_tailnet && plan.try_public && !plan.delay_ms);
    assert(aurora_route_transport_lost(-105));
    assert(!aurora_route_transport_lost(0) && !aurora_route_transport_lost(-104));
    assert(!aurora_route_check_flags(1, true, true, false, 29999, false, false));
    assert(aurora_route_check_flags(1, true, true, false, 30000, false, false) == (2 | 4));
    assert(aurora_route_check_flags(2, true, true, true, 0, false, false) == (1 | 4));
    assert(!aurora_route_check_flags(2, true, true, false, 29999, false, true));
    assert(aurora_route_check_flags(2, true, true, true, 100, false, true) == (1 | 4));
    assert(aurora_route_check_flags(1, false, false, true, 0, false, true) == AURORA_CHECK_LAN);
    assert(!aurora_route_check_flags(1, false, false, false, 30000, false, false));
    assert(!aurora_route_check_flags(0, true, true, true, 0, false, true));
    assert(aurora_route_check_flags(2, true, true, false, 30000, false, true) == (1 | 4));
    assert(aurora_route_check_flags(3, true, false, false, 30000, false, false) == (1 | 2));
    assert(aurora_route_check_flags(3, true, false, false, 0, true, true) == (1 | 2));
    const int32_t samples[] = {2, 105, 101, 100, 1, 11, 12, 10, 3, 1, 2, 3};
    assert(aurora_route_measure(samples + 1).medianMilliseconds == 101);
    assert(aurora_route_pick(samples, 3, false) == -2);
    assert(aurora_route_pick(samples + 4, 1, false) == -1);
    assert(aurora_route_pick(samples + 4, 2, false) == -1);
    assert(aurora_route_pick(samples + 4, 2, true) == 1);
    const int32_t two[] = {2, 40, 50, 45, 3, 1, -1, 6};
    assert(aurora_route_measure(two + 5).medianMilliseconds == 3);
    assert(!aurora_route_pick(two, 2, false));
    assert(aurora_route_pick(two, 2, true) == 1);
    const int32_t none[] = {1, 2, 1, 2, 3, -1, 1, -1};
    assert(!aurora_route_pick(none, 2, true));
    aurora_route_survey_t survey = {.current = {3, 140}};
    assert(aurora_route_consider(&survey, (aurora_route_quality_t){3, 90}, false).prefer);
    assert(!aurora_route_consider(&survey, (aurora_route_quality_t){3, 86}, false).prefer);
    assert(survey.best.medianMilliseconds == 90);
    assert(aurora_route_consider(&survey, (aurora_route_quality_t){3, 40}, true).stop_comparison);
    assert(survey.best.medianMilliseconds == 40);
}

static void test_live_rate_confirmation(void) {
    const char session[] = "123456789abcdef0123456789abcdef0";
    char query[AURORA_BITRATE_QUERY_BYTES], reply_line[AURORA_BITRATE_MAX_REPLY_BYTES + 1];
    aurora_bitrate_request_t command;
    size_t n = aurora_wire_bitrate_query(session, 25000, 42, query, sizeof(query));
    assert(aurora_bitrate_request_parse(query, n, &command) && command.kbps == 25000);
    assert(command.revision == 42 && !memcmp(command.session, session, 32));
    assert(!aurora_bitrate_request_parse(query, n + 1, &command));
    assert(aurora_bitrate_request_parse("action=status", 13, &command) && !command.session);
    n = aurora_bitrate_reply_format(reply_line, sizeof(reply_line), true, session, 25000, 22000, 150000, 43);
    assert(aurora_wire_bitrate_reply(true, session, 25000, 42, reply_line, n, NULL) == AURORA_BITRATE_OK_APPLIED);
    assert(!aurora_bitrate_reply_format(reply_line, 6, true, session, 25000, 22000, 150000, 43));
    aurora_rate_flow_t flow = {0};
    aurora_rate_reply_t reply = {.status=AURORA_BITRATE_OK_STATUS, .actual=22000, .revision=5};
    aurora_rate_step_t step = aurora_rate_advance(&flow, reply);
    assert(step.accept && flow.ceiling_kbps == 22000 && flow.reported);
    reply.had_rate = true;
    reply.same_session = true;
    reply.target = 15000;
    reply.previous_revision = 5;
    reply.automatic = true;
    step = aurora_rate_advance(&flow, reply);
    assert(!step.accept && step.poll_ms == 350 && !step.refresh);
    reply.actual = 15000;
    reply.revision = 6;
    step = aurora_rate_advance(&flow, reply);
    assert(step.applied && step.accept && flow.ceiling_kbps == 22000 && !flow.retries);
    reply.automatic = false;
    reply.target = reply.actual = 10000;
    reply.previous_revision = 6;
    reply.revision = 7;
    reply.same_session = false;
    step = aurora_rate_advance(&flow, reply);
    assert(!step.accept && !step.applied && step.refresh);
    reply.same_session = true;
    assert(aurora_rate_advance(&flow, reply).applied && flow.ceiling_kbps == 10000);
    reply = (aurora_rate_reply_t){.status=AURORA_BITRATE_UNSUPPORTED};
    assert(!aurora_rate_advance(&flow, reply).clear);
    assert(aurora_rate_advance(&flow, reply).clear);
}

static void test_video_profiles(void) {
    // Exhaust all end-to-end capability subsets, including profiles omitted by
    // a decoder even though the remote encoder advertises them.
    const uint32_t modes[] = { AURORA_VF_H264_MAIN, AURORA_VF_H264_HIGH8_444,
        AURORA_VF_H265_MAIN, AURORA_VF_H265_MAIN10, AURORA_VF_H265_REXT8_444, AURORA_VF_H265_REXT10_444,
        AURORA_VF_AV1_MAIN8, AURORA_VF_AV1_MAIN10, AURORA_VF_AV1_HIGH8_444, AURORA_VF_AV1_HIGH10_444 };
    for (unsigned subset = 0; subset < 1024; ++subset) {
        uint32_t available = 0;
        for (int bit = 0; bit < 10; ++bit)
            if (subset & (1u << bit)) available |= modes[bit];
        for (int request = 0; request < 8; ++request) {
            const bool hdr = (request & 1) != 0, full = (request & 2) != 0, hdr_last = (request & 4) != 0;
            const uint32_t exact = available & (hdr ? AURORA_VF_HDR : ~AURORA_VF_HDR) &
                                   (full ? AURORA_VF_444 : ~AURORA_VF_444);
            uint32_t expected = exact;
            if (!exact && hdr && full)
                expected = available & (hdr_last ? AURORA_VF_HDR : AURORA_VF_444);
            for (int prior = -1; prior < 10; ++prior) {
                uint32_t current = prior < 0 ? 0 : modes[prior];
                uint32_t picked = aurora_video_pick_format(available, current, hdr, full ? 444 : 420, hdr_last);
                assert(expected ? (picked && !(picked & (picked - 1)) && (picked & expected)) : !picked);
                if (expected & current) assert(picked == current);
            }
        }
    }
    const uint32_t a = AURORA_VF_AV1_MAIN8, b = AURORA_VF_H265_REXT8_444;
    const uint32_t c = AURORA_VF_AV1_MAIN10, d = AURORA_VF_H265_REXT10_444;
    assert(aurora_video_formats_for_server(0x7f0301) == AURORA_VF_ALL);
    assert(aurora_video_formats_for_server(0x080000) == b);
    assert(!aurora_video_format_codec(3) && !aurora_video_base_format(3));
    assert(!aurora_video_format_chroma(3) && !aurora_video_format_hdr(3));
    assert(aurora_video_pick_format(a|b, a, false, 444, false) == b);
    assert(aurora_video_pick_format(a|b|c, a, true, 444, true) == c);
    assert(aurora_video_pick_format(a|b|c, c, true, 444, false) == b);
    assert(aurora_video_pick_format(a|b|c|d, c, true, 444, false) == d);
    assert(aurora_video_pick_format(a|b|c|d, b, true, 444, true) == d);
    assert(aurora_video_pick_format(a|b|c|d, d, false, 444, true) == b);
    assert(aurora_video_pick_format(a|b|c|d, d, true, 420, false) == c);
    assert(aurora_video_pick_format(a|AURORA_VF_H265_MAIN, AURORA_VF_H265_MAIN, false, 420, false) == AURORA_VF_H265_MAIN);
    assert(!aurora_video_pick_format(a, a, true, 444, true));
    assert(!aurora_video_pick_format(a, a, false, 444, false));
    assert(!aurora_video_pick_format(a, a, false, 422, false));
    assert(!aurora_video_pick_format(0x80000000u, a, false, 420, true));
    const aurora_video_plan_t plan = aurora_video_plan_build(AURORA_CODEC_AUTO, 0x90101, true, true, false, true);
    assert(plan.codec == AURORA_CODEC_HEVC && plan.yuv444 && plan.formats == AURORA_VF_H265_MAIN);
    for (uint32_t f = 1; f <= 0x10000; f <<= 1) {
        aurora_display_query_t q;
        const int chroma = aurora_video_format_chroma(f);
        const bool valid = (f & AURORA_VF_ALL) != 0;
        assert(aurora_display_query_build_format("configure", UINT32_MAX, 7680, 4320, 240, chroma, f, &q) == valid);
        if (!valid) continue;
        assert(aurora_video_pick_format(f, 0, aurora_video_format_hdr(f), chroma, false) == f);
        aurora_display_command_t cmd;
        assert(aurora_display_query_parse(q.query, strlen(q.query), &cmd) && cmd.format == f && cmd.chroma == (uint32_t)chroma);
        assert(!aurora_display_query_build_format("configure", 1, 1920, 1080, 60, chroma == 420 ? 444 : 420, f, &q));
        assert(!aurora_display_query_build_format("cadence", 1, 1920, 1080, 60, 0, f, &q));
    }
    aurora_display_command_t cmd;
    const char *bad[] = {"operation=configure&id=42&width=1920&height=1080&fps=60&format=1&format=4",
        "operation=configure&id=1&width=1920&height=1080&fps=60&format=5",
        "operation=configure&id=1&width=1920&height=1080&fps=60&format=0",
        "operation=list&format=1","operation=select&id=42&format=4"};
    for (size_t i = 0; i < sizeof(bad)/sizeof(*bad); ++i)
        assert(!aurora_display_query_parse(bad[i], strlen(bad[i]), &cmd));
}

static void test_video_negotiation(void) {
    const uint32_t all = 0x7f0301;
    aurora_video_plan_t p = aurora_video_plan_build(AURORA_CODEC_AUTO, all, true, true, true, true);
    assert(p.codec == AURORA_CODEC_HEVC && p.formats == AURORA_VF_H265_MAIN10 && p.hdr && p.yuv444);
    p = aurora_video_plan_build(AURORA_CODEC_AUTO, all, false, true, false, false);
    assert(p.codec == AURORA_CODEC_HEVC && p.formats == 0x101);
    p = aurora_video_plan_build(AURORA_CODEC_AUTO, 0x101, true, true, false, false);
    assert(p.codec == AURORA_CODEC_HEVC && p.formats == 0x101);
    p = aurora_video_plan_build(AURORA_CODEC_AUTO, 0x10301, true, true, true, false);
    assert(p.codec == AURORA_CODEC_HEVC && p.formats == 0x301 && p.hdr);
    p = aurora_video_plan_build(AURORA_CODEC_AV1, all, true, true, true, false);
    assert(p.codec == AURORA_CODEC_AV1 && p.formats == 0x3301 && p.hdr && !p.yuv444);
    p = aurora_video_plan_build(AURORA_CODEC_AV1, all, false, true, true, false);
    assert(p.codec == AURORA_CODEC_HEVC && p.formats == 0x301 && !p.yuv444);
    p = aurora_video_plan_build(AURORA_CODEC_AV1, 0xC0101, true, true, true, true);
    assert(p.codec == AURORA_CODEC_HEVC && !p.hdr && p.yuv444 && p.formats == AURORA_VF_H265_MAIN);
    p = aurora_video_plan_build(AURORA_CODEC_AV1, 0x10301, true, true, true, true);
    // HEVC Main10 can preserve HDR even if the old preferred AV1 path cannot.
    assert(p.formats == 0x301 && p.codec == AURORA_CODEC_HEVC && p.hdr && !p.yuv444);
    p = aurora_video_plan_build(AURORA_CODEC_H264, all, true, true, true, true);
    assert(p.formats == 1 && !p.hdr && p.yuv444);
    assert(aurora_video_plan_build(0, 0, true, true, true, true).formats == 1);
    assert(aurora_video_plan_build(0, all, true, false, true, true).formats == AURORA_VF_AV1_MAIN10);
    assert(aurora_video_plan_build(0, all, false, false, false, false).formats == 1);
    assert(aurora_video_offer(AURORA_CODEC_AUTO, false, true, true) == 0x1101);
    assert(aurora_video_features(0x40001) == AURORA_HOST_444);
    assert(aurora_video_matching_hdr(0x301, 0x20101) == 0);
    assert(aurora_video_matching_hdr(0x3301, 0x20101) == 0x2000);
    assert(aurora_video_profile_size(0, 0, 720).width == 1280);
    assert(aurora_video_profile_size(8192, 8192, 0).height == 1080);
    assert(!aurora_video_preset("1080p").width);
    assert(aurora_video_preset("2560x1440").height == 1440);
    assert(aurora_video_capture(1921, 1081, 0).width == 1920);
    assert(aurora_video_capture(3440, 1440, 1080).width == 2580);
    assert(!aurora_video_capture(8192, 8192, 720).width);
    char fields[256];
    assert(aurora_video_launch_fields(fields, sizeof(fields), 1920, 1080, 120, true, false, -1));
    assert(strcmp(fields, "&mode=1920x1080x0") == 0);
    assert(aurora_video_launch_fields(fields, sizeof(fields), 1920, 1080, 120, false, true, 1));
    assert(strstr(fields, "&mode=1920x1080x120&hdrMode=1&") && strstr(fields, "&chromaSamplingType=1"));
    assert(!aurora_video_launch_fields(fields, 4, 1920, 1080, 60, false, false, 0));
}

static void test_topology(void) {
    aurora_topology_t state = {0};
    aurora_output_t rows[] = {{1,1920,1080,false,true,true}, {2,1920,1200,false,false,false}};
    aurora_display_inventory_t inventory = {.selected=1, .can_select=true, .can_configure=true, .can_set_fps=true};
    aurora_display_capabilities_t caps = aurora_display_capabilities(inventory, rows, 2);
    assert(caps.valid && caps.can_set_fps && caps.active == 1);
    inventory.selected = 2;
    caps = aurora_display_capabilities(inventory, rows, 2);
    assert(caps.valid && !caps.active && !caps.can_configure && !caps.can_set_fps);
    inventory.has_pending = true;
    inventory.pending = 1;
    caps = aurora_display_capabilities(inventory, rows, 2);
    assert(caps.valid && caps.unconfirmed && !caps.can_select);
    inventory.generation = 5;
    assert(!aurora_display_capabilities(inventory, rows, 2).unconfirmed);
    inventory.invalid_frame = true;
    assert(aurora_display_capabilities(inventory, rows, 2).unconfirmed);
    aurora_topology_begin(&state, 0, true);
    assert(!aurora_topology_observe(&state, 1, true, false, rows, 1).borrowed);
    rows[0].id = 7;
    assert(aurora_topology_observe(&state, 7, true, false, rows, 1).borrowed);
    rows[0].is_virtual = true;
    assert(aurora_topology_observe(&state, 7, true, false, rows, 1).stable);
    aurora_topology_begin(&state, 7, false);
    assert(!aurora_topology_observe(&state, 7, true, false, rows, 1).stable);
    rows[0].id = 1;
    rows[0].is_virtual = false;
    assert(!aurora_topology_observe(&state, 1, true, true, rows, 1).stable);
    assert(!aurora_topology_observe(&state, 1, true, true, rows, 2).stable);
    rows[1].ready = rows[1].selectable = true;
    assert(!aurora_topology_observe(&state, 1, true, true, rows, 2).stable);
    assert(aurora_topology_observe(&state, 1, true, true, rows, 2).stable);
    assert(!aurora_topology_observe(&state, 1, false, true, rows, 2).stable);
    assert(!aurora_topology_observe(&state, 1, true, true, rows, 2).stable);
}

static void test_session_wire(void) {
    const char id[] = "0123456789abcdef0123456789abcdef";
    char line[128];
    aurora_safety_request_t request;
    for (int i = AURORA_SAFETY_LOCK; i <= AURORA_SAFETY_GAIN; ++i) {
        for (int target = 0; target <= (i == AURORA_SAFETY_GAIN ? 100 : 1); ++target) {
            char scratch[16];
            int n = snprintf(line, sizeof(line), "session=%s&action=%s", id, aurora_safety_action(i, target, scratch));
            assert(aurora_safety_request(line, n, &request));
            assert(!memcmp(request.session, id, 32) && request.option == i && request.target == target);
            assert(!aurora_safety_request(line, n + 1, &request));
        }
    }
    const char *bad[] = {"gain-01", "gain-101", "unknown", "mute-on&action=finish", "lock-on "};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i) {
        int n = snprintf(line, sizeof(line), "session=%s&action=%s", id, bad[i]);
        assert(!aurora_safety_request(line, n, &request));
    }
    for (unsigned mask = 0; mask < 128; ++mask) {
        aurora_safety_state_t s = {mask & 1, mask & 2, mask & 4, mask & 8, mask & 16, mask & 32, mask & 64}, parsed;
        size_t n = aurora_safety_encode(line, sizeof(line), &s);
        assert(aurora_safety_parse(line, n, &parsed));
        assert(parsed.muted == s.muted && parsed.restore_audio == s.restore_audio && parsed.lock_on_end == s.lock_on_end);
        assert(parsed.mute_available == s.mute_available && parsed.keep_muted_available == s.keep_muted_available);
        assert(parsed.lock_available == s.lock_available && parsed.starting == s.starting);
    }
    for (int mode = AURORA_PRIVACY_OFF; mode <= AURORA_PRIVACY_STATUS; ++mode) {
        int n = snprintf(line, sizeof(line), "action=%s", aurora_privacy_action(mode));
        assert(aurora_privacy_request(line, n) == mode);
    }
    char style[AURORA_PRIVACY_STYLE_QUERY_SIZE];
    for (int i = 1; i <= AURORA_PRIVACY_PRESET_COUNT; ++i) {
        assert(aurora_privacy_preset_number(aurora_privacy_preset_name(i)) == i);
        int n = aurora_privacy_style_query(i, NULL, style, sizeof(style));
        assert(n == 18 && aurora_privacy_preset_id(style, n) == i);
        assert(!aurora_privacy_cache_query(style, n));
        assert(!aurora_privacy_preset_id(style, n - 1));
    }
    assert(!aurora_privacy_style_query(9, NULL, style, sizeof(style)));
    assert(!aurora_privacy_style_query(1, NULL, style, 8));
    assert(!aurora_privacy_preset_number("mountain-valley"));
    const char *hash = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    int length = aurora_privacy_style_query(0, hash, style, sizeof(style));
    assert(length > 64 && aurora_privacy_cache_query(style, length));
    assert(!aurora_privacy_cache_query(style, length - 1));
    style[length-1] = '&';
    assert(!aurora_privacy_cache_query(style, length));
    int rect[4];
    assert(aurora_privacy_crop(3840, 2160, 1, 0, 0, rect));
    assert(!rect[0] && !rect[1] && rect[2] == 3840 && rect[3] == 2160);
    assert(aurora_privacy_crop(1600, 1200, 1, 0, 0, rect));
    assert(!rect[0] && rect[1] == 150 && rect[2] == 1600 && rect[3] == 900);
    assert(aurora_privacy_crop(1600, 900, 2, .5, -.5, rect));
    assert(rect[0] == 0 && rect[1] == 450 && rect[2] == 800 && rect[3] == 450);
    assert(aurora_privacy_request("action=save", 11) == AURORA_PRIVACY_WRITE_IMAGE);
    assert(aurora_privacy_request("action=reset", 12) == AURORA_PRIVACY_RESET_IMAGE);
    assert(aurora_privacy_request("action=on&action=off", 20) == AURORA_PRIVACY_INVALID);
}

static void test_wallpaper(void) {
    char query[AURORA_WALLPAPER_QUERY_SIZE];
    char digest[65];
    memset(digest, 'A', 64);
    digest[64] = 0;
    assert(aurora_wallpaper_query("", query, sizeof(query)) && !strcmp(query, "revision="));
    assert(aurora_wallpaper_query(digest, query, sizeof(query)) && !strcmp(query + 9, digest));
    assert(!aurora_wallpaper_query(digest, query, sizeof(query) - 1));
    digest[4] = '&';
    assert(!aurora_wallpaper_query(digest, query, sizeof(query)));
    const uint8_t bytes[] = {0xff, 0xd8, 1, 0xff, 0xd9};
    assert(aurora_wallpaper_valid(bytes, sizeof(bytes), 960, 600));
    assert(!aurora_wallpaper_valid(bytes, sizeof(bytes), 961, 500));
    assert(!aurora_wallpaper_valid(bytes, sizeof(bytes) - 1, 960, 600));
    assert(!aurora_wallpaper_valid(bytes, 0, 960, 600));
}

static void test_network_classification(void) {
    assert(aurora_tailnet_state("Running", 7) == AURORA_NODE_CONNECTED);
    assert(aurora_tailnet_state("NeedsMachineAuth", 16) == AURORA_NODE_APPROVAL);
    assert(aurora_tailnet_state("Starting", 8) == aurora_tailnet_state("NoState", 7));
    assert(aurora_tailnet_state("NeedsLogin", 10) == AURORA_NODE_LOGIN);
    assert(aurora_tailnet_state("Running\0x", 9) == AURORA_NODE_UNKNOWN);
    assert(aurora_tailnet_state(NULL, 0) == AURORA_NODE_UNKNOWN);
    const uint8_t ip[] = {100, 64, 0, 1};
    assert(aurora_address_kind(ip, 4) == AURORA_ADDRESS_TAILNET_NODE);
    assert(aurora_address_kind(ip, 3) == AURORA_ADDRESS_OTHER);
    assert(aurora_ipv4_kind(0x64646464) == AURORA_ADDRESS_TAILNET_RESERVED);
    assert(aurora_ipv4_kind(0x64656667) == AURORA_ADDRESS_TAILNET_RESERVED);
    assert(aurora_ipv4_kind(0x7f000001) == AURORA_ADDRESS_OTHER);
    assert(aurora_ipv4_kind(0xc6120001) == AURORA_ADDRESS_OTHER);
    assert(aurora_ipv4_kind(0xc613ffff) == AURORA_ADDRESS_OTHER);
    assert(aurora_ipv4_kind(0xc6140001) == AURORA_ADDRESS_LAN_V4);
    assert(!aurora_lan_broadcast(0xc6120001, 0xffff0000));
    assert(!aurora_lan_contains(0xc6120001, 0xffff0000, 0xc6120002));
    uint8_t v6[16] = {0xfd, 0x7a, 0x11, 0x5c, 0xa1, 0xe0};
    v6[15] = 1;
    assert(aurora_address_kind(v6, 16) == AURORA_ADDRESS_TAILNET_NODE);
    v6[15] = 0x53;
    assert(aurora_address_kind(v6, 16) == AURORA_ADDRESS_TAILNET_RESERVED);
    v6[0] = 0x20;
    assert(aurora_address_kind(v6, 16) == AURORA_ADDRESS_PUBLIC_V6);
    uint8_t benchmark[16] = {0x20, 0x01, 0x00, 0x02};
    assert(aurora_address_kind(benchmark, 16) == AURORA_ADDRESS_OTHER);
    benchmark[5] = 1;
    assert(aurora_address_kind(benchmark, 16) == AURORA_ADDRESS_PUBLIC_V6);
    const uint32_t local = 0xc0a80c41, mask = 0xffffffc0;
    assert(aurora_lan_broadcast(local, mask) == 0xc0a80c7f);
    assert(!aurora_lan_broadcast(0x64400001, mask));
    assert(!aurora_lan_broadcast(local, 0xfffffffe));
    assert(!aurora_lan_broadcast(local, 0xff00ff00));
    assert(aurora_lan_contains(local, mask, 0xc0a80c7e));
    assert(!aurora_lan_contains(local, mask, local));
    assert(!aurora_lan_contains(local, mask, 0xc0a80c40));
    assert(!aurora_lan_contains(local, mask, 0xc0a80c7f));
    assert(!aurora_lan_contains(local, mask, 0xc0a80c81));
}

static void test_launch_reply(void) {
    const char *url = "rtspenc://192.168.1.2:48010";
    aurora_launch_reply_t r = {0};
    aurora_launch_child(&r, "gamesession", "1");
    assert(!aurora_launch_url(&r, "200", false));
    aurora_launch_child(&r, "sessionUrl0", url);
    aurora_launch_child(&r, "AuroraClientCursor", "1");
    assert(r.client_cursor && !strcmp(aurora_launch_url(&r, "200", false), url));
    assert(!aurora_launch_url(&r, "200", true));
    assert(!aurora_launch_url(&r, NULL, false));
    assert(!aurora_launch_url(&r, "", false));
    assert(!aurora_launch_url(&r, "503", false));
    assert(!aurora_launch_url(&r, "200x", false));
    const char *dupes[] = {"gamesession", "resume", "sessionUrl0", "AuroraClientCursor"};
    for (size_t i = 0; i < 4; ++i) {
        aurora_launch_reply_t copy = r;
        aurora_launch_child(&copy, dupes[i], i == 2 ? url : "1");
        assert(!aurora_launch_url(&copy, "200", false));
        assert(!aurora_launch_url(&copy, "200", true));
    }
    aurora_launch_reply_t v6 = {0};
    aurora_launch_child(&v6, "sessionUrl0", "rtspenc://[2001:db8::1]:65535");
    assert(!aurora_launch_url(&v6, "200", true));
    aurora_launch_reply_t failed = v6;
    aurora_launch_child(&failed, "resume", "0");
    assert(!aurora_launch_url(&failed, "200", true));
    aurora_launch_child(&v6, "resume", "1");
    assert(aurora_launch_url(&v6, "200", true));
    assert(!aurora_launch_url(&v6, "200", false));
    const char *batch[] = {
        "rtspenc://192.168.1.2:48010?auroraBatch=1",
        "rtspenc://127.0.0.1:49010?auroraBatch=1",
        "rtspenc://[2001:db8::1]:65535?auroraBatch=1",
        "rtspenc://[fe80::1%12]:1?auroraBatch=1"
    };
    for (size_t i = 0; i < sizeof(batch) / sizeof(*batch); ++i) {
        for (int resume = 0; resume <= 1; ++resume) {
            aurora_launch_reply_t reply = {0};
            aurora_launch_child(&reply, resume ? "resume" : "gamesession", "1");
            aurora_launch_child(&reply, "sessionUrl0", batch[i]);
            const char *actual = aurora_launch_url(&reply, "200", resume);
            assert(actual && !strcmp(actual, batch[i]));
        }
    }
    const char *bad[] = {"", "rtsp://127.0.0.1:48010", "rtspenc://", "rtspenc://1.2.3.4",
        "rtsp://1.2.3.4:1?auroraBatch=1", "rtspenc://1.2.3.4:?auroraBatch=1",
        "rtspenc://1.2.3.4:0?auroraBatch=1", "rtspenc://[::1]:65536?auroraBatch=1",
        "rtspenc://1.2.3.4:1/?auroraBatch=1", "rtspenc://1.2.3.4:1?",
        "rtspenc://1.2.3.4:1?auroraBatch=0", "rtspenc://1.2.3.4:1?auroraBatch=10",
        "rtspenc://1.2.3.4:1?AuroraBatch=1", "rtspenc://1.2.3.4:1?auroraBatch=%31",
        "rtspenc://1.2.3.4:1?auroraBatch=1&auroraBatch=1", "rtspenc://1.2.3.4:1?x=1&auroraBatch=1",
        "rtspenc://[::1]:1?auroraBatch=1#x", "rtspenc://1.2.3.4:1?auroraBatch=1\n",
        "rtspenc://[:::]:1", "rtspenc://::1:1", "rtspenc://1.2.3.4:0", "rtspenc://[::1]:65536",
        "rtspenc://user@1.2.3.4:1", "rtspenc://1.2.3.4:1/path", "rtspenc://1.2.3.4:1\n"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i) {
        aurora_launch_reply_t invalid = {0};
        aurora_launch_child(&invalid, "resume", "1");
        aurora_launch_child(&invalid, "sessionUrl0", bad[i]);
        assert(!aurora_launch_url(&invalid, "200", true));
    }
}

static void test_update_release(void) {
    const int32_t current[] = {0, 8, 0, 0};
    int32_t latest[] = {42, 0, 0, 0};
    assert(aurora_update_release(current, 0, 0, NULL, 0, latest) == AURORA_UPDATE_NO_STABLE);
    assert(aurora_update_release(current, -1, 0, "9.9", 3, latest) == AURORA_UPDATE_NO_STABLE);
    assert(aurora_update_release(current, 0, 1, "bad", 3, latest) == AURORA_UPDATE_NO_STABLE);
    assert(aurora_update_release(current, 0, 0, "", 0, latest) == AURORA_UPDATE_INVALID_TAG);
    assert(aurora_update_release(current, 0, 0, "0.9\0x", 5, latest) == AURORA_UPDATE_INVALID_TAG);
    assert(aurora_update_release(current, 0, 0, "0.\xc2\xa0" "9", 5, latest) == AURORA_UPDATE_INVALID_TAG);
    assert(latest[0] == 42);
    const char tag[] = "\xe3\x80\x80V0.8.0.1\xc2\xa0";
    assert(aurora_update_release(current, 0, 0, tag, sizeof(tag) - 1, latest) == AURORA_UPDATE_AVAILABLE);
    assert(latest[0] == 0 && latest[1] == 8 && latest[2] == 0 && latest[3] == 1);
    assert(aurora_update_release(current, 0, 0, "v0.8", 4, latest) == AURORA_UPDATE_CURRENT);
    assert(latest[3] == 0);
    assert(aurora_update_release(current, 0, 0, "0.7", 3, latest) == AURORA_UPDATE_AHEAD);
}

int main(void) {
    assert(aurora_native_touch_available("windows", true));
    assert(aurora_native_touch_available("Windows", true));
    assert(!aurora_native_touch_available("windows", false));
    assert(!aurora_native_touch_available("macOS", true));
    assert(!aurora_native_touch_available("darwin", true));
    assert(!aurora_native_touch_available(NULL, true));
    test_update_release();
    test_launch_reply();
    test_network_classification();
    assert(aurora_agent_lock_state(false, true) == AURORA_LOCK_UNKNOWN);
    assert(aurora_agent_lock_state(false, false) == AURORA_LOCK_UNKNOWN);
    assert(aurora_agent_lock_state(true, true) == AURORA_LOCK_LOCKED);
    assert(aurora_agent_lock_state(true, false) == AURORA_LOCK_OPEN);
    test_wallpaper();
    test_pairing_and_grant_wire();
    test_bitrate_v2_protocol();
    test_launch_capabilities();
    test_presence_roundtrip_and_dotnet_guid();
    test_session_wire();
    test_topology();
    assert(aurora_default_bitrate(0, 60) == 10000);
    assert(aurora_default_bitrate(720, 30) == 5000);
    assert(aurora_default_bitrate(1080, 60) == 20000);
    assert(aurora_default_bitrate(1080, 120) == 28500);
    assert(aurora_default_bitrate(1440, 144) == 62000);
    assert(aurora_default_bitrate(2160, 240) == 150000);
    test_privacy_session();
    test_safety_decisions();
    test_session_safety();
    test_adaptive_rate();
    test_display_inventory();
    test_video_size();
    test_viewport_desktop_parity();
    test_presence_catalog();
    test_route_planning();
    test_live_rate_confirmation();
    test_video_profiles();
    test_video_negotiation();
    return 0;
}
