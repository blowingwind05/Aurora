// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "cbs.h"
#include "video.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
}
#include <atomic>
#include <cstring>

namespace video {
  // A linked libx264 can be 420-only. Prove a 444 IDR without touching the
  // live capture, its packet queues, or global encoder capability flags.
  inline bool software_444_available() {
    static std::atomic_bool verified {false};
    if (verified.load(std::memory_order_acquire)) return true;
    const auto *codec = avcodec_find_encoder_by_name("libx264");
    if (!codec) return false;
    avcodec_ctx_t ctx {avcodec_alloc_context3(codec)};
    avcodec_frame_t frame {av_frame_alloc()};
    const auto release = [](AVPacket *packet) { av_packet_free(&packet); };
    std::unique_ptr<AVPacket, decltype(release)> packet {av_packet_alloc(), release};
    if (!ctx || !frame || !packet) return false;
    ctx->width = frame->width = 128;
    ctx->height = frame->height = 72;
    ctx->time_base = {1, 60};
    ctx->thread_count = 1;
    ctx->pix_fmt = AV_PIX_FMT_YUV444P;
    frame->format = ctx->pix_fmt;
    frame->pts = 0;
    av_opt_set(ctx->priv_data, "preset", "ultrafast", 0);
    av_opt_set(ctx->priv_data, "tune", "zerolatency", 0);
    if (avcodec_open2(ctx.get(), codec, nullptr) < 0 || av_frame_get_buffer(frame.get(), 32) < 0) return false;
    for (int i = 0; i < 3; ++i) std::memset(frame->data[i], 0, frame->height * frame->linesize[i]);
    if (avcodec_send_frame(ctx.get(), frame.get()) < 0 || avcodec_receive_packet(ctx.get(), packet.get()) < 0 ||
        !(packet->flags & AV_PKT_FLAG_KEY) ||
        !cbs::exact_video_mode({packet->data, static_cast<std::size_t>(packet->size)}, AV_CODEC_ID_H264, 8, true, false))
      return false;
    verified.store(true, std::memory_order_release);
    return true;
  }
}  // namespace video
