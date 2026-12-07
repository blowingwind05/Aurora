// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace aurora::virtual_display {
constexpr unsigned defaultOutputCount = 5;
enum class SettingsState { absent, managed, external };

struct InstallPlan {
    unsigned minimum;
    bool ready;
    bool publish;
    bool reload;
    bool upgrade;
};

constexpr InstallPlan planInstall(SettingsState settings, bool exclusivelyAurora, bool registered,
    bool driverCurrent, unsigned outputs)
{
    const auto minimum = exclusivelyAurora && settings != SettingsState::external ? defaultOutputCount : 1;
    const bool upgrade = registered && !driverCurrent;
    const bool enough = outputs >= minimum;
    return {minimum, enough && !upgrade, !enough && exclusivelyAurora && settings == SettingsState::absent,
        !enough && registered && driverCurrent && outputs != 0, upgrade};
}

constexpr bool isPublishedInf(std::wstring_view name)
{
    return name.size() > 7 && name.starts_with(L"oem") && name.ends_with(L".inf") &&
        std::ranges::all_of(name.substr(3, name.size() - 7), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}

static_assert(isPublishedInf(L"oem0.inf") && isPublishedInf(L"oem363.inf"));
static_assert(!isPublishedInf(L"oem.inf") && !isPublishedInf(L"display.inf") && !isPublishedInf(L"../oem0.inf"));

constexpr bool equalName(std::wstring_view left, std::wstring_view right)
{
    // SetupAPI identifiers, monitor interface paths and launcher names use ASCII tokens.
    const auto lower = [](wchar_t c) { return c >= L'A' && c <= L'Z' ? c + (L'a' - L'A') : c; };
    return std::ranges::equal(left, right, {}, lower, lower);
}

enum class CommandAction {
    installInteractive, installSetup, installSetupSilent, removeInteractive, removeSetup, removeSetupSilent,
    probeOwned, probeConflicts, invalid
};

constexpr CommandAction parseCommandLine(std::wstring_view executableFilename, std::wstring_view arguments)
{
    if (arguments.empty()) return equalName(executableFilename, L"Remove Virtual Display.exe")
        ? CommandAction::removeInteractive : CommandAction::installInteractive;
    if (arguments == L"/setup") return CommandAction::installSetup;
    if (arguments == L"/setup-silent") return CommandAction::installSetupSilent;
    if (arguments == L"/remove") return CommandAction::removeSetup;
    if (arguments == L"/remove-silent") return CommandAction::removeSetupSilent;
    if (arguments == L"/probe-owned") return CommandAction::probeOwned;
    if (arguments == L"/probe-conflicts") return CommandAction::probeConflicts;
    return CommandAction::invalid;
}

constexpr bool isMttId(std::wstring_view id)
{
    return equalName(id, L"Root\\MttVDD") || equalName(id, L"MttVDD");
}

constexpr bool isThirdPartyIndirectDisplay(std::span<const std::wstring_view> hardwareIds,
    std::span<const std::wstring_view> upperFilters, std::wstring_view serviceName)
{
    return !std::ranges::any_of(hardwareIds, isMttId) &&
        (equalName(serviceName, L"WUDFRd") || std::ranges::any_of(upperFilters,
            [](auto filter) { return equalName(filter, L"IndirectKmd"); }));
}

struct TargetHdrRecord {
    long adapterHigh;
    unsigned long adapterLow;
    unsigned int targetId;
    std::wstring monitorDevicePath;
    bool hdrSupported;
    bool hdrEnabled;
};

struct HdrRestoreAction {
    long adapterHigh;
    unsigned long adapterLow;
    unsigned int targetId;
    bool enableHdr;
};

inline auto matchHdrTarget(const TargetHdrRecord &saved, const std::vector<TargetHdrRecord> &current)
{
    const auto exact = std::ranges::find_if(current, [&](const auto &target) {
        return target.adapterHigh == saved.adapterHigh && target.adapterLow == saved.adapterLow &&
            target.targetId == saved.targetId;
    });
    if (exact != current.end() || saved.monitorDevicePath.empty()) return exact;
    return std::ranges::find_if(current, [&](const auto &target) {
        return equalName(target.monitorDevicePath, saved.monitorDevicePath);
    });
}

inline std::vector<HdrRestoreAction> planHdrRestorations(const std::vector<TargetHdrRecord> &before,
    const std::vector<TargetHdrRecord> &current)
{
    std::vector<HdrRestoreAction> actions;
    for (const auto &saved : before) {
        if (!saved.hdrSupported) continue;
        const auto target = matchHdrTarget(saved, current);
        if (target != current.end() && target->hdrSupported && target->hdrEnabled != saved.hdrEnabled) {
            actions.push_back({target->adapterHigh, target->adapterLow, target->targetId, saved.hdrEnabled});
        }
    }
    return actions;
}
} // namespace aurora::virtual_display
