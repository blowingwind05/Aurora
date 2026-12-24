// SPDX-License-Identifier: GPL-3.0-only
// Link in place of AuroraHostMain.cpp with the host's own FFmpeg and CBS.
// Only synthetic frames are encoded. No desktop, network or GPU is opened.
#include "src/cbs.h"
#include "src/aurora_software_444.h"
#include "src/aurora_session_displays.h"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
}
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {
  void require(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
  }

  void probe(unsigned vf) {
    using namespace aurora::session_display;
    const int index = codec_index(vf);
    const bool ten = aurora_video_format_hdr(vf);
    const bool full = aurora_video_format_chroma(vf) == 444;
    const char *name = index == 0 ? "libx264" : index == 1 ? "libx265" : "libsvtav1";
    const auto *codec = avcodec_find_encoder_by_name(name);
    require(codec != nullptr, "missing software encoder");
    auto *ctx = avcodec_alloc_context3(codec);
    auto *frame = av_frame_alloc();
    auto *packet = av_packet_alloc();
    require(ctx && frame && packet, "allocation");
    ctx->width = frame->width = 256;
    ctx->height = frame->height = 144;
    ctx->time_base = {1, 60};
    ctx->framerate = {60, 1};
    ctx->gop_size = 60;
    ctx->thread_count = 1;
    ctx->pix_fmt = full ? (ten ? AV_PIX_FMT_YUV444P10 : AV_PIX_FMT_YUV444P)
                        : (ten ? AV_PIX_FMT_YUV420P10 : AV_PIX_FMT_YUV420P);
    frame->format = ctx->pix_fmt;
    const void *values = nullptr;
    int count = 0;
    require(!avcodec_get_supported_config(ctx, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &values, &count),
            "query encoder formats");
    const auto *pixels = static_cast<const AVPixelFormat *>(values);
    if (pixels && std::find(pixels, pixels + count, ctx->pix_fmt) == pixels + count) {
      std::printf("%s VF=%u not supported by this build\n", name, vf);
      av_packet_free(&packet);
      av_frame_free(&frame);
      avcodec_free_context(&ctx);
      return;
    }
    ctx->color_trc = frame->color_trc = ten ? AVCOL_TRC_SMPTE2084 : AVCOL_TRC_BT709;
    ctx->color_primaries = frame->color_primaries = ten ? AVCOL_PRI_BT2020 : AVCOL_PRI_BT709;
    ctx->colorspace = frame->colorspace = ten ? AVCOL_SPC_BT2020_NCL : AVCOL_SPC_BT709;
    av_opt_set(ctx->priv_data, "preset", index == 2 ? "12" : "ultrafast", 0);
    if (index == 1) av_opt_set(ctx->priv_data, "x265-params", "pools=none:frame-threads=1:log-level=error", 0);
    if (index == 2) av_opt_set(ctx->priv_data, "svtav1-params", "lp=1", 0);
    require(avcodec_open2(ctx, codec, nullptr) == 0 && av_frame_get_buffer(frame, 32) == 0, "encoder open");
    for (int plane = 0; plane < 3; ++plane) {
      const auto rows = plane && !full ? frame->height / 2 : frame->height;
      std::memset(frame->data[plane], 0, rows * frame->linesize[plane]);
    }
    frame->pts = 1;
    require(avcodec_send_frame(ctx, frame) == 0 && avcodec_send_frame(ctx, nullptr) == 0 &&
            avcodec_receive_packet(ctx, packet) == 0 && (packet->flags & AV_PKT_FLAG_KEY), "no key frame");
    const auto matches = [&](bool depth, bool sampling, bool pq) {
      return cbs::exact_video_mode({packet->data, static_cast<std::size_t>(packet->size)},
                                  codec->id, depth ? 10 : 8, sampling, pq).has_value();
    };
    require(matches(ten, full, ten) && !matches(!ten, full, ten) &&
            !matches(ten, !full, ten) && !matches(ten, full, !ten), "incorrect IDR format validation");
    av_packet_free(&packet);
    av_frame_free(&frame);
    avcodec_free_context(&ctx);
    std::printf("%s VF=%u verified\n", name, vf);
  }
}

int main() {
  av_log_set_level(AV_LOG_ERROR);
  require(video::software_444_available(), "libx264 failed the software 444 IDR probe");
  for (unsigned vf : {AURORA_VF_H264_MAIN, AURORA_VF_H264_HIGH8_444, AURORA_VF_H265_MAIN,
                      AURORA_VF_H265_MAIN10, AURORA_VF_H265_REXT8_444, AURORA_VF_H265_REXT10_444,
                      AURORA_VF_AV1_MAIN8, AURORA_VF_AV1_MAIN10, AURORA_VF_AV1_HIGH8_444, AURORA_VF_AV1_HIGH10_444}) {
    try {
      probe(vf);
    } catch (const std::exception &error) {
      std::fprintf(stderr, "VF=%u: %s\n", vf, error.what());
      return 1;
    }
  }
}
