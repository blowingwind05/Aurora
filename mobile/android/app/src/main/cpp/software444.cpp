// SPDX-License-Identifier: GPL-3.0-only
#include <android/log.h>
#include <android/native_window_jni.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <new>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/cpu.h>
}

namespace {
constexpr jlong waiting = -1;
constexpr jlong failed = -2;

void warn(const char *stage, int code) {
    __android_log_print(ANDROID_LOG_WARN, "Aurora444", "%s (%d)", stage, code);
}

// EGL_DEFAULT_DISPLAY is shared with other renderers in the process. Initialize
// it once and only release our private surface/context on decoder teardown.
EGLDisplay processDisplay() {
    static std::mutex mutex;
    static EGLDisplay display = EGL_NO_DISPLAY;
    std::lock_guard<std::mutex> lock(mutex);
    if (display == EGL_NO_DISPLAY) {
        EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (d != EGL_NO_DISPLAY && eglInitialize(d, nullptr, nullptr)) display = d;
    }
    return display;
}

// Calls are serialized by the stream engine, but can move between threads.
// Never leave the window current on a callback thread or steal its prior context.
class Binding {
    EGLDisplay prior = eglGetCurrentDisplay();
    EGLContext context = eglGetCurrentContext();
    EGLSurface draw = eglGetCurrentSurface(EGL_DRAW);
    EGLSurface read = eglGetCurrentSurface(EGL_READ);
    EGLDisplay display;
public:
    bool bound;
    Binding(EGLDisplay d, EGLSurface s, EGLContext c)
        : display(d), bound(eglMakeCurrent(d, s, s, c) == EGL_TRUE) {
        if (!bound) warn("eglMakeCurrent", eglGetError());
    }
    bool release() {
        if (!bound) return false;
        bound = false;
        if (eglMakeCurrent(prior == EGL_NO_DISPLAY ? display : prior, draw, read, context))
            return true;
        warn("restore EGL binding", eglGetError());
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        return false;
    }
    ~Binding() { if (bound) release(); }
};

constexpr char vertex[] = R"(#version 300 es
out highp vec2 uv;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
    uv = vec2(p.x, 1.0 - p.y);
}
)";
constexpr char fragment[] = R"(#version 300 es
precision highp float;
in highp vec2 uv;
uniform highp sampler2D planeY, planeU, planeV;
uniform mat3 conversion;
uniform vec3 offset;
out vec4 color;
void main() {
    vec3 yuv = vec3(texture(planeY, uv).r, texture(planeU, uv).r, texture(planeV, uv).r);
    color = vec4(conversion * (yuv - offset), 1.0);
}
)";

bool attach(GLuint program, GLenum type, const char *source) {
    GLuint shader = glCreateShader(type);
    if (!shader) return false;
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok) glAttachShader(program, shader);
    else {
        char log[512] = {};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        warn(log, type);
    }
    glDeleteShader(shader);
    return ok != 0;
}

bool is444(AVPixelFormat format) {
    return format == AV_PIX_FMT_YUV444P || format == AV_PIX_FMT_YUVJ444P;
}

AVPixelFormat select444(AVCodecContext *, const AVPixelFormat *formats) {
    for (; *formats != AV_PIX_FMT_NONE; ++formats)
        if (is444(*formats)) return *formats;
    return AV_PIX_FMT_NONE;
}

