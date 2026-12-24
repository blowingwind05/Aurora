#pragma once

#include "src/video.h"

namespace platf::dxgi {
  // LUIDs survive capture recreation without retaining an old factory or desktop.
  std::vector<std::uint64_t> other_encode_adapters(display_t &display);
  bool supports_adapter(display_t &display, std::uint64_t luid, std::string_view codec, const ::video::config_t &config);
  std::unique_ptr<encode_device_t> make_adapter_device(display_t &display, std::uint64_t luid, pix_fmt_e format, bool native_nvenc);
}
