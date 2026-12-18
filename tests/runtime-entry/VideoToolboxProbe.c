#if 0
# SPDX-License-Identifier: GPL-3.0-only
# From the repository root run: sh tests/runtime-entry/VideoToolboxProbe.c
set -eu
tmp=$(mktemp -d "${TMPDIR:-/tmp}/aurora-vt.XXXXXXXX")
trap 'rm -f "$tmp/probe"; rmdir "$tmp"' EXIT
xcrun clang -std=c11 -O2 -Wall -Wextra "$0" -framework VideoToolbox -framework CoreMedia -framework CoreVideo -framework CoreFoundation -o "$tmp/probe"
"$tmp/probe"
exit $?
#endif
#include <VideoToolbox/VideoToolbox.h>
#include <CoreVideo/CoreVideo.h>
#include <CoreMedia/CoreMedia.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

typedef struct {
    atomic_int frames, dropped, errors;
    atomic_llong bytes;
} Stats;

static void output(void *opaque, void *ref, OSStatus status, VTEncodeInfoFlags flags, CMSampleBufferRef sample) {
    (void)opaque;
    Stats *s = ref;
    if (status) ++s->errors;
    else if (!sample || (flags & kVTEncodeInfo_FrameDropped)) ++s->dropped;
    else {
        ++s->frames;
        s->bytes += CMSampleBufferGetTotalSampleSize(sample);
    }
}

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static int readNumber(VTCompressionSessionRef session, CFStringRef key) {
    CFTypeRef value = NULL;
    int n = -1;
    if (!VTSessionCopyProperty(session, key, NULL, &value) && value) {
        if (CFGetTypeID(value) == CFNumberGetTypeID())
            CFNumberGetValue((CFNumberRef)value, kCFNumberIntType, &n);
        CFRelease(value);
    }
    return n;
}

static OSStatus setNumber(VTCompressionSessionRef session, CFStringRef key, int n) {
    CFNumberRef value = CFNumberCreate(NULL, kCFNumberIntType, &n);
    OSStatus rc = VTSessionSetProperty(session, key, value);
    CFRelease(value);
    return rc;
}

static CVPixelBufferRef picture(unsigned index) {
    CVPixelBufferRef image = NULL;
    if (CVPixelBufferCreate(NULL, 1280, 720, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, NULL, &image)) return NULL;
    if (CVPixelBufferLockBaseAddress(image, 0)) { CFRelease(image); return NULL; }
    for (size_t plane = 0; plane < 2; ++plane) {
        uint8_t *base = CVPixelBufferGetBaseAddressOfPlane(image, plane);
        size_t stride = CVPixelBufferGetBytesPerRowOfPlane(image, plane);
        for (size_t y = 0; y < CVPixelBufferGetHeightOfPlane(image, plane); ++y) {
            for (unsigned x = 0; x < 1280; ++x) {
                unsigned v = (x + index * 5) ^ ((unsigned)y * 31 + index);
                base[y * stride + x] = plane ? 128 : 16 + (v * 37 % 220);
            }
        }
    }
    CVPixelBufferUnlockBaseAddress(image, 0);
    return image;
}

static int probe(CMVideoCodecType codec, const char *name) {
    const void *key = kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder;
    const void *yes = kCFBooleanTrue;
    CFDictionaryRef spec = CFDictionaryCreate(NULL, &key, &yes, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    VTCompressionSessionRef session = NULL;
    OSStatus rc = VTCompressionSessionCreate(NULL, 1280, 720, codec, spec, NULL, NULL, output, NULL, &session);
    CFRelease(spec);
    printf("\n%s hardware create=%d\n", name, (int)rc);
    if (rc) return 1;
    OSStatus realtime = VTSessionSetProperty(session, kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
    OSStatus reorder = VTSessionSetProperty(session, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
    printf("realTime=%d noReorder=%d\n", (int)realtime, (int)reorder);
    const struct { int fps, bps; } steps[] = {
        {60,8000000}, {60,2000000}, {60,8000000}, {30,8000000},
        {120,8000000}, {144,8000000}, {60,8000000}
    };
    enum { count = sizeof steps / sizeof steps[0], seconds = 3 };
    Stats stats[count] = {0};
    int failed = 0;
    int64_t pts = 0;
    for (int i = 0; i < count; ++i) {
        int fps = steps[i].fps, bps = steps[i].bps;
        OSStatus rate = setNumber(session, kVTCompressionPropertyKey_AverageBitRate, bps);
        OSStatus cadence = setNumber(session, kVTCompressionPropertyKey_ExpectedFrameRate, fps);
        if (!i && (rc = VTCompressionSessionPrepareToEncodeFrames(session))) {
            printf("prepare=%d\n", (int)rc);
            failed = 1;
            break;
        }
        Stats *s = &stats[i];
        const double start = now();
        for (int j = 0; j < seconds * fps; ++j) {
            double wait = start + (double)j / fps - now();
            if (wait > 0) {
                struct timespec duration = {0, (long)(wait * 1e9)};
                nanosleep(&duration, NULL);
            }
            CVPixelBufferRef frame = picture(j);
            if (!frame) { ++s->errors; break; }
            rc = VTCompressionSessionEncodeFrame(session, frame, CMTimeMake(pts, 720),
                CMTimeMake(720 / fps, 720), NULL, s, NULL);
            CFRelease(frame);
            pts += 720 / fps;
            if (rc) { printf("encode=%d\n", (int)rc); ++s->errors; break; }
        }
        rc = VTCompressionSessionCompleteFrames(session, kCMTimeInvalid);
        int readRate = readNumber(session, kVTCompressionPropertyKey_AverageBitRate);
        int readFps = readNumber(session, kVTCompressionPropertyKey_ExpectedFrameRate);
        printf("target=%d/%d set=%d/%d read=%d/%d frames=%d/%d dropped=%d errors=%d drain=%d output=%.2f Mbps wall=%.1f fps\n",
               bps, fps, (int)rate, (int)cadence, readRate, readFps, (int)s->frames, seconds * fps,
               (int)s->dropped, (int)s->errors, (int)rc, (double)s->bytes * 8 / seconds / 1e6, s->frames / (now() - start));
        fflush(stdout);
        if (rc || rate || cadence || readRate != bps || readFps != fps || s->errors || !s->frames) failed = 1;
    }
    VTCompressionSessionInvalidate(session);
    CFRelease(session);
    return failed;
}

int main(void) {
    int h264 = probe(kCMVideoCodecType_H264, "H264");
    int hevc = probe(kCMVideoCodecType_HEVC, "HEVC");
    return h264 || hevc;
}
