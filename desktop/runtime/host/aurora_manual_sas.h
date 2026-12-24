// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

namespace aurora::manual_sas {
  enum class policy_state {
    unknown,
    unconfigured,
    allowed,
    explicitly_disabled
  };

  struct admission {
    bool service = false;
    bool system_worker = false;
    bool running = false;
    bool encrypted = false;
    bool keyboard = false;
    bool sent_video = false;
    bool control_live = false;
    bool display_stable = false;
    bool ordinary_desktop = false;
    bool current_epoch = false;
    std::optional<bool> locked;
    policy_state policy = policy_state::unknown;
  };

  inline policy_state classify_policy(bool missing, bool readable, std::uint32_t value) {
    if (missing) return policy_state::unconfigured;
    if (!readable || value > 3) return policy_state::unknown;
    // WinLogon.admx: 1 = Services, 3 = Services and Ease of Access applications.
    if (value == 1 || value == 3) return policy_state::allowed;
    return policy_state::explicitly_disabled;
  }

  inline bool fresh(std::chrono::steady_clock::time_point ping, std::chrono::steady_clock::time_point now,
                    std::chrono::steady_clock::duration timeout) {
    // The encrypted client heartbeat is sent every 100 ms. Do not wait for a
    // missing heartbeat, or accept the longer playback reconnection grace.
    return ping != std::chrono::steady_clock::time_point{} && ping <= now &&
           now - ping < timeout && now - ping < std::chrono::seconds(2);
  }

  template<class Submit>
  std::string_view request(const admission &s, Submit submit) {
    if (!s.service) return "unsupported";
    if (!s.system_worker || !s.running || !s.encrypted || !s.keyboard || !s.sent_video ||
        !s.control_live || !s.display_stable || !s.ordinary_desktop || !s.current_epoch ||
        !s.locked || *s.locked) return "rejected";
    switch (s.policy) {
      case policy_state::allowed:
        return submit() ? "requested" : "failed";
      case policy_state::unconfigured:
      case policy_state::explicitly_disabled:
        return "policy-disabled";
      case policy_state::unknown:
      default:
        return "failed";
    }
  }
}
