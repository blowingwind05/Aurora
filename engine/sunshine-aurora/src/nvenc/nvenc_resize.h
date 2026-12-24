// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>

namespace nvenc {
  // Capacity describes the registered texture, never the active coded area.
  struct resize_capacity {
    std::uint32_t width = 0;
    std::uint32_t height = 0;

    constexpr bool fits(int w, int h) const {
      return w > 0 && h > 0 && !(w % 2) && !(h % 2) &&
             static_cast<std::uint32_t>(w) <= width && static_cast<std::uint32_t>(h) <= height;
    }

    static constexpr resize_capacity uhd(int w, int h) {
      return w < h ? resize_capacity {2160, 3840} : resize_capacity {3840, 2160};
    }
  };
}
