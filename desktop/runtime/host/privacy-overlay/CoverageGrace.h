// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <chrono>
#include <optional>

namespace aurora::privacy {

class CoverageGrace {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto duration = std::chrono::milliseconds(2800);
    enum class Coverage { Healthy, RepairFailed, CaptureExclusionLost };

    bool shouldExit(Clock::time_point now, Coverage coverage) noexcept
    {
        if (coverage == Coverage::CaptureExclusionLost) return true;
        if (coverage == Coverage::Healthy) {
            deadline_.reset();
            return false;
        }
        if (!deadline_) deadline_ = now + duration;
        return now >= *deadline_;
    }

    std::optional<Clock::time_point> deadline() const noexcept { return deadline_; }

private:
    std::optional<Clock::time_point> deadline_;
};

} // namespace aurora::privacy
