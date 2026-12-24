// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <Limelight.h>
#include <cstdint>
#ifdef AURORA_STREAM_RUNTIME
#include "aurora_display_wire.h"
#endif

namespace Aurora {

// Limelight decoder setup accepts only a base codec/profile.
constexpr bool canReconfigureVideo(int format, bool canConfirmPresentation)
{
    return canConfirmPresentation &&
           (format == VIDEO_FORMAT_H264 || format == VIDEO_FORMAT_H265 ||
            format == VIDEO_FORMAT_H265_MAIN10 || format == VIDEO_FORMAT_AV1_MAIN8 ||
            format == VIDEO_FORMAT_AV1_MAIN10);
}

#ifdef AURORA_STREAM_RUNTIME
static_assert(VIDEO_FORMAT_MASK_YUV444 == AURORA_VF_444 && VIDEO_FORMAT_MASK_10BIT == AURORA_VF_HDR);

// Only an exact profile may enable SDP 444. The base-only offer is kept
// separately so a failed local probe can fall back before /launch or /resume.
inline uint32_t launchFormat(uint32_t available, bool hdr, bool fullChroma)
{
    auto choice = aurora_video_pick_format(available, 0, hdr, fullChroma ? 444 : 420, true);
    if (!choice && fullChroma) choice = aurora_video_pick_format(available, 0, false, 444, false);
    if (!choice) choice = aurora_video_pick_format(available, 0, false, 420, false);
    return choice;
}

inline uint32_t cachedLaunch444(uint32_t server, uint32_t local, uint32_t proven, bool hdr, uint32_t hardware = 0)
{
    const auto known = server & local & (proven | ~uint32_t(AURORA_VF_444));
    const auto preferred = known & hardware & (hdr ? AURORA_VF_H265_REXT10_444 : AURORA_VF_H265_REXT8_444);
    if (preferred) return preferred;
    const auto chosen = launchFormat(known, hdr, true);
    // An untested exact combination is tried live; do not downgrade HDR
    // just to start on a remembered 8-bit path.
    return (chosen & AURORA_VF_444) && aurora_video_format_hdr(chosen) == hdr ? chosen : 0;
}

inline bool supports444Sdp(int major, int minor, int build, int patch)
{
    return patch < 0 && (major > 7 || (major == 7 && (minor > 1 || (minor == 1 && build >= 350))));
}

// Hardware availability and planar decoding are independent. Keep both
// sampling variants for software, including when a GPU probe returns no bits.
inline uint32_t decoderFormats(uint32_t hardware, uint32_t software)
{
    uint32_t mask = hardware & AURORA_VF_ALL;
    for (uint32_t vf = 1; vf <= AURORA_VF_ALL; vf <<= 1) {
        if (software & aurora_video_base_format(vf)) mask |= vf;
    }
    return mask;
}

inline uint32_t withSampling(uint32_t base, uint32_t chroma)
{
    for (uint32_t vf = 1; vf <= AURORA_VF_ALL; vf <<= 1) {
        if (aurora_video_base_format(vf) == base && uint32_t(aurora_video_format_chroma(vf)) == chroma)
            return vf;
    }
    return 0;
}
#endif

// FFmpeg planar 10-bit is right aligned. D3D11 and Metal sample UNORM16
// in the same high-bit layout as P010. Source rows can have independent padding.
inline void packPlanarTenBit(uint16_t* y, uint16_t* uv, int width, int height,
                             const uint8_t* const* data, const int* stride, bool fullChroma)
{
    for (int row = 0; row < height; ++row) {
        const auto* luma = reinterpret_cast<const uint16_t*>(data[0] + row * stride[0]);
        for (int x = 0; x < width; ++x) *y++ = uint16_t(luma[x] << 6);
    }
    const int step = fullChroma ? 1 : 2;
    for (int row = 0; row < height / step; ++row) {
        const auto* u = reinterpret_cast<const uint16_t*>(data[1] + row * stride[1]);
        const auto* v = reinterpret_cast<const uint16_t*>(data[2] + row * stride[2]);
        for (int x = 0; x < width / step; ++x) {
            *uv++ = uint16_t(u[x] << 6);
            *uv++ = uint16_t(v[x] << 6);
        }
    }
}

// The native biplanar shaders sample both textures in normalized coordinates.
// Keep one UV pair per Y sample, ignoring padding in each source plane.
inline void interleave444(uint8_t* dst, int width, int height,
                          const uint8_t* u, int uStride, const uint8_t* v, int vStride)
{
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            *dst++ = u[y * uStride + x];
            *dst++ = v[y * vStride + x];
        }
    }
}

} // namespace Aurora
