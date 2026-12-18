// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "aurora_adaptive.h"
#include <memory>

namespace Aurora::SessionControl {

// One aggregate per receive window. Loss measures missing video frames after
// packet recovery, not raw UDP loss. The clock is monotonic milliseconds.
using NetworkSample = aurora_network_sample_t;

class AdaptiveBitrate {
public:
    void reset() { aurora_adaptive_reset(state_.get()); }
    int suggest(int64_t now, NetworkSample sample, int current, int encoder, int ceiling)
    {
        return aurora_adaptive_suggest(state_.get(), now, sample, current, encoder, ceiling);
    }
private:
    std::unique_ptr<aurora_adaptive_t, decltype(&aurora_adaptive_destroy)> state_{
        aurora_adaptive_create(), aurora_adaptive_destroy};
};

} // namespace Aurora::SessionControl
