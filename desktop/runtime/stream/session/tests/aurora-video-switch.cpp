// SPDX-License-Identifier: GPL-3.0-only
// Build with AURORA_STREAM_RUNTIME, Limelight headers and aurora_display_wire.c.
#include "../aurora-display-barrier.h"
#include "../aurora-video-format.h"
#include <cassert>
#include <cstring>
#include <string>

int main()
{
    using namespace Aurora;
    using Command = DisplayControlReader::Command;
    using Decision = VideoFormatInput::Decision;
    DisplayControlReader reader;
    VideoFormat parsed{};
    int calls = 0;
    const auto feed = [&](std::string_view bytes) {
        reader.feed(bytes, [&](Command cmd, uint32_t width, uint32_t height, uint32_t fps,
                               uint32_t chroma = 0, uint32_t format = 0) {
            assert(cmd == Command::PrepareVideoFormat);
            ++calls;
            parsed = {width, height, fps, chroma, format};
        });
    };
    const std::string prepare = std::string(VideoFormatPrepare) + "1920,1080,60";
    feed(prepare + ",44");
    assert(!calls);
    feed("4,2048\n");
    assert(calls == 1 && parsed.valid() && parsed.format == AURORA_VF_H265_REXT10_444);
    assert(aurora_video_base_format(parsed.format) == VIDEO_FORMAT_H265_MAIN10);
    aurora_display_query_t query{};
    assert(aurora_display_query_build_format("configure", 7, parsed.width, parsed.height,
                                             parsed.fps, parsed.chroma, parsed.format, &query));
    assert(!std::strcmp(query.query, "operation=configure&id=7&width=1920&height=1080&fps=60&chroma=444&format=2048"));
    assert(!aurora_display_query_build_format("configure", 7, 1920, 1080, 60, 420, parsed.format, &query));
    assert(!aurora_display_query_build_format("cadence", 7, 1920, 1080, 60, 444, parsed.format, &query));
    for (auto bad : {",444,0", ",444,01024", ",420,257", ",420,1,1", ",,512", ",444,4294967296"}) {
        feed(prepare + bad + "\n");
        assert(!parsed.valid());
    }
    feed(prepare + "\n");
    assert(parsed.valid() && !parsed.format && !parsed.chroma);
    feed(prepare + ",420\n");
    assert(parsed.valid() && parsed.chroma == 420 && !parsed.format);

    for (uint32_t bit = 1; bit <= AURORA_VF_ALL; bit <<= 1) {
        if (!(bit & AURORA_VF_ALL)) continue;
        assert(withSampling(aurora_video_base_format(bit), aurora_video_format_chroma(bit)) == bit);
    }
    const auto supported = AURORA_VF_H265_MAIN10 | AURORA_VF_H264_HIGH8_444;
    assert(aurora_video_pick_format(supported, VIDEO_FORMAT_H264, true, 444, true) == AURORA_VF_H265_MAIN10);
    assert(aurora_video_pick_format(supported, VIDEO_FORMAT_H264, true, 444, false) == AURORA_VF_H264_HIGH8_444);
    assert(aurora_video_pick_format(supported | AURORA_VF_AV1_HIGH10_444, VIDEO_FORMAT_H264, true, 444, false)
           == AURORA_VF_AV1_HIGH10_444);

    const auto sw = decoderFormats(0, VIDEO_FORMAT_H264 | VIDEO_FORMAT_H265 | VIDEO_FORMAT_H265_MAIN10);
    assert((sw & VIDEO_FORMAT_H264) && (sw & AURORA_VF_H264_HIGH8_444));
    assert(aurora_video_pick_format(sw, AURORA_VF_H265_REXT10_444, true, 420, false) == VIDEO_FORMAT_H265_MAIN10);
    assert(aurora_video_pick_format(sw, AURORA_VF_H264_HIGH8_444, false, 420, false) == VIDEO_FORMAT_H264);
    assert(decoderFormats(VIDEO_FORMAT_H264, 0) == VIDEO_FORMAT_H264);
    const auto hw444 = AURORA_VF_H265_REXT8_444 | AURORA_VF_H265_REXT10_444;
    assert(decoderFormats(hw444, 0) == hw444);
    assert(cachedLaunch444(AURORA_VF_ALL, AURORA_VF_ALL, AURORA_VF_ALL, false, hw444) == AURORA_VF_H265_REXT8_444);
    assert(cachedLaunch444(AURORA_VF_ALL, AURORA_VF_ALL, AURORA_VF_ALL, true, hw444) == AURORA_VF_H265_REXT10_444);
    assert(!cachedLaunch444(hw444, hw444, 0, false, hw444));
    const auto both = sw | VIDEO_FORMAT_AV1_MAIN8;
    assert(launchFormat(both, false, false) == VIDEO_FORMAT_AV1_MAIN8);
    assert(launchFormat(both, false, true) == AURORA_VF_H265_REXT8_444);
    assert(launchFormat(both, true, true) == AURORA_VF_H265_REXT10_444);
    assert(launchFormat(AURORA_VF_H265_REXT10_444, true, true) == AURORA_VF_H265_REXT10_444);
    assert(launchFormat(VIDEO_FORMAT_H264, true, true) == VIDEO_FORMAT_H264);
    assert(launchFormat(0, true, true) == 0);
    assert(!supports444Sdp(7, 1, 349, -1) && !supports444Sdp(7, 1, 431, 0));
    assert(supports444Sdp(7, 1, 350, -1) && supports444Sdp(7, 1, 431, -1));

    assert(!cachedLaunch444(both, both, 0, false));
    assert(!cachedLaunch444(both, both, AURORA_VF_H264_HIGH8_444, true));
    assert(!cachedLaunch444(VIDEO_FORMAT_H264, both, AURORA_VF_H264_HIGH8_444, false));
    assert(cachedLaunch444(both, both, AURORA_VF_H264_HIGH8_444, false) == AURORA_VF_H264_HIGH8_444);
    assert(cachedLaunch444(both, both, AURORA_VF_H265_REXT10_444, true) == AURORA_VF_H265_REXT10_444);
    DisplayBarrier barrier;
    VideoFormatInput input;
    assert(barrier.pause() && barrier.queue(9, 0xfffffffeu));
    input.initialize(0xfffffffeu, 1920, 1080, false, AURORA_VF_H265_MAIN10);
    assert(input.receive(0xfffffffeu, true, VIDEO_FORMAT_H264) == Decision::Drop);
    assert(input.receive(0xfffffffdu, true, VIDEO_FORMAT_H265_MAIN10) == Decision::Drop);
    assert(input.receive(0xffffffffu, false, VIDEO_FORMAT_H265_MAIN10) == Decision::RequestIdr);
    assert(input.receive(0, true, VIDEO_FORMAT_H265_MAIN10) == Decision::RestartAtIdr);
    assert(input.decoded(1920, 1080, false) == Decision::RequestIdr);
    input.requireIdr();
    assert(input.receive(1, false, VIDEO_FORMAT_H265_MAIN10) == Decision::RequestIdr);
    input.pause(true);
    input.requireIdr();
    assert(input.receive(2, true, VIDEO_FORMAT_H265_MAIN10) == Decision::Drop);
    assert(!barrier.releaseInput(true, true, true));
    assert(barrier.prepareRollback() && !barrier.queue(9, 3) && barrier.queue(10, 3));
    input.initialize(3, 1920, 1080, false, VIDEO_FORMAT_H264);
    assert(input.receive(3, true, VIDEO_FORMAT_H265_MAIN10) == Decision::Drop);
    assert(input.receive(4, true, VIDEO_FORMAT_H264) == Decision::RestartAtIdr);
    assert(input.decoded(1920, 1080, true) == Decision::Accept);
    assert(!barrier.service(2, [](auto, auto) { return true; }));
    assert(!barrier.service(4, [](auto, auto) { return false; }));
    assert(!barrier.releaseInput(true, true, true));
    assert(barrier.service(4, [](auto gen, auto frame) { return gen == 10 && frame == 4; }));
    assert(barrier.releaseInput(true, true, true));

    const uint16_t y[] = {0, 1023, 99, 512, 1, 99};
    const uint16_t u[] = {1, 3, 5, 7};
    const uint16_t v[] = {2, 4, 99, 99, 6, 8, 99, 99};
    const uint8_t* planes[]{reinterpret_cast<const uint8_t*>(y), reinterpret_cast<const uint8_t*>(u),
                            reinterpret_cast<const uint8_t*>(v)};
    const int strides[]{6, 4, 8};
    uint16_t luma[4]{}, uv[8]{};
    packPlanarTenBit(luma, uv, 2, 2, planes, strides, false);
    assert(luma[2] == 32768 && uv[0] == 64 && uv[1] == 128 && uv[2] == 0);
    packPlanarTenBit(luma, uv, 2, 2, planes, strides, true);
    assert(luma[0] == 0 && luma[1] == 65472 && luma[2] == 32768 && luma[3] == 64);
    for (int i = 0; i < 8; ++i) assert(uv[i] == (i + 1) * 64);
}
