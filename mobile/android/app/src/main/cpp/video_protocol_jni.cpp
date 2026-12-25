// SPDX-License-Identifier: GPL-3.0-only
#ifdef _WIN32
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif
#include <jni.h>
#include <algorithm>
#include <string>
#include <vector>
#include "aurora_core.h"
#include "aurora_preferences.h"

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_addressKind(JNIEnv *env, jobject, jbyteArray bytes) {
    const auto size = bytes ? env->GetArrayLength(bytes) : 0;
    if (size != 4 && size != 16) return AURORA_ADDRESS_OTHER;
    uint8_t ip[16];
    env->GetByteArrayRegion(bytes, 0, size, reinterpret_cast<jbyte *>(ip));
    return env->ExceptionCheck() ? AURORA_ADDRESS_OTHER : aurora_address_kind(ip, size);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_RoutePolicy_hasSystemIpv6Route(JNIEnv *env, jobject, jstring literal) {
    if (!literal || env->GetStringLength(literal) > INET6_ADDRSTRLEN + 2) return false;
    const char *text = env->GetStringUTFChars(literal, nullptr);
    if (!text) return false;
    const bool usable = aurora_route_ipv6_egress(text);
    env->ReleaseStringUTFChars(literal, text);
    return usable;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_isPublicIpv6(JNIEnv *env, jobject, jstring literal) {
    if (!literal || env->GetStringLength(literal) >= INET6_ADDRSTRLEN) return false;
    const char *text = env->GetStringUTFChars(literal, nullptr);
    if (!text) return false;
    uint8_t ip[16];
    const bool parsed = inet_pton(AF_INET6, text, ip) == 1;
    env->ReleaseStringUTFChars(literal, text);
    return parsed && aurora_address_kind(ip, sizeof(ip)) == AURORA_ADDRESS_PUBLIC_V6;
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_tailnetState(JNIEnv *env, jobject, jstring state) {
    if (!state || env->GetStringLength(state) > 64) return AURORA_NODE_UNKNOWN;
    const char *text = env->GetStringUTFChars(state, nullptr);
    if (!text) return AURORA_NODE_UNKNOWN;
    const int result = aurora_tailnet_state(text, env->GetStringUTFLength(state));
    env->ReleaseStringUTFChars(state, text);
    return result;
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_lanBroadcast(JNIEnv *, jobject, jint local, jint mask) {
    return static_cast<jint>(aurora_lan_broadcast(local, mask));
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_lanContains(JNIEnv *, jobject, jint local, jint mask, jint peer) {
    return aurora_lan_contains(local, mask, peer);
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_grantScope(
    JNIEnv *env, jobject, jlong owner, jbyteArray network, jbyteArray host, jbyteArray client) {
    const jbyteArray values[] = {network, host, client};
    char fields[3][512];
    jsize lengths[3];
    for (int i = 0; i < 3; ++i) {
        if (!values[i]) return nullptr;
        lengths[i] = env->GetArrayLength(values[i]);
        if (lengths[i] <= 0 || lengths[i] > 512) return nullptr;
        env->GetByteArrayRegion(values[i], 0, lengths[i], reinterpret_cast<jbyte *>(fields[i]));
        if (env->ExceptionCheck()) return nullptr;
    }
    uint8_t scope[AURORA_GRANT_SCOPE_MAX];
    const auto count = aurora_grant_scope(owner, fields[0], lengths[0], fields[1], lengths[1],
                                           fields[2], lengths[2], scope, sizeof(scope));
    if (!count) return nullptr;
    auto result = env->NewByteArray(jsize(count));
    if (result) env->SetByteArrayRegion(result, 0, jsize(count), reinterpret_cast<const jbyte *>(scope));
    return result;
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeBuildClientProofTranscript(
    JNIEnv* env, jobject, jbyteArray challenge96, jbyteArray clientCertSha256
) {
    if (!challenge96 || !clientCertSha256 ||
        env->GetArrayLength(challenge96) != AURORA_CHALLENGE_SIZE ||
        env->GetArrayLength(clientCertSha256) != AURORA_SHA256_SIZE) {
        return nullptr;
    }
    uint8_t chal[AURORA_CHALLENGE_SIZE];
    uint8_t hash[AURORA_SHA256_SIZE];
    env->GetByteArrayRegion(challenge96, 0, AURORA_CHALLENGE_SIZE, reinterpret_cast<jbyte*>(chal));
    env->GetByteArrayRegion(clientCertSha256, 0, AURORA_SHA256_SIZE, reinterpret_cast<jbyte*>(hash));

    uint8_t transcript[AURORA_TRANSCRIPT_SIZE];
    if (env->ExceptionCheck() || !aurora_wire_client_proof(chal, hash, transcript)) {
        return nullptr;
    }
    jbyteArray out = env->NewByteArray(AURORA_TRANSCRIPT_SIZE);
    if (!out) return nullptr;
    env->SetByteArrayRegion(out, 0, AURORA_TRANSCRIPT_SIZE, reinterpret_cast<const jbyte*>(transcript));
    return out;
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_dialProofMessage(JNIEnv *env, jobject, jbyteArray nonce) {
    if (!nonce || env->GetArrayLength(nonce) != AURORA_BRIDGE_KEY_SIZE) return nullptr;
    uint8_t challenge[AURORA_BRIDGE_KEY_SIZE], message[sizeof(AURORA_PAIR_DIAL_DOMAIN) - 1 + AURORA_BRIDGE_KEY_SIZE];
    env->GetByteArrayRegion(nonce, 0, sizeof(challenge), reinterpret_cast<jbyte *>(challenge));
    if (env->ExceptionCheck()) return nullptr;
    const auto n = aurora_pairing_dial_proof_message(challenge, message, sizeof(message));
    auto result = env->NewByteArray(jsize(n));
    if (result) env->SetByteArrayRegion(result, 0, jsize(n), reinterpret_cast<jbyte *>(message));
    return result;
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeEncodePresenceRequest(
    JNIEnv* env, jobject, jbyteArray nonce16
) {
    if (!nonce16 || env->GetArrayLength(nonce16) != AURORA_PRESENCE_NONCE_SIZE) {
        return nullptr;
    }
    uint8_t nonce[AURORA_PRESENCE_NONCE_SIZE];
    env->GetByteArrayRegion(nonce16, 0, AURORA_PRESENCE_NONCE_SIZE, reinterpret_cast<jbyte*>(nonce));

    if (env->ExceptionCheck()) return nullptr;
    uint8_t pkt[AURORA_PRESENCE_PACKET_SIZE];
    if (!aurora_presence_encode_request(nonce, pkt)) {
        return nullptr;
    }
    jbyteArray out = env->NewByteArray(AURORA_PRESENCE_PACKET_SIZE);
    if (!out) return nullptr;
    env->SetByteArrayRegion(out, 0, AURORA_PRESENCE_PACKET_SIZE, reinterpret_cast<const jbyte*>(pkt));
    return out;
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeDecodePresenceReply(
    JNIEnv* env, jobject,
    jbyteArray replyPacket,
    jbyteArray requestPacket,
    jstring localUuidStr,
    jstring fallbackAddress
) {
    if (!replyPacket || !requestPacket) return nullptr;
    jsize rlen = env->GetArrayLength(replyPacket);
    jsize qlen = env->GetArrayLength(requestPacket);
    if (rlen != AURORA_PRESENCE_PACKET_SIZE || qlen != AURORA_PRESENCE_PACKET_SIZE) {
        return nullptr;
    }
    uint8_t reply[AURORA_PRESENCE_PACKET_SIZE];
    uint8_t req[AURORA_PRESENCE_PACKET_SIZE];
    env->GetByteArrayRegion(replyPacket, 0, AURORA_PRESENCE_PACKET_SIZE, reinterpret_cast<jbyte*>(reply));
    env->GetByteArrayRegion(requestPacket, 0, AURORA_PRESENCE_PACKET_SIZE, reinterpret_cast<jbyte*>(req));

    if (env->ExceptionCheck()) return nullptr;
    uint8_t localUuid[16] = {};
    if (localUuidStr) {
        const char* u = env->GetStringUTFChars(localUuidStr, nullptr);
        if (!u) return nullptr;
        if (!aurora_uuid_parse(u, localUuid)) std::fill_n(localUuid, 16, uint8_t{});
        env->ReleaseStringUTFChars(localUuidStr, u);
    }

    const char* fb = fallbackAddress ? env->GetStringUTFChars(fallbackAddress, nullptr) : "";
    if (!fb) return nullptr;
    aurora_presence_info_t info{};
    bool ok = aurora_presence_decode_reply(reply, AURORA_PRESENCE_PACKET_SIZE, req, localUuid, fb, &info);
    if (fallbackAddress) env->ReleaseStringUTFChars(fallbackAddress, fb);
    if (!ok) return nullptr;

    char uuidFormatted[37];
    aurora_uuid_format(info.uuid_rfc4122, uuidFormatted);

    std::string encoded = std::string(uuidFormatted) + "|" +
                          aurora_platform_name(info.platform) + "|" +
                          (info.hosting ? "1" : "0") + "|" +
                          info.wallpaper_revision + "|" +
                          info.name;
    // Device names are standard UTF-8, not JNI modified UTF-8.
    const auto size = static_cast<jsize>(encoded.size());
    auto out = env->NewByteArray(size);
    if (out) env->SetByteArrayRegion(out, 0, size, reinterpret_cast<const jbyte*>(encoded.data()));
    return out;
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_certificatePin(JNIEnv *env, jobject, jstring input) {
    if (!input || env->GetStringLength(input) != AURORA_SHA256_SIZE * 2) return nullptr;
    const char *text = env->GetStringUTFChars(input, nullptr);
    if (!text) return nullptr;
    uint8_t bytes[AURORA_SHA256_SIZE];
    const bool valid = aurora_certificate_pin(text, env->GetStringUTFLength(input), false, bytes);
    env->ReleaseStringUTFChars(input, text);
    if (!valid) return nullptr;
    auto result = env->NewByteArray(sizeof(bytes));
    if (result) env->SetByteArrayRegion(result, 0, sizeof(bytes), reinterpret_cast<jbyte *>(bytes));
    return result;
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_reportedLockState(
    JNIEnv *, jobject, jboolean known, jboolean locked) {
    return aurora_agent_lock_state(known, locked);
}

extern "C" JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeWallpaperLimits(JNIEnv *env, jobject) {
    const jint values[] = {AURORA_WALLPAPER_MAX_BYTES, AURORA_WALLPAPER_MAX_EDGE,
                           AURORA_WALLPAPER_REFRESH_MS, AURORA_WALLPAPER_TIMEOUT_MS};
    auto out = env->NewIntArray(4);
    if (out) env->SetIntArrayRegion(out, 0, 4, values);
    return out;
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_wallpaperQuery(JNIEnv *env, jobject, jstring revision) {
    if (!revision) return nullptr;
    const char *text = env->GetStringUTFChars(revision, nullptr);
    if (!text) return nullptr;
    char query[AURORA_WALLPAPER_QUERY_SIZE];
    const bool valid = aurora_wallpaper_query(text, query, sizeof(query));
    env->ReleaseStringUTFChars(revision, text);
    return valid ? env->NewStringUTF(query) : nullptr;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_wallpaperValid(
    JNIEnv *env, jobject, jbyteArray jpeg, jint width, jint height) {
    if (!jpeg) return false;
    const auto size = env->GetArrayLength(jpeg);
    if (size > AURORA_WALLPAPER_MAX_BYTES) return false;
    auto *data = env->GetByteArrayElements(jpeg, nullptr);
    if (!data) return false;
    const bool valid = aurora_wallpaper_valid(reinterpret_cast<uint8_t *>(data), size, width, height);
    env->ReleaseByteArrayElements(jpeg, data, JNI_ABORT);
    return valid;
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_initialRoute(
    JNIEnv *, jobject, jboolean lan, jboolean tailnet, jint index) {
    return aurora_route_initial(lan, tailnet, index);
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_grantRequest(JNIEnv *env, jobject) {
    uint8_t bytes[AURORA_PAIR_REQUEST_SIZE];
    const auto count = aurora_pairing_request_frame(AURORA_PAIR_REQ_CLIENT_GRANT, bytes, sizeof(bytes));
    if (!count) return nullptr;
    auto result = env->NewByteArray(count);
    if (result) env->SetByteArrayRegion(result, 0, count, reinterpret_cast<const jbyte *>(bytes));
    return result;
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_grantDelayMs(JNIEnv *, jobject, jboolean granted, jlong elapsed) {
    return aurora_grant_delay_ms(granted == JNI_TRUE, elapsed);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_grantTerminal(JNIEnv *, jobject, jint reply) {
    const auto byte = static_cast<uint8_t>(reply);
    if (reply != byte) return JNI_FALSE;
    const auto result = aurora_pairing_parse_grant_reply(&byte, 1);
    return result == AURORA_GRANT_REPLY_REJECTED || result == AURORA_GRANT_REPLY_UNSUPPORTED;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_grantAccepted(JNIEnv *, jobject, jint reply) {
    const uint8_t byte = static_cast<uint8_t>(reply);
    return reply == byte && aurora_pairing_parse_grant_reply(&byte, 1) == AURORA_GRANT_REPLY_ACCEPTED;
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_grantProof(
    JNIEnv *env, jobject, jbyteArray cert, jbyteArray signature) {
    if (!cert || !signature) return nullptr;
    const jsize n = env->GetArrayLength(cert), m = env->GetArrayLength(signature);
    if (n > AURORA_MAX_CERT_BYTES || m > AURORA_MAX_SIG_BYTES) return nullptr;
    uint8_t der[AURORA_MAX_CERT_BYTES], sig[AURORA_MAX_SIG_BYTES], out[4 + sizeof(der) + sizeof(sig)];
    env->GetByteArrayRegion(cert, 0, n, reinterpret_cast<jbyte *>(der));
    if (env->ExceptionCheck()) return nullptr;
    env->GetByteArrayRegion(signature, 0, m, reinterpret_cast<jbyte *>(sig));
    if (env->ExceptionCheck()) return nullptr;
    const auto count = aurora_pairing_encode_grant_proof(der, n, sig, m, out, sizeof(out));
    if (!count) return nullptr;
    auto result = env->NewByteArray(count);
    if (result) env->SetByteArrayRegion(result, 0, count, reinterpret_cast<const jbyte *>(out));
    return result;
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_grantAddresses(
    JNIEnv *env, jobject, jbyteArray frame) {
    if (!frame || env->GetArrayLength(frame) != AURORA_GRANT_CHALLENGE_SIZE) return nullptr;
    uint8_t bytes[AURORA_GRANT_CHALLENGE_SIZE];
    env->GetByteArrayRegion(frame, 0, sizeof(bytes), reinterpret_cast<jbyte *>(bytes));
    aurora_grant_challenge_t grant{};
    if (env->ExceptionCheck() || !aurora_pairing_parse_grant_challenge(bytes, sizeof(bytes), &grant)) return nullptr;
    const jsize size = grant.routes.ipv6_count * 16;
    auto result = env->NewByteArray(size);
    if (result && size) env->SetByteArrayRegion(result, 0, size, reinterpret_cast<const jbyte *>(grant.routes.public_ipv6));
    return result;
}

// Process-lifetime settings snapshot. Choices follow the fixed columns.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_streamPreferences(JNIEnv *env, jobject) {
    std::vector<std::string> rows;
    for (size_t i = 0; const auto *s = aurora_preference_at(i); ++i) {
        std::string row = std::string(s->key) + "\t" + std::to_string(s->scope) +
            (s->launch_option ? "\t1\t" : "\t0\t") + (s->default_value ? s->default_value : "") +
            "\t" + std::to_string(s->minimum) + "\t" + std::to_string(s->maximum);
        for (size_t j = 0; j < s->choice_count; ++j) row.append("\t").append(s->choices[j]);
        rows.push_back(row);
    }
    // A blank row separates the specs from computed resolution / fps / kbps triples.
    rows.emplace_back();
    const auto *sizes = aurora_preference_find("resolution");
    const auto *rates = aurora_preference_find("fps");
    for (size_t i = 0; i < sizes->choice_count; ++i) {
        for (size_t j = 0; j < rates->choice_count; ++j) {
            const auto kbps = aurora_preference_default_kbps(sizes->choices[i], rates->choices[j]);
            rows.push_back(std::string(sizes->choices[i]) + "\t" + rates->choices[j] + "\t" + std::to_string(kbps));
        }
    }
    auto cls = env->FindClass("java/lang/String");
    if (!cls) return nullptr;
    auto result = env->NewObjectArray(jsize(rows.size()), cls, nullptr);
    if (!result) return nullptr;
    for (jsize i = 0; i < jsize(rows.size()); ++i) {
        auto value = env->NewStringUTF(rows[i].c_str());
        if (!value) return nullptr;
        env->SetObjectArrayElement(result, i, value);
        env->DeleteLocalRef(value);
        if (env->ExceptionCheck()) return nullptr;
    }
    return result;
}

static bool readOutputs(JNIEnv *env, jintArray rows, aurora_output_t *outputs, size_t &count) {
    const auto length = env->GetArrayLength(rows);
    constexpr int stride = 6;
    if (length % stride || length > stride * AURORA_DISPLAY_LIMIT) return false;
    jint data[stride * AURORA_DISPLAY_LIMIT];
    env->GetIntArrayRegion(rows, 0, length, data);
    if (env->ExceptionCheck()) return false;
    count = length / stride;
    for (size_t i = 0; i < count; ++i) {
        const auto *r = data + i * stride;
        outputs[i] = {uint32_t(r[0]), r[1], r[2], bool(r[3]), bool(r[4]), bool(r[5])};
    }
    return true;
}

extern "C" JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_displayCapabilities(
    JNIEnv *env, jobject, jintArray rows, jint selected, jint pending, jint generation,
    jboolean hasPending, jboolean invalidFrame, jboolean select, jboolean configure, jboolean fps,
    jint width, jint height, jint rate) {
    aurora_output_t outputs[AURORA_DISPLAY_LIMIT]{};
    size_t count;
    if (!readOutputs(env, rows, outputs, count)) return nullptr;
    const auto caps = aurora_display_capabilities({uint32_t(selected), uint32_t(pending),
        uint32_t(generation), bool(hasPending), bool(invalidFrame), bool(select), bool(configure),
        bool(fps)}, outputs, count);
    if (!caps.valid) return nullptr;
    const bool cadence = aurora_video_format_valid(width, height, rate) &&
        aurora_cadence_available(caps.can_set_fps, caps.active, uint32_t(selected), width, height, width, height);
    const jint data[] = {jint(caps.active), caps.unconfirmed, caps.can_select, caps.can_configure, cadence};
    auto result = env->NewIntArray(5);
    if (result) env->SetIntArrayRegion(result, 0, 5, data);
    return result;
}

// Keep the pointer-free shared value in a session-owned buffer.
extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_beginTopology(
    JNIEnv *env, jobject, jbyteArray buffer, jint previous, jboolean off, jintArray timing) {
    aurora_topology_t state{};
    if (env->GetArrayLength(timing) != 2) return nullptr;
    if (!buffer) buffer = env->NewByteArray(sizeof(state));
    if (!buffer || env->GetArrayLength(buffer) != sizeof(state)) return nullptr;
    env->GetByteArrayRegion(buffer, 0, sizeof(state), reinterpret_cast<jbyte *>(&state));
    if (env->ExceptionCheck()) return nullptr;
    aurora_topology_begin(&state, uint32_t(previous), off);
    const jint delays[] = {AURORA_TOPOLOGY_WINDOW_MS, AURORA_DISPLAY_POLL_MS};
    env->SetIntArrayRegion(timing, 0, 2, delays);
    env->SetByteArrayRegion(buffer, 0, sizeof(state), reinterpret_cast<const jbyte *>(&state));
    return buffer;
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_observeTopology(
    JNIEnv *env, jobject, jbyteArray buffer, jintArray rows, jint active, jboolean settled, jboolean select) {
    aurora_topology_t state{};
    aurora_output_t outputs[AURORA_DISPLAY_LIMIT]{};
    size_t count;
    if (env->GetArrayLength(buffer) != sizeof(state) || !readOutputs(env, rows, outputs, count)) return 0;
    env->GetByteArrayRegion(buffer, 0, sizeof(state), reinterpret_cast<jbyte *>(&state));
    if (env->ExceptionCheck()) return 0;
    const auto result = aurora_topology_observe(&state, uint32_t(active), settled, select, outputs, count);
    env->SetByteArrayRegion(buffer, 0, sizeof(state), reinterpret_cast<const jbyte *>(&state));
    return (result.borrowed ? 1 : 0) | (result.stable ? 2 : 0);
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_cadenceFollowup(
    JNIEnv *, jobject, jint requested, jint actual, jboolean supported) {
    return aurora_cadence_followup(requested, actual, supported);
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_launchUrl(
    JNIEnv *env, jobject, jstring status, jboolean resume, jobjectArray children) {
    if (!status || !children) return nullptr;
    aurora_launch_reply_t reply{};
    const jsize count = env->GetArrayLength(children);
    if (count % 2) return nullptr;
    for (jsize i = 0; i < count; i += 2) {
        auto name = static_cast<jstring>(env->GetObjectArrayElement(children, i));
        if (!name) return nullptr;
        auto value = static_cast<jstring>(env->GetObjectArrayElement(children, i + 1));
        if (!value) return nullptr;
        const char *key = env->GetStringUTFChars(name, nullptr);
        if (!key) return nullptr;
        const char *text = env->GetStringUTFChars(value, nullptr);
        if (text) {
            aurora_launch_child(&reply, key, text);
            env->ReleaseStringUTFChars(value, text);
        }
        env->ReleaseStringUTFChars(name, key);
        env->DeleteLocalRef(name);
        env->DeleteLocalRef(value);
        if (!text || reply.invalid) return nullptr;
    }
    const char *code = env->GetStringUTFChars(status, nullptr);
    if (!code) return nullptr;
    const char *url = aurora_launch_url(&reply, code, resume);
    env->ReleaseStringUTFChars(status, code);
    return url ? env->NewStringUTF(url) : nullptr;
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_pickVideoFormat(
    JNIEnv *, jobject, jint available, jint current, jboolean hdr, jint chroma, jboolean hdrLast) {
    return aurora_video_pick_format(available, current, hdr, chroma, hdrLast);
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_serverFormats(JNIEnv *, jobject, jint server) {
    return aurora_video_formats_for_server(server);
}

extern "C" JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_formatDetails(JNIEnv *env, jobject, jint format) {
    const auto base = aurora_video_base_format(format);
    if (!base) return nullptr;
    const jint data[] = {static_cast<jint>(base), static_cast<jint>(aurora_video_format_codec(format)),
        aurora_video_format_hdr(format), static_cast<jint>(aurora_video_format_chroma(format))};
    auto result = env->NewIntArray(4);
    if (result) env->SetIntArrayRegion(result, 0, 4, data);
    return result;
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_displayQuery(
    JNIEnv *env, jobject, jstring operation, jint id, jint width, jint height, jint fps, jint chroma, jint format) {
    const char *name = env->GetStringUTFChars(operation, nullptr);
    if (!name) return nullptr;
    aurora_display_query_t request{};
    const bool valid = aurora_display_query_build_format(name, id, width, height, fps, chroma, format, &request);
    env->ReleaseStringUTFChars(operation, name);
    if (!valid) return nullptr;
    auto cls = env->FindClass("java/lang/String");
    if (!cls) return nullptr;
    auto result = env->NewObjectArray(3, cls, nullptr);
    if (!result) return nullptr;
    const char *fields[] = {request.path, request.query, request.legacy_query};
    for (int i = 0; i < 3; ++i) {
        auto text = env->NewStringUTF(fields[i]);
        if (!text) return nullptr;
        env->SetObjectArrayElement(result, i, text);
        if (env->ExceptionCheck()) return nullptr;
    }
    return result;
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_advanceDisplay(
    JNIEnv *env, jobject, jintArray values, jint active, jint pending, jint generation, jint affected,
    jboolean frame, jboolean settled, jboolean present, jboolean isVirtual, jboolean ready, jboolean removable,
    jint requestedFps, jint videoFps, jint width, jint height,
    jint reportedWidth, jint reportedHeight, jint failedId) {
    // Six state fields followed by the next delay and four effects. No native pointer escapes.
    if (!values || env->GetArrayLength(values) != 11) return;
    jint s[6];
    env->GetIntArrayRegion(values, 0, 6, s);
    if (env->ExceptionCheck()) return;
    aurora_display_flow_t flow{uint32_t(s[0]), uint32_t(s[1]), uint32_t(s[2]), uint32_t(s[3]), bool(s[4]), s[5], requestedFps};
    const aurora_display_update_t update{
        uint32_t(active), uint32_t(pending), uint32_t(generation), uint32_t(affected),
        bool(frame), bool(settled), bool(present), bool(isVirtual), bool(ready), bool(removable), videoFps};
    const auto step = flow.operation == AURORA_RESIZE
        ? aurora_resize_advance(&flow, update, width, height, reportedWidth, reportedHeight, uint32_t(failedId))
        : aurora_display_advance(&flow, update);
    const jint out[] = {jint(flow.operation), jint(flow.target), jint(flow.retiring), jint(flow.generation),
        flow.armed, flow.polls, step.delay_ms, step.present, step.remove, step.failed, step.busy};
    env->SetIntArrayRegion(values, 0, 11, out);
}

namespace {
struct Reply {
    char bytes[AURORA_BITRATE_MAX_REPLY_BYTES];
    jsize size = 0;

    bool read(JNIEnv *env, jbyteArray data) {
        if (!data) return false;
        size = env->GetArrayLength(data);
        if (size < 1 || size > AURORA_BITRATE_MAX_REPLY_BYTES) return false;
        env->GetByteArrayRegion(data, 0, size, reinterpret_cast<jbyte *>(bytes));
        return !env->ExceptionCheck();
    }
};
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeBitratePlan(
    JNIEnv *env, jobject, jbyteArray status, jint target) {
    Reply line;
    char query[AURORA_BITRATE_QUERY_BYTES];
    if (!line.read(env, status) ||
        !aurora_bitrate_plan(line.bytes, line.size, target, query, sizeof(query))) return nullptr;
    return env->NewStringUTF(query);
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeBitrateReconcile(
    JNIEnv *env, jobject, jbyteArray status, jint target, jbyteArray reply, jint attempt) {
    Reply before, after;
    if (!before.read(env, status) || (reply && !after.read(env, reply))) return 0;
    return aurora_bitrate_reconcile(before.bytes, before.size, target,
                                    reply ? after.bytes : nullptr, after.size, attempt);
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_ratePreview(JNIEnv *, jobject, jint saved, jint pending, jint requested) {
    return aurora_rate_preview(saved, pending, requested);
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_rateFinish(JNIEnv *, jobject, jint pending, jint requested, jint confirmed) {
    return aurora_rate_finish(pending, requested, confirmed);
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_rateDebounceMs(JNIEnv *, jobject) {
    return AURORA_RATE_DEBOUNCE_MS;
}


extern "C" JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_parseVersion(
    JNIEnv *env, jobject, jbyteArray data, jintArray current, jint draft, jint prerelease) {
    jint installed[4]{};
    if (current) {
        if (env->GetArrayLength(current) != 4) return nullptr;
        env->GetIntArrayRegion(current, 0, 4, installed);
    }
    const auto size = data ? env->GetArrayLength(data) : 0;
    auto *bytes = size ? env->GetByteArrayElements(data, nullptr) : nullptr;
    if (size && !bytes) return nullptr;
    const char *text = bytes ? reinterpret_cast<const char *>(bytes) : (data ? "" : nullptr);
    int32_t parts[4]{};
    jint status = AURORA_UPDATE_NO_STABLE;
    if (current) {
        const int32_t version[] = {installed[0], installed[1], installed[2], installed[3]};
        status = aurora_update_release(version, draft, prerelease, text, size, parts);
    } else if (!aurora_version_parse(text, size, false, parts)) {
        if (bytes) env->ReleaseByteArrayElements(data, bytes, JNI_ABORT);
        return nullptr;
    }
    if (bytes) env->ReleaseByteArrayElements(data, bytes, JNI_ABORT);
    const jint values[] = {parts[0], parts[1], parts[2], parts[3], status};
    const auto count = current ? 5 : 4;
    auto result = env->NewIntArray(count);
    if (result) env->SetIntArrayRegion(result, 0, count, values);
    return result;
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_compareVersions(
    JNIEnv *, jobject, jint a, jint b, jint c, jint d, jint e, jint f, jint g, jint h) {
    const int32_t lhs[] = {a, b, c, d};
    const int32_t rhs[] = {e, f, g, h};
    return aurora_version_compare(lhs, rhs);
}

// Project all four controls together. A requested change also returns its canonical command.
extern "C" JNIEXPORT jstring JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_safetyPlan(
    JNIEnv *env, jobject, jbooleanArray snapshot, jint gain, jint blocked, jint option,
    jint target, jintArray values) {
    if (!values || env->GetArrayLength(values) != 8) return nullptr;
    jboolean s[6]{};
    if (snapshot) {
        if (env->GetArrayLength(snapshot) != 6) return nullptr;
        env->GetBooleanArrayRegion(snapshot, 0, 6, s);
        if (env->ExceptionCheck()) return nullptr;
    }
    const aurora_safety_state_t state{bool(s[0]), bool(s[1]), bool(s[2]), bool(s[3]), bool(s[4]), bool(s[5]), false};
    jint out[8]{};
    char buffer[16];
    const char *action = nullptr;
    for (int i = AURORA_SAFETY_LOCK; i <= AURORA_SAFETY_GAIN; ++i) {
        const auto view = aurora_safety_view(snapshot ? &state : nullptr, gain, i, target, blocked & (1 << i));
        out[i] = view.value;
        out[4 + i] = view.available;
        if (i == option && view.change) action = aurora_safety_action(i, target, buffer);
    }
    env->SetIntArrayRegion(values, 0, 8, out);
    return action && !env->ExceptionCheck() ? env->NewStringUTF(action) : nullptr;
}

extern "C" JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_safetyResponse(
    JNIEnv *env, jobject, jint option, jint target, jboolean mutation, jint attempt,
    jint code, jbyteArray data) {
    Reply line;
    aurora_safety_state_t state{};
    int gain = -1;
    int reply = AURORA_SAFE_MISSING;
    if (code == 404) reply = AURORA_SAFE_UNSUPPORTED;
    else if ((code == 200 || code == 202) && line.read(env, data)) {
        reply = aurora_safety_response(line.bytes, line.size, &state, &gain);
        const bool volume = option == AURORA_SAFETY_GAIN;
        if ((code == 202 && reply != AURORA_SAFE_PENDING) ||
            (volume && (reply == AURORA_SAFE_OK || reply == AURORA_SAFE_STARTING)) ||
            (!volume && reply == AURORA_SAFE_GAIN)) reply = AURORA_SAFE_INVALID;
    }
    aurora_safety_step_t step{};
    step.policy = AURORA_SAFE_ANDROID;
    step.phase = !mutation ? AURORA_SAFE_READ : attempt ? AURORA_SAFE_VERIFY : AURORA_SAFE_WRITE;
    step.option = option;
    step.target = target;
    step.reply = reply;
    step.attempt = attempt;
    const auto d = aurora_safety_decide(step, &state, gain);
    const jint fields[] = {reply, gain, state.muted, state.restore_audio, state.lock_on_end,
                           state.mute_available, state.keep_muted_available, state.lock_available,
                           d.delay_ms, d.matched, d.refused, d.refresh};
    auto result = env->NewIntArray(12);
    if (result) env->SetIntArrayRegion(result, 0, 12, fields);
    return result;
}

extern "C" JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeVideoSize(
    JNIEnv *env, jobject, jint width, jint height, jint target) {
    const auto result = aurora_video_size_for_height(width, height, target);
    if (!result.width) return nullptr;
    const jint dimensions[] = {result.width, result.height};
    auto array = env->NewIntArray(2);
    if (array) env->SetIntArrayRegion(array, 0, 2, dimensions);
    return array;
}

// The JVM owns the value snapshot. No native pointers outlive a call.
namespace {
struct PrivacyLane {
    aurora_privacy_session_t session = aurora_privacy_initial();

    bool load(JNIEnv *env, jlongArray state) {
        if (!state || env->GetArrayLength(state) != 9) return false;
        jlong fields[6];
        env->GetLongArrayRegion(state, 0, 6, fields);
        if (env->ExceptionCheck()) return false;
        session = {uint64_t(fields[0]), fields[1], int(fields[2]), int(fields[3]), int(fields[4]), fields[5] != 0};
        return true;
    }
    void store(JNIEnv *env, jlongArray state, int delay = 0, bool mismatch = false, int receipt = 0) {
        const jlong fields[] = {jlong(session.sequence), session.restore_until_ms, session.mode, session.pending,
            session.attempts, session.missing_status, delay, mismatch, receipt};
        env->SetLongArrayRegion(state, 0, 9, fields);
    }
};
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_privacyRevoke(JNIEnv *env, jobject, jlongArray state) {
    PrivacyLane lane;
    if (!lane.load(env, state)) return;
    aurora_privacy_revoke(&lane.session);
    lane.store(env, state);
}

extern "C" JNIEXPORT jlong JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_privacyBegin(
    JNIEnv *env, jobject, jlongArray state, jint action, jboolean writable, jboolean displayOff) {
    PrivacyLane lane;
    if (!lane.load(env, state)) return 0;
    const auto ticket = aurora_privacy_begin(&lane.session, action, writable, displayOff);
    if (ticket) lane.store(env, state);
    return jlong(ticket);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_privacyFinish(
    JNIEnv *env, jobject, jlongArray state, jlong ticket, jint reply, jlong now) {
    PrivacyLane lane;
    if (!lane.load(env, state)) return false;
    const auto result = aurora_privacy_finish(&lane.session, ticket, reply, now);
    if (!result.accepted) return false;
    const int delay = aurora_privacy_next_read(&lane.session, now);
    lane.store(env, state, delay, result.mismatch, result.receipt);
    return true;
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_privacyHttpMode(
    JNIEnv *env, jobject, jint status, jbyteArray data, jboolean query) {
    Reply line;
    const bool valid = line.read(env, data);
    return aurora_privacy_http_mode(status, valid ? line.bytes : nullptr, valid ? line.size : 0, query);
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_privacyHttpSave(
    JNIEnv *env, jobject, jint status, jint length, jbyteArray apply) {
    Reply line;
    const bool valid = line.read(env, apply);
    return aurora_privacy_http_save(status, length, valid ? line.bytes : nullptr, valid ? line.size : 0);
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_privacyAction(JNIEnv *env, jobject, jint mode) {
    const char *action = aurora_privacy_action(mode);
    return action ? env->NewStringUTF(action) : nullptr;
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_privacyMode(JNIEnv *env, jobject, jbyteArray data) {
    Reply line;
    return line.read(env, data) ? aurora_privacy_parse(line.bytes, line.size, false) : AURORA_PRIVACY_INVALID;
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_privacyStyleQuery(
    JNIEnv *env, jobject, jstring name, jstring digest) {
    if (!!name == !!digest) return nullptr;
    jstring value = name ? name : digest;
    const char *text = env->GetStringUTFChars(value, nullptr);
    if (!text) return nullptr;
    char query[96];
    const int preset = name ? aurora_privacy_preset_number(text) : 0;
    const int length = aurora_privacy_style_query(preset, digest ? text : nullptr, query, sizeof(query));
    env->ReleaseStringUTFChars(value, text);
    return length ? env->NewStringUTF(query) : nullptr;
}

extern "C" JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_privacyCrop(
    JNIEnv *env, jobject, jint width, jint height, jdouble scale, jdouble x, jdouble y) {
    int rect[4];
    if (!aurora_privacy_crop(width, height, scale, x, y, rect)) return nullptr;
    const jint values[] = {rect[0], rect[1], rect[2], rect[3]};
    jintArray result = env->NewIntArray(4);
    if (result) env->SetIntArrayRegion(result, 0, 4, values);
    return result;
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_privacyAppearanceAction(JNIEnv *env, jobject, jboolean reset) {
    return env->NewStringUTF(aurora_privacy_appearance_action(reset));
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_privacySaved(JNIEnv *, jobject, jint status, jint length) {
    return aurora_privacy_save_result(status, nullptr, length) == AURORA_PRIVACY_SAVED;
}

#include <vector>

static bool read_presence_batch(JNIEnv *env, jintArray batch, std::vector<jint> &data,
                                std::vector<aurora_presence_candidate> &items) {
    const jsize length = env->GetArrayLength(batch);
    if (!length || length % 5) return false;
    data.resize(length);
    env->GetIntArrayRegion(batch, 0, length, data.data());
    if (env->ExceptionCheck()) return false;
    items.resize(length / 5);
    for (size_t i = 0; i < items.size(); ++i) {
        const auto *p = data.data() + i * 5;
        items[i] = {p[0], p[1], p[2] != 0, p[3] != 0, p[4] != 0};
    }
    return true;
}

extern "C" JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeForgetPresence(
    JNIEnv *env, jobject, jintArray batch, jint selected) {
    std::vector<jint> data;
    std::vector<aurora_presence_candidate> items;
    if (!read_presence_batch(env, batch, data, items))
        return env->ExceptionCheck() ? nullptr : env->NewIntArray(0);
    std::vector<int32_t> indices(items.size());
    const auto count = aurora_presence_forget(items.data(), items.size(), selected, indices.data());
    for (size_t i = 0; i < count; ++i) data[i] = indices[i];
    const auto size = static_cast<jsize>(count);
    auto result = env->NewIntArray(size);
    if (result) env->SetIntArrayRegion(result, 0, size, data.data());
    return result;
}

extern "C" JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeMergePresence(
    JNIEnv *env, jobject, jintArray batch) {
    std::vector<jint> data;
    std::vector<aurora_presence_candidate> items;
    if (!read_presence_batch(env, batch, data, items))
        return env->ExceptionCheck() ? nullptr : env->NewIntArray(0);
    std::vector<aurora_presence_row> rows(items.size());
    const auto count = aurora_presence_merge(items.data(), items.size(), true, rows.data());
    for (size_t i = 0; i < count; ++i) {
        auto *p = data.data() + i * 5;
        p[0] = rows[i].primary;
        p[1] = rows[i].lan;
        p[2] = rows[i].mesh;
        p[3] = rows[i].online;
        p[4] = rows[i].can_stream;
    }
    const auto size = static_cast<jsize>(count * 5);
    auto result = env->NewIntArray(size);
    if (result) env->SetIntArrayRegion(result, 0, size, data.data());
    return result;
}

extern "C" JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeVideoPlan(
        JNIEnv *env, jobject, jint pref, jint server, jboolean av1, jboolean hevc,
        jboolean hdr, jboolean chroma) {
    const auto p = aurora_video_plan_build(pref, server, av1, hevc, hdr, chroma);
    const jint values[] = {p.formats, p.codec, p.hdr, p.yuv444};
    auto array = env->NewIntArray(4);
    if (array) env->SetIntArrayRegion(array, 0, 4, values);
    return array;
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_videoFeatures(JNIEnv *, jobject, jint server) {
    return aurora_video_features(server);
}

extern "C" JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_videoCapture(
        JNIEnv *env, jobject, jint width, jint height, jint target) {
    const auto size = aurora_video_profile_size(width, height, target);
    if (!size.width) return nullptr;
    const jint values[] = {size.width, size.height};
    auto array = env->NewIntArray(2);
    if (array) env->SetIntArrayRegion(array, 0, 2, values);
    return array;
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_launchFields(
        JNIEnv *env, jobject, jint width, jint height, jint fps, jboolean hdr, jboolean chroma,
        jboolean muted, jboolean surround51) {
    char fields[AURORA_LAUNCH_FIELDS_SIZE];
    return aurora_mobile_launch_fields(fields, sizeof(fields), width, height, fps, hdr, chroma, muted, surround51, 1)
        ? env->NewStringUTF(fields) : nullptr;
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeComputeViewport(
    JNIEnv* env, jobject,
    jfloat stageW, jfloat stageH, jint remoteW, jint remoteH,
    jfloat zoomScale, jfloat panX, jfloat panY
) {
    aurora_viewport_t vp = aurora_viewport_compute(stageW, stageH, remoteW, remoteH, zoomScale, panX, panY);
    jfloat vals[4] = { vp.x, vp.y, vp.width, vp.height };
    jfloatArray out = env->NewFloatArray(4);
    if (out) env->SetFloatArrayRegion(out, 0, 4, vals);
    return out;
}

extern "C" JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeMapDirectTouch(
    JNIEnv* env, jobject,
    jfloat vpX, jfloat vpY, jfloat vpW, jfloat vpH,
    jfloat touchX, jfloat touchY
) {
    aurora_viewport_t vp = { vpX, vpY, vpW, vpH };
    aurora_direct_touch_t dt = aurora_touch_map_direct(&vp, touchX, touchY);
    jint vals[3] = { dt.inside_video ? 1 : 0, (jint)dt.norm_x, (jint)dt.norm_y };
    jintArray out = env->NewIntArray(3);
    if (out) env->SetIntArrayRegion(out, 0, 3, vals);
    return out;
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeMapPointer(
    JNIEnv *env, jobject, jfloat x, jfloat y, jfloat w, jfloat h, jfloat px, jfloat py) {
    const auto point = aurora_video_pointer_map({x, y, w, h}, px, py);
    const jfloat uv[] = {point.u, point.v};
    auto out = env->NewFloatArray(2);
    if (out) env->SetFloatArrayRegion(out, 0, 2, uv);
    return out;
}

extern "C" JNIEXPORT jbooleanArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_agentCapabilities(
    JNIEnv *env, jobject, jstring protocol, jobjectArray features) {
    if (!protocol || !features) return nullptr;
    const char *wire = env->GetStringUTFChars(protocol, nullptr);
    if (!wire) return nullptr;
    auto caps = aurora_agent_capabilities(wire, env->GetStringUTFLength(protocol));
    env->ReleaseStringUTFChars(protocol, wire);
    if (!caps.verified) return nullptr;
    const auto count = env->GetArrayLength(features);
    for (jsize i = 0; i < count; ++i) {
        auto item = static_cast<jstring>(env->GetObjectArrayElement(features, i));
        if (!item) return nullptr;
        const char *name = env->GetStringUTFChars(item, nullptr);
        if (!name) return nullptr;
        aurora_agent_feature(&caps, name, env->GetStringUTFLength(item));
        env->ReleaseStringUTFChars(item, name);
        env->DeleteLocalRef(item);
    }
    const jboolean flags[] = {caps.files, caps.clipboard, caps.terminal, caps.power, caps.lock_state};
    auto out = env->NewBooleanArray(5);
    if (out) env->SetBooleanArrayRegion(out, 0, 5, flags);
    return out;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_agentResult(
    JNIEnv *env, jobject, jstring version, jboolean matches, jboolean hasResult,
    jboolean resultObject, jboolean hasError, jboolean errorObject) {
    if (!version) return false;
    const char *wire = env->GetStringUTFChars(version, nullptr);
    if (!wire) return false;
    const int kind = aurora_agent_response(wire, env->GetStringUTFLength(version), matches,
                                           hasResult, resultObject, hasError, errorObject);
    env->ReleaseStringUTFChars(version, wire);
    return kind == AURORA_RPC_RESULT;
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_agentRpcVersion(JNIEnv *env, jobject) {
    return env->NewStringUTF(AURORA_AGENT_JSONRPC);
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_serverInfoLimit(JNIEnv *, jobject) {
    return AURORA_SERVERINFO_MAX_BYTES;
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_serverInfoFields(JNIEnv *env, jobject) {
    const auto count = static_cast<jsize>(aurora_serverinfo_count());
    auto names = env->NewObjectArray(count, env->FindClass("java/lang/String"), nullptr);
    if (!names) return nullptr;
    for (jsize i = 0; i < count; ++i) {
        auto name = env->NewStringUTF(aurora_serverinfo_name(i));
        if (!name) return nullptr;
        env->SetObjectArrayElement(names, i, name);
        env->DeleteLocalRef(name);
    }
    return names;
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_normalizeServerInfo(
    JNIEnv *env, jobject, jobjectArray fields, jint http, jint https, jintArray numbers) {
    const auto count = static_cast<jsize>(aurora_serverinfo_count());
    if (!fields || !numbers || env->GetArrayLength(fields) != count) return nullptr;
    std::vector<std::string> storage(count);
    std::vector<char *> values(count);
    for (jsize i = 0; i < count; ++i) {
        auto field = static_cast<jstring>(env->GetObjectArrayElement(fields, i));
        if (!field) continue;
        const char *text = env->GetStringUTFChars(field, nullptr);
        if (!text) return nullptr;
        storage[i] = text;
        env->ReleaseStringUTFChars(field, text);
        env->DeleteLocalRef(field);
        values[i] = storage[i].data();
    }
    aurora_serverinfo s{};
    if (!aurora_serverinfo_normalize(values.data(), count, http, https, &s) ||
        !s.http_port || !s.https_port) return nullptr;
    const jint data[] = {s.paired, s.probing, s.power, s.privacy, s.display_off, s.displays,
                         s.width, s.height, s.http_port, s.https_port, s.codecs, s.current_game,
                         s.desktop_app_id, s.rtsp_batch};
    constexpr jsize size = sizeof(data) / sizeof(data[0]);
    if (env->GetArrayLength(numbers) != size) return nullptr;
    env->SetIntArrayRegion(numbers, 0, size, data);
    const char *strings[] = {s.id, s.hostname, s.app_version, s.gfe_version, s.mac};
    auto result = env->NewObjectArray(5, env->FindClass("java/lang/String"), nullptr);
    if (!result) return nullptr;
    for (jsize i = 0; i < 5; ++i) {
        if (!strings[i]) continue;
        auto text = env->NewStringUTF(strings[i]);
        if (!text) return nullptr;
        env->SetObjectArrayElement(result, i, text);
        env->DeleteLocalRef(text);
    }
    return result;
}

#include "aurora_clipboard.h"

#include "aurora_unlock.h"

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_unlockValidSecret(
    JNIEnv *env, jobject, jbyteArray bytes) {
    const jsize size = bytes ? env->GetArrayLength(bytes) : 0;
    if (size <= 0 || size > AU_MAX_SECRET_BYTES) return false;
    char data[AU_MAX_SECRET_BYTES];
    env->GetByteArrayRegion(bytes, 0, size, reinterpret_cast<jbyte *>(data));
    const bool valid = !env->ExceptionCheck() && aurora_unlock_valid_secret(data, size);
    for (volatile char *p = data; p != data + size; ++p) *p = 0;
    return valid;
}

extern "C" JNIEXPORT jlong JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_unlockCreate(
    JNIEnv *, jobject, jint verify, jint poll, jint maxPolls, jboolean windows) {
    return reinterpret_cast<jlong>(aurora_unlock_create({verify, poll, maxPolls, windows == JNI_TRUE}));
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_unlockDestroy(JNIEnv *, jobject, jlong handle) {
    aurora_unlock_destroy(reinterpret_cast<aurora_unlock_t *>(handle));
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_unlockSetRemoteWindows(
    JNIEnv *, jobject, jlong handle, jboolean windows) {
    aurora_unlock_set_remote_windows(reinterpret_cast<aurora_unlock_t *>(handle), windows == JNI_TRUE);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_unlockIsIdle(JNIEnv *, jobject, jlong handle) {
    return aurora_unlock_is_idle(reinterpret_cast<aurora_unlock_t *>(handle));
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_unlockIsBusy(JNIEnv *, jobject, jlong handle) {
    return aurora_unlock_is_busy(reinterpret_cast<aurora_unlock_t *>(handle));
}

extern "C" JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_unlockStep(
    JNIEnv *env, jobject, jlong handle, jint event, jboolean locked, jboolean supported,
    jboolean focusSupported, jboolean passwordFocused, jboolean sessionStateKnown,
    jboolean queryFailed, jboolean delivered) {
    if (!handle || event < AU_EVT_RESET || event > AU_EVT_TIMER) return nullptr;
    const aurora_unlock_sample_t sample{locked == JNI_TRUE, supported == JNI_TRUE,
        focusSupported == JNI_TRUE, passwordFocused == JNI_TRUE, sessionStateKnown == JNI_TRUE,
        queryFailed == JNI_TRUE, delivered == JNI_TRUE};
    const auto result = aurora_unlock_step(reinterpret_cast<aurora_unlock_t *>(handle),
        static_cast<aurora_unlock_event_t>(event), sample);
    const jint values[] = {result.action, result.mode, result.status,
        result.delay_ms, result.deadline_ms, result.finished};
    auto output = env->NewIntArray(6);
    if (output) env->SetIntArrayRegion(output, 0, 6, values);
    return output;
}

static_assert(ACB_TEXT == 1 && ACB_PNG == 2 && ACB_PNG_BYTES == 33554432);

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_00024Clipboard_checkOffer(
    JNIEnv *, jclass, jint kind, jlong size, jlong textBytes) {
    return acb_valid_offer(kind, size, textBytes);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_00024Clipboard_checkImage(
    JNIEnv *, jclass, jint width, jint height) {
    return acb_image_size(width, height);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_00024Clipboard_validTextBytes(
    JNIEnv *env, jclass, jbyteArray bytes) {
    if (!bytes) return JNI_FALSE;
    const auto size = env->GetArrayLength(bytes);
    if (!size) return aurora_clipboard_valid_text("", 0);
    auto *data = env->GetByteArrayElements(bytes, nullptr);
    if (!data) return JNI_FALSE;
    const bool valid = aurora_clipboard_valid_text(reinterpret_cast<const char *>(data), size);
    env->ReleaseByteArrayElements(bytes, data, JNI_ABORT);
    return valid;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_RoutePolicy_transportLost(JNIEnv *, jobject, jint error) {
    return aurora_route_transport_lost(error);
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_RoutePolicy_checkFlags(
    JNIEnv *, jobject, jint active, jboolean tailnet, jboolean publicV6,
    jboolean networkChanged, jlong elapsedMs, jboolean recovery, jboolean cooling) {
    return aurora_route_check_flags(active, tailnet, publicV6, networkChanged, elapsedMs, recovery, cooling);
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_RoutePolicy_timeoutMs(JNIEnv *, jobject, jboolean round) {
    return round ? AURORA_ROUTE_ROUND_MS : AURORA_ROUTE_PROBE_MS;
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_RoutePolicy_pick(
    JNIEnv *env, jobject, jintArray rows, jboolean recovering) {
    const auto length = rows ? env->GetArrayLength(rows) : 0;
    if (length < 4 || length % 4 || length > 4 * AURORA_ROUTE_SAMPLE_LIMIT) return 0;
    jint input[4 * AURORA_ROUTE_SAMPLE_LIMIT];
    env->GetIntArrayRegion(rows, 0, length, input);
    if (env->ExceptionCheck()) return 0;
    int32_t samples[4 * AURORA_ROUTE_SAMPLE_LIMIT];
    std::copy_n(input, length, samples);
    return aurora_route_pick(samples, length / 4, recovering);
}
