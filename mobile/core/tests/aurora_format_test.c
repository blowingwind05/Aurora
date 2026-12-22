// SPDX-License-Identifier: GPL-3.0-only
// Drive the real queue and depacketizer with short-header Sunshine frames.
#include "Limelight-internal.h"
#include "aurora_core.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>

static const uint8_t avc[] = {0,0,0,1,0x67,1, 0,0,0,1,0x68,2, 0,0,0,1,0x65,3};
static const uint8_t hevc[] = {0,0,0,1,0x40,1, 0,0,0,1,0x42,1, 0,0,0,1,0x44,1, 0,0,0,1,0x26,1};
static const uint8_t av1[] = {0x12,0,0x0a,1,2,3};

static void send_packet(unsigned index, unsigned spi, uint8_t flags, const uint8_t* data, size_t size) {
    const size_t length = sizeof(RTP_PACKET) + sizeof(NV_VIDEO_PACKET) + size;
    PRTP_PACKET packet = calloc(1, length + 8 + sizeof(RTPV_QUEUE_ENTRY));
    assert(packet);
    PNV_VIDEO_PACKET video = (PNV_VIDEO_PACKET)(packet + 1);
    video->streamPacketIndex = spi << 8;
    video->frameIndex = index;
    video->flags = flags | FLAG_CONTAINS_PIC_DATA;
    memcpy(video + 1, data, size);
    // queueRtpPacket takes ownership of both packet and entry.
    PRTPV_QUEUE_ENTRY entry = (PRTPV_QUEUE_ENTRY)((uint8_t*)packet + ((length + 7) & ~(size_t)7));
    entry->packet = packet;
    entry->length = (int)length;
    entry->receiveTimeMs = index;
    queueRtpPacket(entry);
}

static void send_frame(unsigned index, uint32_t marker, bool idr, const uint8_t* data, size_t size) {
    uint8_t header[64] = {1};
    assert(size <= sizeof(header) - 8);
    header[3] = idr ? 2 : 1;
    header[4] = (uint8_t)(size + 8);
    header[6] = (uint8_t)marker;
    header[7] = (uint8_t)(marker >> 8);
    memcpy(header + 8, data, size);
    send_packet(index, index - 1, FLAG_SOF | FLAG_EOF, header, size + 8);
}

static void expect_frame(int index, uint32_t format, int type, int firstBuffer) {
    VIDEO_FRAME_HANDLE handle;
    PDECODE_UNIT du;
    assert(LiPollNextVideoFrame(&handle, &du));
    assert(du->frameNumber == index && du->videoFormat == format);
    assert(du->frameType == type && du->bufferList->bufferType == firstBuffer);
    LiCompleteVideoFrame(handle, DR_OK);
}

// Optional real bitstream run. All frames share a single depacketizer and
// control stream. The companion Python test checks the decoded pixel formats.
static void real_frames(FILE* source, FILE* frames) {
    static uint8_t data[65535];
    unsigned index = 1;
    for (;;) {
        uint32_t format, length;
        if (fread(&format, sizeof(format), 1, source) != 1) break;
        assert(fread(&length, sizeof(length), 1, source) == 1);
        assert(aurora_video_base_format(format) && length && length <= sizeof(data) - 8);
        assert(fread(data + 8, 1, length, source) == length);
        assert(aurora_ml_prepare_video_format(format) == 0);
        if (index % 2) assert(aurora_ml_commit_video_format(format, index) == 0);
        data[0] = 1;
        data[3] = 2;
        data[4] = (uint8_t)(length + 8);
        data[5] = (uint8_t)((length + 8) >> 8);
        data[6] = (uint8_t)format;
        data[7] = (uint8_t)(format >> 8);
        send_packet(index, index - 1, FLAG_SOF | FLAG_EOF, data, length + 8);
        if (!(index % 2)) assert(aurora_ml_commit_video_format(format, index) == 0);
        VIDEO_FRAME_HANDLE handle;
        PDECODE_UNIT du;
        assert(LiPollNextVideoFrame(&handle, &du));
        assert(du->frameNumber == (int)index && du->videoFormat == format && du->frameType == FRAME_TYPE_IDR);
        uint32_t count = du->fullLength;
        assert(fwrite(&format, sizeof(format), 1, frames) == 1);
        assert(fwrite(&count, sizeof(count), 1, frames) == 1);
        for (PLENTRY p = du->bufferList; p; p = p->next) {
            assert(fwrite(p->data, 1, p->length, frames) == (size_t)p->length);
            count -= p->length;
        }
        assert(!count);
        LiCompleteVideoFrame(handle, DR_OK);
        ++index;
    }
    assert(index > 1 && feof(source));
}

