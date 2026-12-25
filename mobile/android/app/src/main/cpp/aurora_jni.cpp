// SPDX-License-Identifier: GPL-3.0-only
#include <jni.h>
#include <android/log.h>
#include <android/multinetwork.h>
#include <atomic>
#include <cerrno>
#include <sys/socket.h>
#include <dlfcn.h>
#include <cstring>
#include <mutex>
#include <string>

#include "aurora_core.h"
#include "aurora_unlock.h"

#define LOG_TAG "AuroraNative"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

namespace {

JavaVM* g_jvm = nullptr;

using FnTailnetInit     = char* (*)(const char*, const char*);
using FnTailnetCall     = char* (*)(const char*);
using FnTailnetShutdown = void (*)();
using FnTailnetFree     = void (*)(char*);

std::mutex        g_dlMutex;
void*             g_tailnetLib = nullptr;
FnTailnetInit     g_fnInit     = nullptr;
FnTailnetCall     g_fnCall     = nullptr;
FnTailnetShutdown g_fnShutdown = nullptr;
FnTailnetFree     g_fnFree     = nullptr;

bool ensureTailnetLoadedLocked() {
    if (g_tailnetLib != nullptr) {
        return true;
    }
    g_tailnetLib = dlopen("libauroratailnet.so", RTLD_NOW | RTLD_LOCAL);
    if (!g_tailnetLib) {
        LOGW("libauroratailnet.so not loaded (%s)", dlerror());
        return false;
    }
    g_fnInit     = reinterpret_cast<FnTailnetInit>(dlsym(g_tailnetLib, "AuroraTailnetInit"));
    g_fnCall     = reinterpret_cast<FnTailnetCall>(dlsym(g_tailnetLib, "AuroraTailnetCall"));
    g_fnShutdown = reinterpret_cast<FnTailnetShutdown>(dlsym(g_tailnetLib, "AuroraTailnetShutdown"));
    g_fnFree     = reinterpret_cast<FnTailnetFree>(dlsym(g_tailnetLib, "AuroraTailnetFreeString"));
    if (!g_fnInit || !g_fnCall || !g_fnShutdown || !g_fnFree) {
        LOGW("Missing symbols in libauroratailnet.so");
        dlclose(g_tailnetLib);
        g_tailnetLib = nullptr;
        return false;
    }
    LOGI("Successfully bound in-process libauroratailnet.so");
    return true;
}

std::mutex              g_touchMutex;
aurora_touchpad_state_t g_touchpad  = {};
bool                    g_touchInit = false;

/* --- Moonlight Session JNI Bridge State --- */
std::mutex g_mlMutex;
// A new VPN or subnet may reuse the same Android Network handle. Match the
// particular routing decision made by the authenticated launch/resume instead.
std::mutex g_pathMutex;
net_handle_t g_allowedNetwork = 0;
jlong g_allowedPath = 0;
std::atomic<jlong> g_streamPath{0};
std::atomic<int> g_streamBindings{0};
jobject    g_mlListener = nullptr;
jmethodID  g_midVideoSetup  = nullptr;
jmethodID  g_midVideoFrame  = nullptr;
jmethodID  g_midAudioSetup  = nullptr;
jmethodID  g_midAudioOpus   = nullptr;
jmethodID  g_midStage       = nullptr;
jmethodID  g_midTerminated  = nullptr;
jmethodID  g_midConnStatus  = nullptr;
jmethodID  g_midRumble      = nullptr;
jmethodID  g_midHdrMode     = nullptr;
jmethodID  g_midMotionState = nullptr;

std::string g_savedAddress;
std::string g_savedAppVersion;
std::string g_savedGfeVersion;
std::string g_savedRtspUrl;

struct ScopedEnv {
    JNIEnv* env = nullptr;
    bool attached = false;

