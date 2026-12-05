// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <array>
#include <charconv>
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

struct SafetyOption
{
    const char* name;
    const char* value;
    const char* available;
    const char* enable;
    const char* disable;
    bool SafetyState::* confirmedValue;
    bool SafetyState::* capability;
};

inline constexpr std::array<SafetyOption, 3> SafetyOptions{{
    {"lock-on-end", "lockOnEnd", "lockAvailable", "lock-on", "lock-off", &SafetyState::lockOnEnd, &SafetyState::lockAvailable},
    {"mute", "muted", "muteAvailable", "mute-on", "mute-off", &SafetyState::muted, &SafetyState::muteAvailable},
    {"restore-audio", "restoreAudio", "keepMutedAvailable", "restore-on", "restore-off", &SafetyState::restoreAudio, &SafetyState::keepMutedAvailable},
}};

struct SafetyChange
{
    static constexpr unsigned MaxAttempts = 3;
    bool enabled;
    bool userInitiated;
    unsigned attempts = 0;
    std::chrono::steady_clock::time_point deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(20);

    bool expired() const { return std::chrono::steady_clock::now() >= deadline; }
};

inline std::optional<SafetyState> parseSafetyState(std::string_view reply)
{
    constexpr std::string_view startingPrefix = "starting ";
    constexpr std::string_view confirmedPrefix = "ok ";
    const bool starting = reply.substr(0, startingPrefix.size()) == startingPrefix;
    const auto prefix = starting ? startingPrefix : confirmedPrefix;
    if (reply.size() != prefix.size() + 11 || reply.substr(0, prefix.size()) != prefix)
        return {};
    reply.remove_prefix(prefix.size());
    for (std::size_t offset = 0; offset < reply.size(); offset += 2) {
        if ((reply[offset] != '0' && reply[offset] != '1') ||
            (offset + 1 < reply.size() && reply[offset + 1] != ' '))
            return {};
    }
    return SafetyState{reply[0] == '1', reply[2] == '1', reply[4] == '1',
                       reply[6] == '1', reply[8] == '1', reply[10] == '1', starting};
}

inline std::optional<int> parseCaptureGain(std::string_view reply)
{
    if (reply.substr(0, 5) != "gain ")
        return {};
    const auto number = reply.substr(5);
    if (number.empty() || (number.size() > 1 && number.front() == '0') || number.front() == '-')
        return {};
    int gain = 0;
    const auto end = number.data() + number.size();
    const auto parsed = std::from_chars(number.data(), end, gain);
    if (parsed.ec != std::errc{} || parsed.ptr != end || gain < 0 || gain > 100)
        return {};
    return gain;
}

class SafetyReadBackoff
{
public:
    int nextDelayMs()
    {
        return std::exchange(delayMs_, std::min(delayMs_ * 2, 4000));
    }

    std::optional<int> nextRetryMs()
    {
        if (retries_ == 4)
            return {};
        ++retries_;
        return nextDelayMs();
    }

    void reset()
    {
        delayMs_ = 350;
        retries_ = 0;
    }

private:
    int delayMs_ = 350;
    unsigned retries_ = 0;
};

} // namespace Aurora::StreamSession