static void check_launch_sdp(void) {
    static const struct {
        int described, capability;
        uint32_t wire;
    } cases[] = {
        {VIDEO_FORMAT_H264, SCM_H264_HIGH8_444, AURORA_VF_H264_HIGH8_444},
        {VIDEO_FORMAT_H265, SCM_HEVC_REXT8_444, AURORA_VF_H265_REXT8_444},
        {VIDEO_FORMAT_H265, SCM_HEVC_REXT10_444, AURORA_VF_H265_REXT10_444},
        {VIDEO_FORMAT_AV1_MAIN8, SCM_AV1_HIGH8_444, AURORA_VF_AV1_HIGH8_444},
        {VIDEO_FORMAT_AV1_MAIN8, SCM_AV1_HIGH10_444, AURORA_VF_AV1_HIGH10_444},
    };
    RemoteAddr.ss_family = AF_INET;
    RtspPortNumber = 48010;
    VideoPortNumber = 47998;
    LiInitializeStreamConfiguration(&StreamConfig);
    StreamConfig.streamingRemotely = STREAM_CFG_LOCAL;
    StreamConfig.width = 1920;
    StreamConfig.height = 1080;
    StreamConfig.fps = 60;
    StreamConfig.bitrate = 10000;
    StreamConfig.packetSize = 1024;
    StreamConfig.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
    StreamConfig.supportedVideoFormats = VIDEO_FORMAT_H264;
    int length = 0;
    assert(!StreamConfig.auroraYuv444);
    assert(auroraInitialVideoFormat(VIDEO_FORMAT_H264, SCM_H264_HIGH8_444) == VIDEO_FORMAT_H264);
    char* sdp = getSdpPayloadForStreamConfig(14, &length);
    assert(sdp && length && !strstr(sdp, "chromaSamplingType"));
    free(sdp);
    StreamConfig.auroraYuv444 = true;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const uint32_t wire = cases[i].wire;
        const int base = (int)aurora_video_base_format(wire);
        StreamConfig.supportedVideoFormats = base;
        assert(aurora_video_formats_for_server(cases[i].capability) == wire);
        assert(!auroraInitialVideoFormat(cases[i].described, ~cases[i].capability));
        assert(!auroraInitialVideoFormat(base == VIDEO_FORMAT_H264 ? VIDEO_FORMAT_H265 : VIDEO_FORMAT_H264,
                                         cases[i].capability));
        NegotiatedVideoFormat = auroraInitialVideoFormat(cases[i].described, cases[i].capability);
        assert(NegotiatedVideoFormat == (int)wire);
        sdp = getSdpPayloadForStreamConfig(14, &length);
        assert(sdp && strstr(sdp, "a=x-ss-video[0].chromaSamplingType:1 \r\n"));
        assert(strstr(sdp, aurora_video_format_hdr(wire) ?
                      "a=x-nv-video[0].dynamicRangeMode:1 " : "a=x-nv-video[0].dynamicRangeMode:0 "));
        free(sdp);
        initializeVideoDepacketizer(1024);
        if (wire & VIDEO_FORMAT_MASK_H264) send_frame(1, 0, true, avc, sizeof(avc));
        else if (wire & VIDEO_FORMAT_MASK_H265) send_frame(1, 0, true, hevc, sizeof(hevc));
        else send_frame(1, 0, true, av1, sizeof(av1));
        expect_frame(1, wire, FRAME_TYPE_IDR, wire & VIDEO_FORMAT_MASK_H264 ? BUFFER_TYPE_SPS :
                     wire & VIDEO_FORMAT_MASK_H265 ? BUFFER_TYPE_VPS : BUFFER_TYPE_PICDATA);
        destroyVideoDepacketizer();
    }
    StreamConfig.supportedVideoFormats = VIDEO_FORMAT_H264 | VIDEO_FORMAT_H265;
    assert(!auroraInitialVideoFormat(VIDEO_FORMAT_H265, SCM_HEVC_REXT8_444));
    StreamConfig.supportedVideoFormats = VIDEO_FORMAT_H264;
    AppVersionQuad[3] = 0;
    assert(!auroraInitialVideoFormat(VIDEO_FORMAT_H264, SCM_H264_HIGH8_444));
    AppVersionQuad[3] = -1;
    LiInitializeStreamConfiguration(&StreamConfig);
    NegotiatedVideoFormat = VIDEO_FORMAT_H264;
}