    ScopedEnv() {
        if (!g_jvm) return;
        jint st = g_jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
        if (st == JNI_EDETACHED) {
            if (g_jvm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
                attached = true;
            }
        }
    }
    ~ScopedEnv() {
        if (attached && g_jvm) {
            g_jvm->DetachCurrentThread();
        }
    }
};

void jni_on_video_setup(void*, int video_format, int width, int height, int fps) {
    ScopedEnv se;
    if (!se.env || !g_mlListener || !g_midVideoSetup) return;
    se.env->CallVoidMethod(g_mlListener, g_midVideoSetup,
                           (jint)video_format, (jint)width, (jint)height, (jint)fps);
}

int jni_on_video_frame(void*, const uint8_t* data, int length, int frame_number,
                       bool is_idr, uint32_t pts_ms, uint16_t host_latency, bool hdr_active) {
    ScopedEnv se;
    if (!se.env || !g_mlListener || !g_midVideoFrame || !data || length <= 0) return 0;
    jbyteArray arr = se.env->NewByteArray(length);
    if (!arr) return -1;
    se.env->SetByteArrayRegion(arr, 0, length, reinterpret_cast<const jbyte*>(data));
    jint rc = se.env->CallIntMethod(
        g_mlListener, g_midVideoFrame,
        arr, (jint)frame_number, is_idr ? JNI_TRUE : JNI_FALSE,
        (jlong)pts_ms, (jint)host_latency, hdr_active ? JNI_TRUE : JNI_FALSE,
        (jint)aurora_ml_current_video_format());
    se.env->DeleteLocalRef(arr);
    return (int)rc;
}

void jni_on_audio_setup(void*, int sample_rate, int channels, int samples_per_frame, const uint8_t opus_head[19]) {
    ScopedEnv se;
    if (!se.env || !g_mlListener || !g_midAudioSetup) return;
    jbyteArray head = se.env->NewByteArray(19);
    if (!head) return;
    se.env->SetByteArrayRegion(head, 0, 19, reinterpret_cast<const jbyte*>(opus_head));
    se.env->CallVoidMethod(g_mlListener, g_midAudioSetup,
                           (jint)sample_rate, (jint)channels, (jint)samples_per_frame, head);
    se.env->DeleteLocalRef(head);
}

void jni_on_audio_opus(void*, const uint8_t* opus_packet, int length) {
    ScopedEnv se;
    if (!se.env || !g_mlListener || !g_midAudioOpus || !opus_packet || length <= 0) return;
    jbyteArray pkt = se.env->NewByteArray(length);
    if (!pkt) return;
    se.env->SetByteArrayRegion(pkt, 0, length, reinterpret_cast<const jbyte*>(opus_packet));
    se.env->CallVoidMethod(g_mlListener, g_midAudioOpus, pkt);
    se.env->DeleteLocalRef(pkt);
}

void jni_on_stage(void*, int stage, const char* stage_name, int error_code, bool completed) {
    ScopedEnv se;
    if (!se.env || !g_mlListener || !g_midStage) return;
    jstring jname = se.env->NewStringUTF(stage_name ? stage_name : "");
    se.env->CallVoidMethod(g_mlListener, g_midStage,
                           (jint)stage, jname, (jint)error_code, completed ? JNI_TRUE : JNI_FALSE);
    if (jname) se.env->DeleteLocalRef(jname);
}

void jni_on_terminated(void*, int error_code) {
    g_streamPath.store(0);
    ScopedEnv se;
    if (!se.env || !g_mlListener || !g_midTerminated) return;
    se.env->CallVoidMethod(g_mlListener, g_midTerminated, (jint)error_code);
}

void jni_on_conn_status(void*, int status) {
    ScopedEnv se;
    if (!se.env || !g_mlListener || !g_midConnStatus) return;
    se.env->CallVoidMethod(g_mlListener, g_midConnStatus, (jint)status);
}

void jni_on_rumble(void*, uint16_t controller_num, uint16_t low_freq, uint16_t high_freq) {
    ScopedEnv se;
    if (!se.env || !g_mlListener || !g_midRumble) return;
    se.env->CallVoidMethod(g_mlListener, g_midRumble,
                           (jint)controller_num, (jint)low_freq, (jint)high_freq);
}

void jni_on_hdr_mode(void*, bool enabled) {
    ScopedEnv se;
    if (!se.env || !g_mlListener || !g_midHdrMode) return;
    se.env->CallVoidMethod(g_mlListener, g_midHdrMode, enabled ? JNI_TRUE : JNI_FALSE);
}

void jni_on_motion_state(void*, uint16_t controller_num, uint8_t motion_type, uint16_t rate_hz) {
    ScopedEnv se;
    if (!se.env || !g_mlListener || !g_midMotionState) return;
    se.env->CallVoidMethod(g_mlListener, g_midMotionState,
                           (jint)controller_num, (jint)motion_type, (jint)rate_hz);
}

} // namespace

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void* /*reserved*/) {
    g_jvm = vm;
    return JNI_VERSION_1_6;
}

