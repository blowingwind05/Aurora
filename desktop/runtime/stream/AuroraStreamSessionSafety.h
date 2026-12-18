// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "aurora_session.h"
#include <chrono>
#include <optional>
#include <string_view>
#include <utility>

namespace Aurora::StreamSession {

struct SafetyState
{
    bool muted = false;
    bool restoreAudio = true;
    bool lockOnEnd = false;
    bool muteAvailable = false;
    bool keepMutedAvailable = false;
    bool lockAvailable = false;
    bool starting = false;
};

inline constexpr auto& SafetyOptions = aurora_safety_switches;

inline aurora_safety_state_t nativeSafety(const SafetyState& state)
{
    return {state.muted, state.restoreAudio, state.lockOnEnd, state.muteAvailable,
            state.keepMutedAvailable, state.lockAvailable, state.starting};
}

struct SafetyChange
{
    bool enabled;
    bool userInitiated;
    unsigned attempts = 0;
    std::chrono::steady_clock::time_point deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(AURORA_SAFE_CHANGE_TIMEOUT_SECONDS);

    bool expired() const { return std::chrono::steady_clock::now() >= deadline; }
};

inline std::optional<SafetyState> parseSafetyState(std::string_view reply)
{
    aurora_safety_state_t state{};
    if (!aurora_safety_parse(reply.data(), reply.size(), &state)) return {};
    return SafetyState{state.muted, state.restore_audio, state.lock_on_end, state.mute_available,
                       state.keep_muted_available, state.lock_available, state.starting};
}

inline std::optional<int> parseCaptureGain(std::string_view reply)
{
    const int gain = aurora_gain_parse(reply.data(), reply.size());
    if (gain < 0) return {};
    return gain;
}

class SafetyReadBackoff
{
public:
    int takeAttempt() { return attempt_++; }
    int nextDelayMs() { return aurora_retry_delay_ms(takeAttempt(), false); }

    std::optional<int> nextRetryMs()
    {
        const int delay = aurora_retry_delay_ms(attempt_, true);
        if (!delay) return {};
        ++attempt_;
        return delay;
    }

    void reset() { attempt_ = 0; }

private:
    int attempt_ = 0;
};

} // namespace Aurora::StreamSession