int main(int argc, char** argv) {
    AppVersionQuad[0] = 7;
    AppVersionQuad[1] = 1;
    AppVersionQuad[2] = 431;
    AppVersionQuad[3] = -1;
    NegotiatedVideoFormat = VIDEO_FORMAT_H264;
    assert(initializeControlStream() == 0);
    if (argc == 3) {
        FILE* source = fopen(argv[1], "rb");
        FILE* frames = fopen(argv[2], "wb");
        assert(source && frames);
        initializeVideoDepacketizer(65535);
        real_frames(source, frames);
        destroyVideoDepacketizer();
        destroyControlStream();
        fclose(source);
        fclose(frames);
        return 0;
    }
    check_launch_sdp();
    initializeVideoDepacketizer(1024);
    for (uint32_t bit = 1; bit <= 0x10000; bit <<= 1) {
        if (!(bit & AURORA_VF_ALL)) assert(aurora_ml_prepare_video_format(bit) == -1);
    }
    const uint32_t h = AURORA_VF_H265_REXT10_444, a = AURORA_VF_AV1_MAIN8;
    // Reserved bytes have no effect unless the application opts in.
    send_frame(1, a, true, avc, sizeof(avc));
    assert(aurora_ml_prepare_video_format(a | h) == -1);
    assert(aurora_ml_prepare_video_format(2) == -1);
    assert(aurora_ml_prepare_video_format(h) == 0);
    assert(aurora_ml_commit_video_format(a, 2) == -1);
    send_frame(2, 0, true, avc, sizeof(avc));
    send_frame(3, h, true, hevc, sizeof(hevc));
    assert(aurora_ml_commit_video_format(h, 3) == 0);
    assert(aurora_ml_commit_video_format(h, 4) == -1);
    // Old frames still use their own validation after the new codec arrives.
    expect_frame(1, VIDEO_FORMAT_H264, FRAME_TYPE_IDR, BUFFER_TYPE_SPS);
    expect_frame(2, VIDEO_FORMAT_H264, FRAME_TYPE_IDR, BUFFER_TYPE_SPS);
    expect_frame(3, h, FRAME_TYPE_IDR, BUFFER_TYPE_VPS);
    assert(aurora_ml_prepare_video_format(a) == 0);
    assert(aurora_ml_commit_video_format(a, 5) == 0);
    send_frame(4, a, true, av1, sizeof(av1));
    send_frame(5, a, false, av1, sizeof(av1));
    assert(LiGetPendingVideoFrames() == 0);
    send_frame(6, a, true, av1, sizeof(av1));
    send_frame(7, a, false, av1, sizeof(av1));
    expect_frame(6, a, FRAME_TYPE_IDR, BUFFER_TYPE_PICDATA);
    expect_frame(7, a, FRAME_TYPE_PFRAME, BUFFER_TYPE_PICDATA);
    assert(aurora_ml_prepare_video_format(h) == 0);
    assert(aurora_ml_prepare_video_format(0) == 0);
    assert(aurora_ml_commit_video_format(h, 8) == -1);
    send_frame(8, h, true, hevc, sizeof(hevc));
    assert(LiGetPendingVideoFrames() == 0);
    assert(aurora_ml_prepare_video_format(VIDEO_FORMAT_H264) == 0);
    assert(aurora_ml_commit_video_format(VIDEO_FORMAT_H264, 9) == 0);
    send_frame(9, VIDEO_FORMAT_H264, true, avc, sizeof(avc));
    expect_frame(9, VIDEO_FORMAT_H264, FRAME_TYPE_IDR, BUFFER_TYPE_SPS);
    // Same codec, different chroma. Do not infer HDR from the VF bit.
    assert(aurora_ml_prepare_video_format(AURORA_VF_H264_HIGH8_444) == 0);
    send_frame(10, AURORA_VF_H264_HIGH8_444, true, avc, sizeof(avc));
    expect_frame(10, AURORA_VF_H264_HIGH8_444, FRAME_TYPE_IDR, BUFFER_TYPE_SPS);
    assert(aurora_ml_commit_video_format(AURORA_VF_H264_HIGH8_444, 10) == 0);
    // Cancelling and staging the same target between fragments must not
    // admit the retired request's IDR into the new decoder.
    const uint8_t first[] = {1,0,0,2,6,0,0,0x10,0x12,0};
    assert(aurora_ml_prepare_video_format(a) == 0);
    send_packet(11, 10, FLAG_SOF, first, sizeof(first));
    assert(aurora_ml_prepare_video_format(0) == 0);
    assert(aurora_ml_prepare_video_format(a) == 0);
    send_packet(11, 11, FLAG_EOF, av1, sizeof(av1));
    assert(LiGetPendingVideoFrames() == 0);
    send_packet(12, 12, FLAG_SOF, first, sizeof(first));
    assert(aurora_ml_commit_video_format(a, 12) == 0);
    send_packet(12, 13, FLAG_EOF, av1, sizeof(av1));
    expect_frame(12, a, FRAME_TYPE_IDR, BUFFER_TYPE_PICDATA);
    for (uint32_t bit = 1; bit <= 0x8000; bit <<= 1) {
        if (bit & AURORA_VF_ALL) assert(aurora_ml_prepare_video_format(bit) == 0);
    }
    destroyVideoDepacketizer();
    assert(aurora_ml_commit_video_format(VIDEO_FORMAT_H264, 9) == -1);
    AppVersionQuad[3] = 0;
    initializeVideoDepacketizer(1024);
    assert(aurora_ml_prepare_video_format(h) == -1);
    send_frame(1, h, true, avc, sizeof(avc));
    expect_frame(1, VIDEO_FORMAT_H264, FRAME_TYPE_IDR, BUFFER_TYPE_SPS);
    destroyVideoDepacketizer();
    destroyControlStream();
    return 0;
}