// Column-major Y'CbCr -> R'G'B'. Use the stream's VUI even when it changes
// between pictures. Unspecified HD desktop streams default to limited BT.709.
bool setConversion(const AVFrame &frame, GLint matrix, GLint offset) {
    float kr, kb;
    switch (frame.colorspace) {
        case AVCOL_SPC_BT470BG:
        case AVCOL_SPC_SMPTE170M: kr = .299f; kb = .114f; break;
        case AVCOL_SPC_FCC: kr = .30f; kb = .11f; break;
        case AVCOL_SPC_SMPTE240M: kr = .212f; kb = .087f; break;
        case AVCOL_SPC_BT2020_NCL: kr = .2627f; kb = .0593f; break;
        case AVCOL_SPC_UNSPECIFIED:
        case AVCOL_SPC_BT709: kr = .2126f; kb = .0722f; break;
        default: return false;
    }
    const bool full = frame.color_range == AVCOL_RANGE_JPEG || frame.format == AV_PIX_FMT_YUVJ444P;
    const float y = full ? 1.f : 255.f / 219.f;
    const float c = full ? 1.f : 255.f / 224.f;
    const float kg = 1.f - kr - kb;
    const float u = 2.f * (1.f - kb) * c;
    const float v = 2.f * (1.f - kr) * c;
    const GLfloat coefficients[] = {y, y, y, 0.f, -kb * u / kg, u, v, -kr * v / kg, 0.f};
    glUniformMatrix3fv(matrix, 1, GL_FALSE, coefficients);
    glUniform3f(offset, full ? 0.f : 16.f / 255.f, 128.f / 255.f, 128.f / 255.f);
    return true;
}

class Decoder {
    AVCodecContext *codec = nullptr;
    AVPacket *packet = nullptr;
    AVFrame *frame = nullptr;
    ANativeWindow *window = nullptr;
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    int width, height;
    GLint matrix = -1, offset = -1;

    bool initGL() {
        Binding current(display, surface, context);
        if (!current.bound) return false;
        GLuint program = glCreateProgram();
        if (!program || !attach(program, GL_VERTEX_SHADER, vertex) ||
            !attach(program, GL_FRAGMENT_SHADER, fragment)) return false;
        glLinkProgram(program);
        GLint linked = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) return false;
        glUseProgram(program);
        matrix = glGetUniformLocation(program, "conversion");
        offset = glGetUniformLocation(program, "offset");
        const char *names[] = {"planeY", "planeU", "planeV"};
        GLuint textures[3];
        glGenTextures(3, textures);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        for (int i = 0; i < 3; ++i) {
            glUniform1i(glGetUniformLocation(program, names[i]), i);
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, textures[i]);
            glTexStorage2D(GL_TEXTURE_2D, 1, GL_R8, width, height);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        glDisable(GL_DITHER);
        return glGetError() == GL_NO_ERROR && current.release();
    }

    bool present() {
        Binding current(display, surface, context);
        if (!current.bound) return false;
        EGLint w, h;
        if (!eglQuerySurface(display, surface, EGL_WIDTH, &w) ||
            !eglQuerySurface(display, surface, EGL_HEIGHT, &h) || w <= 0 || h <= 0 ||
            !setConversion(*frame, matrix, offset)) return false;
        glViewport(0, 0, w, h);
        for (int i = 0; i < 3; ++i) {
            if (!frame->data[i] || frame->linesize[i] < width) return false;
            glActiveTexture(GL_TEXTURE0 + i);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, frame->linesize[i]);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height,
                            GL_RED, GL_UNSIGNED_BYTE, frame->data[i]);
        }
        glDrawArrays(GL_TRIANGLES, 0, 3);
        const GLenum error = glGetError();
        if (error != GL_NO_ERROR) {
            warn("GLES draw", error);
            return false;
        }
        if (!eglSwapBuffers(display, surface)) {
            warn("eglSwapBuffers", eglGetError());
            return false;
        }
        return current.release();
    }