extern "C" {

JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeIsTailnetAvailable(
    JNIEnv*, jobject
) {
    std::lock_guard<std::mutex> lock(g_dlMutex);
    return ensureTailnetLoadedLocked() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeTailnetInit(
    JNIEnv* env, jobject, jstring rootDir, jstring deviceModel
) {
    std::lock_guard<std::mutex> lock(g_dlMutex);
    if (!ensureTailnetLoadedLocked()) {
        return env->NewStringUTF("{\"ok\":false,\"error\":\"libauroratailnet.so unavailable\"}");
    }
    const char* root = env->GetStringUTFChars(rootDir, nullptr);
    const char* model = env->GetStringUTFChars(deviceModel, nullptr);
    char* raw = g_fnInit(root, model);
    env->ReleaseStringUTFChars(rootDir, root);
    env->ReleaseStringUTFChars(deviceModel, model);

    std::string reply = raw ? raw : "{\"ok\":false,\"error\":\"null reply\"}";
    if (raw) g_fnFree(raw);
    return env->NewStringUTF(reply.c_str());
}

JNIEXPORT jstring JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeTailnetCall(
    JNIEnv* env, jobject, jstring requestJson
) {
    FnTailnetCall callFn = nullptr;
    FnTailnetFree freeFn = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_dlMutex);
        if (!ensureTailnetLoadedLocked()) {
            return env->NewStringUTF("{\"id\":null,\"ok\":false,\"result\":null,\"error\":\"tailnet unavailable\"}");
        }
        callFn = g_fnCall;
        freeFn = g_fnFree;
    }
    const char* req = env->GetStringUTFChars(requestJson, nullptr);
    char* raw = callFn(req);
    env->ReleaseStringUTFChars(requestJson, req);

    std::string reply = raw ? raw : "{\"id\":null,\"ok\":false,\"result\":null,\"error\":\"empty reply\"}";
    if (raw) freeFn(raw);
    return env->NewStringUTF(reply.c_str());
}

JNIEXPORT void JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeTailnetShutdown(
    JNIEnv*, jobject
) {
    std::lock_guard<std::mutex> lock(g_dlMutex);
    if (g_fnShutdown) {
        g_fnShutdown();
    }
}



JNIEXPORT void JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeTouchpadReset(
    JNIEnv*, jobject, jfloat sensitivity
) {
    std::lock_guard<std::mutex> lock(g_touchMutex);
    aurora_touchpad_init(&g_touchpad, sensitivity);
    g_touchInit = true;
}

JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeTouchpadStep(
    JNIEnv* env, jobject,
    jfloat deltaDpX, jfloat deltaDpY, jfloat dtMs,
    jint remoteWidth, jfloat stageWidthDp
) {
    std::lock_guard<std::mutex> lock(g_touchMutex);
    if (!g_touchInit) {
        aurora_touchpad_init(&g_touchpad, 1.35f);
        g_touchInit = true;
    }
    aurora_mouse_delta_t d = aurora_touchpad_step(&g_touchpad, deltaDpX, deltaDpY, dtMs, remoteWidth, stageWidthDp);
    jint vals[2] = { (jint)d.dx, (jint)d.dy };
    jintArray out = env->NewIntArray(2);
    env->SetIntArrayRegion(out, 0, 2, vals);
    return out;
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeTouchpadScroll(
    JNIEnv*, jobject,
    jfloat deltaDpY, jboolean naturalScroll
) {
    std::lock_guard<std::mutex> lock(g_touchMutex);
    if (!g_touchInit) {
        aurora_touchpad_init(&g_touchpad, 1.35f);
        g_touchInit = true;
    }
    return (jint)aurora_touchpad_scroll(&g_touchpad, deltaDpY, naturalScroll == JNI_TRUE);
}

/* --- Moonlight + WOL + vkplan JNI Exports --- */

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_prepareVideoFormat(JNIEnv*, jobject, jint format) {
    return aurora_ml_prepare_video_format(static_cast<uint32_t>(format));
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_commitVideoFormat(JNIEnv*, jobject, jint format, jint frame) {
    return aurora_ml_commit_video_format(static_cast<uint32_t>(format), static_cast<uint32_t>(frame));
}

JNIEXPORT jstring JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeGetLaunchQueryParams(
    JNIEnv* env, jobject
) {
    const char* q = aurora_ml_get_launch_query_params();
    return env->NewStringUTF(q ? q : "");
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeBuildVideoFormatMask(
    JNIEnv*, jobject,
    jint codecPref, jboolean hdr10, jboolean yuv444, jboolean hwAv1, jboolean hwHevc
) {
    return (jint)aurora_ml_build_video_format_mask(
        static_cast<aurora_codec_pref_t>(codecPref),
        hdr10 == JNI_TRUE,
        yuv444 == JNI_TRUE,
        hwAv1 == JNI_TRUE,
        hwHevc == JNI_TRUE);
}

JNIEXPORT jbyteArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeBuildOpusHead(
    JNIEnv* env, jobject, jint channels, jint sampleRate
) {
    uint8_t head[19];
    if (aurora_ml_build_opus_head(channels, sampleRate, head) != 19) return nullptr;
    jbyteArray out = env->NewByteArray(19);
    env->SetByteArrayRegion(out, 0, 19, reinterpret_cast<const jbyte*>(head));
    return out;
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeStreamBindings(JNIEnv*, jobject) {
    return g_streamBindings.load();
}

JNIEXPORT void JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeAllowNetwork(JNIEnv*, jobject, jlong path, jlong handle) {
    std::lock_guard<std::mutex> lock(g_pathMutex);
    g_allowedPath = path;
    g_allowedNetwork = static_cast<net_handle_t>(handle);
}

static bool bindMediaSocket(jlong path, int fd) {
    std::lock_guard<std::mutex> lock(g_pathMutex);
    return path && path == g_allowedPath && g_allowedNetwork && android_setsocknetwork(g_allowedNetwork, fd) == 0;
}

#ifndef NDEBUG
// Instrumentation supplies a fresh, unconnected UDP descriptor. Never starts a session.
JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_NetworkEgressTest_bindMediaProbe(JNIEnv*, jobject, jlong path, jint fd) {
    return bindMediaSocket(path, fd);
}
#endif

// Called only by the Android Moonlight and ENet targets before bind/connect.
// No process binding, no DNS changes and no retargeting an old session to a new network.
void aurora_android_bind_stream_socket(int fd, int family) {
    const auto path = g_streamPath.load();
    if (!path || fd < 0 || (family != AF_INET && family != AF_INET6)) return;
    const int saved = errno;
    const bool bound = bindMediaSocket(path, fd);
    g_streamBindings.fetch_or(bound ? 1 : 2);
    errno = saved;
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeStartMoonlightSession(
    JNIEnv* env, jobject,
    jstring address,
    jstring appVersion,
    jstring gfeVersion,
    jstring rtspUrl,
    jint serverCodecSupport,
    jint relayBasePort,
    jlong mediaPath,
    jint width,
    jint height,
    jint fps,
    jint bitrateKbps,
    jint clientRefreshX100,
    jint supportedFormats,
    jboolean hdrEnabled,
    jboolean yuv444Enabled,
    jboolean fullColorRange,
    jboolean surround51,
    jboolean remoteStream,
    jbyteArray riAesKey16,
    jbyteArray riAesIv16,
    jobject listener
) {
    std::lock_guard<std::mutex> lock(g_mlMutex);
    if (g_mlListener) {
        env->DeleteGlobalRef(g_mlListener);
        g_mlListener = nullptr;
    }
    if (listener) {
        g_mlListener = env->NewGlobalRef(listener);
        jclass cls = env->GetObjectClass(listener);
        g_midVideoSetup  = env->GetMethodID(cls, "onVideoSetup", "(IIII)V");
        g_midVideoFrame  = env->GetMethodID(cls, "onVideoFrame", "([BIZJIZI)I");
        g_midAudioSetup  = env->GetMethodID(cls, "onAudioSetup", "(III[B)V");
        g_midAudioOpus   = env->GetMethodID(cls, "onAudioOpus", "([B)V");
        g_midStage       = env->GetMethodID(cls, "onStageEvent", "(ILjava/lang/String;IZ)V");
        g_midTerminated  = env->GetMethodID(cls, "onTerminated", "(I)V");
        g_midConnStatus  = env->GetMethodID(cls, "onConnectionStatus", "(I)V");
        g_midRumble      = env->GetMethodID(cls, "onRumble", "(III)V");
        g_midHdrMode     = env->GetMethodID(cls, "onHdrMode", "(Z)V");
        g_midMotionState = env->GetMethodID(cls, "onMotionState", "(III)V");
        env->DeleteLocalRef(cls);
    }

    auto readStr = [env](jstring s) -> std::string {
        if (!s) return {};
        const char* chars = env->GetStringUTFChars(s, nullptr);
        std::string res = chars ? chars : "";
        if (chars) env->ReleaseStringUTFChars(s, chars);
        return res;
    };

    g_savedAddress    = readStr(address);
    g_savedAppVersion = readStr(appVersion);
    g_savedGfeVersion = readStr(gfeVersion);
    g_savedRtspUrl    = readStr(rtspUrl);

    aurora_ml_session_config_t cfg = {};
    cfg.address                 = g_savedAddress.c_str();
    cfg.app_version             = g_savedAppVersion.empty() ? nullptr : g_savedAppVersion.c_str();
    cfg.gfe_version             = g_savedGfeVersion.empty() ? nullptr : g_savedGfeVersion.c_str();
    cfg.rtsp_session_url        = g_savedRtspUrl.empty() ? nullptr : g_savedRtspUrl.c_str();
    cfg.server_codec_support    = serverCodecSupport;
    cfg.aurora_relay_base_port  = (uint16_t)relayBasePort;
    cfg.width                   = width;
    cfg.height                  = height;
    cfg.fps                     = fps;
    cfg.bitrate_kbps            = bitrateKbps;
    cfg.client_refresh_x100     = clientRefreshX100;
    cfg.supported_video_formats = supportedFormats;
    cfg.hdr_enabled             = hdrEnabled == JNI_TRUE;
    cfg.yuv444_enabled          = yuv444Enabled == JNI_TRUE;
    cfg.full_color_range        = fullColorRange == JNI_TRUE;
    cfg.surround_51             = surround51 == JNI_TRUE;
    cfg.remote_stream           = remoteStream == JNI_TRUE;
    cfg.require_all_encryption  = false;

    if (riAesKey16 && env->GetArrayLength(riAesKey16) >= 16) {
        env->GetByteArrayRegion(riAesKey16, 0, 16, reinterpret_cast<jbyte*>(cfg.ri_aes_key));
    }
    if (riAesIv16 && env->GetArrayLength(riAesIv16) >= 16) {
        env->GetByteArrayRegion(riAesIv16, 0, 16, reinterpret_cast<jbyte*>(cfg.ri_aes_iv));
    }

    aurora_ml_callbacks_t cbs = {};
    cbs.on_video_setup  = jni_on_video_setup;
    cbs.on_video_frame  = jni_on_video_frame;
    cbs.on_audio_setup  = jni_on_audio_setup;
    cbs.on_audio_opus   = jni_on_audio_opus;
    cbs.on_stage        = jni_on_stage;
    cbs.on_terminated   = jni_on_terminated;
    cbs.on_conn_status  = jni_on_conn_status;
    cbs.on_rumble       = jni_on_rumble;
    cbs.on_hdr_mode     = jni_on_hdr_mode;
    cbs.on_motion_state = jni_on_motion_state;

    g_streamBindings.store(0);
    g_streamPath.store(relayBasePort == 0 ? mediaPath : 0);
    const int result = aurora_ml_start_session(&cfg, &cbs, nullptr);
    if (result != 0) g_streamPath.store(0);
    return result;
}

JNIEXPORT void JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeStopMoonlightSession(
    JNIEnv* env, jobject
) {
    aurora_ml_stop_session();
    std::lock_guard<std::mutex> lock(g_mlMutex);
    g_streamPath.store(0);
    if (g_mlListener) {
        env->DeleteGlobalRef(g_mlListener);
        g_mlListener = nullptr;
    }
}

JNIEXPORT void JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeInterruptMoonlightSession(
    JNIEnv*, jobject
) {
    aurora_ml_interrupt_session();
}

JNIEXPORT void JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeRequestIdr(
    JNIEnv*, jobject
) {
    aurora_ml_request_idr();
}

JNIEXPORT jboolean JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeTouchAvailable(
    JNIEnv* env, jobject, jstring platform
) {
    const char* os = platform ? env->GetStringUTFChars(platform, nullptr) : nullptr;
    if (!os) return JNI_FALSE;
    const bool available = aurora_native_touch_available(os, aurora_ml_supports_native_touch());
    env->ReleaseStringUTFChars(platform, os);
    return available ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeSendMouseMove(
    JNIEnv*, jobject, jint dx, jint dy
) {
    return (jint)aurora_ml_send_mouse_move((int16_t)dx, (int16_t)dy);
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeSendMousePosition(
    JNIEnv*, jobject, jint x, jint y, jint refW, jint refH
) {
    return (jint)aurora_ml_send_mouse_position((int16_t)x, (int16_t)y, (int16_t)refW, (int16_t)refH);
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeSendMouseButton(
    JNIEnv*, jobject, jboolean pressed, jint button
) {
    return (jint)aurora_ml_send_mouse_button(pressed == JNI_TRUE, (int)button);
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeSendScrollHighRes(
    JNIEnv*, jobject, jint vertical, jint horizontal
) {
    return (jint)aurora_ml_send_scroll_highres((int16_t)vertical, (int16_t)horizontal);
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeSendTouch(
    JNIEnv*, jobject,
    jint eventType, jint pointerId, jfloat normX, jfloat normY,
    jfloat pressure, jfloat areaMajor, jfloat areaMinor, jint rotation
) {
    return (jint)aurora_ml_send_touch(
        (uint8_t)eventType, (uint32_t)pointerId, normX, normY,
        pressure, areaMajor, areaMinor, (uint16_t)rotation);
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeSendPen(
    JNIEnv*, jobject,
    jint eventType, jint toolType, jint penButtons,
    jfloat normX, jfloat normY, jfloat pressure,
    jfloat areaMajor, jfloat areaMinor, jint rotation, jint tilt
) {
    return (jint)aurora_ml_send_pen(
        (uint8_t)eventType, (uint8_t)toolType, (uint8_t)penButtons,
        normX, normY, pressure, areaMajor, areaMinor, (uint16_t)rotation, (uint8_t)tilt);
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeSendKey(
    JNIEnv*, jobject, jint vkCode, jboolean pressed, jint modifiers, jboolean nonNormalized
) {
    return (jint)aurora_ml_send_key(
        (int16_t)vkCode, pressed == JNI_TRUE, (uint8_t)modifiers, nonNormalized == JNI_TRUE);
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeSendUtf8(
    JNIEnv* env, jobject, jbyteArray text
) {
    // The wire protocol expects standard UTF-8, not JNI modified UTF-8.
    const jsize size = text ? env->GetArrayLength(text) : 0;
    if (size <= 0) return -1;
    jbyte* bytes = env->GetByteArrayElements(text, nullptr);
    if (!bytes) return -1;
    const int rc = aurora_ml_send_utf8(reinterpret_cast<const char*>(bytes), size);
    env->ReleaseByteArrayElements(text, bytes, JNI_ABORT);
    return static_cast<jint>(rc);
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeSendUnlockUtf8(
    JNIEnv* env, jobject, jbyteArray bytes
) {
    const jsize size = bytes ? env->GetArrayLength(bytes) : 0;
    if (size <= 0 || size > AU_MAX_SECRET_BYTES) return -1;
    char utf8[AU_MAX_SECRET_BYTES];
    env->GetByteArrayRegion(bytes, 0, size, reinterpret_cast<jbyte*>(utf8));
    int rc = -1;
    if (!env->ExceptionCheck() && aurora_unlock_valid_secret(utf8, size))
        rc = aurora_ml_send_utf8(utf8, size);
    for (volatile char* p = utf8; p != utf8 + size; ++p) *p = 0;
    return rc;
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeSendGamepad(
    JNIEnv*, jobject,
    jint controllerNum, jint activeMask, jint buttonFlags,
    jint leftTrigger, jint rightTrigger,
    jint lx, jint ly, jint rx, jint ry
) {
    return (jint)aurora_ml_send_gamepad(
        (int16_t)controllerNum, (int16_t)activeMask, (int32_t)buttonFlags,
        (uint8_t)leftTrigger, (uint8_t)rightTrigger,
        (int16_t)lx, (int16_t)ly, (int16_t)rx, (int16_t)ry);
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeSendGamepadMotion(
    JNIEnv*, jobject, jint controllerNum, jint motionType, jfloat x, jfloat y, jfloat z
) {
    return (jint)aurora_ml_send_gamepad_motion(
        (uint8_t)controllerNum, (uint8_t)motionType, x, y, z);
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeSendDisplayBarrier(
    JNIEnv*, jobject, jint generation, jint presentedFrame
) {
    return (jint)aurora_ml_send_display_barrier((uint32_t)generation, (uint32_t)presentedFrame);
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeAdaptiveTarget(
    JNIEnv* env, jobject, jbyteArray status, jint ceilingKbps
) {
    if (!status) return aurora_ml_adaptive_target(nullptr, 0, ceilingKbps);
    const auto size = env->GetArrayLength(status);
    auto* bytes = env->GetByteArrayElements(status, nullptr);
    if (!bytes) return 0;
    const int target = aurora_ml_adaptive_target(reinterpret_cast<const char*>(bytes), size, ceilingKbps);
    env->ReleaseByteArrayElements(status, bytes, JNI_ABORT);
    return target;
}

JNIEXPORT void JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeAdaptiveReset(JNIEnv*, jobject) {
    aurora_ml_adaptive_reset();
}

JNIEXPORT void JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeVideoDecoded(JNIEnv*, jobject, jint decodeUs) {
    if (decodeUs >= 0) aurora_ml_video_decoded(static_cast<uint32_t>(decodeUs));
}

JNIEXPORT jstring JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativePathLabel(
    JNIEnv* env, jobject, jstring value, jlong requestedMs, jlong nowMs
) {
    const char* raw = value ? env->GetStringUTFChars(value, nullptr) : nullptr;
    if (value && !raw) return nullptr;
    const char* label = aurora_ml_path_label(raw, requestedMs, nowMs);
    if (raw) env->ReleaseStringUTFChars(value, raw);
    return env->NewStringUTF(label);
}

JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeGetReceiveStats(
    JNIEnv* env, jobject
) {
    aurora_network_sample_t sample{};
    jint values[6 + AURORA_RTT_SAMPLES];
    if (!aurora_ml_performance(&sample, values + 6)) return nullptr;
    values[0] = sample.fpsHundredths;
    values[1] = sample.receivedKbps;
    values[2] = sample.rttMs;
    values[3] = sample.lossHundredths;
    values[4] = sample.decodeUs;
    values[5] = sample.poor;
    constexpr jsize count = sizeof(values) / sizeof(values[0]);
    jintArray out = env->NewIntArray(count);
    if (out) env->SetIntArrayRegion(out, 0, count, values);
    return out;
}

JNIEXPORT jintArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeGetRttInfo(
    JNIEnv* env, jobject
) {
    uint32_t rtt = 0, var = 0;
    if (!aurora_ml_get_rtt_info(&rtt, &var)) return nullptr;
    jint vals[2] = { (jint)rtt, (jint)var };
    jintArray out = env->NewIntArray(2);
    env->SetIntArrayRegion(out, 0, 2, vals);
    return out;
}

JNIEXPORT jbyteArray JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeBuildWolPacket(
    JNIEnv* env, jobject, jstring macStr
) {
    if (!macStr) return nullptr;
    const char* raw = env->GetStringUTFChars(macStr, nullptr);
    uint8_t mac[6];
    uint8_t pkt[AURORA_WOL_PACKET_SIZE];
    bool ok = aurora_wol_parse_mac(raw, mac) && aurora_wol_build_magic_packet(mac, pkt);
    env->ReleaseStringUTFChars(macStr, raw);
    if (!ok) return nullptr;
    jbyteArray out = env->NewByteArray(AURORA_WOL_PACKET_SIZE);
    env->SetByteArrayRegion(out, 0, AURORA_WOL_PACKET_SIZE, reinterpret_cast<const jbyte*>(pkt));
    return out;
}

JNIEXPORT jint JNICALL
Java_io_github_blowingwind05_aurora_core_AuroraNative_nativeResolveVkWheel(
    JNIEnv*, jobject, jfloat dxNorm, jfloat dyNorm, jfloat deadzone, jfloat sprintThreshold
) {
    return (jint)aurora_vk_wheel_resolve(dxNorm, dyNorm, deadzone, sprintThreshold);
}

} // extern "C"
