// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <string_view>
#include <utility>

namespace Aurora::StreamSession {

struct SafetyState
{
    bool muted;
    bool restoreAudio;
    bool lockOnEnd;
    bool muteAvailable;
    bool keepMutedAvailable;
    bool lockAvailable;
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

inline std::optional<SafetyState> parseSafetyState(std::string_view reply)
{
    if (reply.size() != 14 || reply.substr(0, 3) != "ok ")
        return {};
    for (std::size_t offset = 3; offset < reply.size(); offset += 2) {
        if ((reply[offset] != '0' && reply[offset] != '1') ||
            (offset + 1 < reply.size() && reply[offset + 1] != ' '))
            return {};
    }
    return SafetyState{reply[3] == '1', reply[5] == '1', reply[7] == '1',
                       reply[9] == '1', reply[11] == '1', reply[13] == '1'};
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

    void reset() { delayMs_ = 350; }

private:
    int delayMs_ = 350;
};

} // namespace Aurora::StreamSession