public:
    Decoder(int w, int h) : width(w), height(h) {}
    ~Decoder() {
        // Nothing is shared. Destroying the context frees the entire GL state.
        // Disconnect the producer before returning the Surface to MediaCodec.
        if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
        if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
        if (window) ANativeWindow_release(window);
        av_frame_free(&frame);
        av_packet_free(&packet);
        avcodec_free_context(&codec);
    }

    bool init(JNIEnv *env, jobject target) {
        const AVCodec *hevc = avcodec_find_decoder(AV_CODEC_ID_HEVC);
        if (!hevc || !(codec = avcodec_alloc_context3(hevc)) ||
            !(packet = av_packet_alloc()) || !(frame = av_frame_alloc())) return false;
        codec->get_format = select444;
        codec->max_pixels = int64_t((width + 63) & ~63) * ((height + 63) & ~63);
        codec->thread_count = std::min(6, std::max(1, av_cpu_count() - 1));
        codec->thread_type = FF_THREAD_SLICE;
        codec->flags |= AV_CODEC_FLAG_LOW_DELAY;
        const int status = avcodec_open2(codec, hevc, nullptr);
        if (status < 0) {
            warn("open HEVC", status);
            return false;
        }

        window = ANativeWindow_fromSurface(env, target);
        if (!window) return false;
        display = processDisplay();
        if (display == EGL_NO_DISPLAY) return false;
        const EGLint attrs[] = {
            EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE
        };
        EGLConfig config;
        EGLint count = 0;
        if (!eglChooseConfig(display, attrs, &config, 1, &count) || !count) return false;
        const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
        context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
        if (context == EGL_NO_CONTEXT) return false;
        surface = eglCreateWindowSurface(display, config, window, nullptr);
        return surface != EGL_NO_SURFACE && initGL();
    }

    jlong decode(JNIEnv *env, jbyteArray bytes, jint number) {
        const jsize size = env->GetArrayLength(bytes);
        // av_new_packet supplies zeroed AV_INPUT_BUFFER_PADDING_SIZE bytes.
        if (size <= 0 || av_new_packet(packet, size) < 0) return failed;
        env->GetByteArrayRegion(bytes, 0, size, reinterpret_cast<jbyte *>(packet->data));
        if (env->ExceptionCheck()) {
            av_packet_unref(packet);
            return failed;
        }
        packet->pts = static_cast<uint32_t>(number);
        const int status = avcodec_send_packet(codec, packet);
        av_packet_unref(packet);
        if (status < 0) {
            warn("send HEVC", status);
            return failed;
        }
        jlong presented = waiting;
        for (;;) {
            const int result = avcodec_receive_frame(codec, frame);
            if (result == AVERROR(EAGAIN)) return presented;
            if (result < 0) {
                warn("receive HEVC", result);
                return failed;
            }
            // One complete Annex B access unit per JNI call. Report only an
            // actual output PTS, including delayed frames and uint32 wrap.
            const jlong pts = frame->pts;
            const bool ok = pts >= 0 && pts <= UINT32_MAX &&
                is444(static_cast<AVPixelFormat>(frame->format)) &&
                frame->width == width && frame->height == height &&
                !(frame->flags & AV_FRAME_FLAG_CORRUPT) && !frame->decode_error_flags &&
                frame->color_trc != AVCOL_TRC_SMPTE2084 && frame->color_trc != AVCOL_TRC_ARIB_STD_B67 &&
                present();
            av_frame_unref(frame);
            if (!ok) return failed;
            presented = pts;
        }
    }
};
} // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_io_github_blowingwind05_aurora_media_Software444_create(
        JNIEnv *env, jobject, jobject surface, jint width, jint height) {
    if (!surface || width <= 0 || height <= 0 || width > 16384 || height > 16384) return 0;
    std::unique_ptr<Decoder> decoder(new (std::nothrow) Decoder(width, height));
    if (!decoder || !decoder->init(env, surface)) {
        warn("init HEVC 444 renderer", eglGetError());
        return 0;
    }
    return reinterpret_cast<jlong>(decoder.release());
}

extern "C" JNIEXPORT jlong JNICALL
Java_io_github_blowingwind05_aurora_media_Software444_decode(
        JNIEnv *env, jobject, jlong handle, jbyteArray data, jint frameNumber) {
    if (!handle || !data) return failed;
    return reinterpret_cast<Decoder *>(handle)->decode(env, data, frameNumber);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_blowingwind05_aurora_media_Software444_destroy(
        JNIEnv *, jobject, jlong handle) {
    delete reinterpret_cast<Decoder *>(handle);
}
