// SPDX-License-Identifier: GPL-3.0-only
#include "../VirtualDisplayLogic.h"

#include <array>
#include <cstdio>

using namespace aurora::virtual_display;
using namespace std::literals;

#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #condition); return 1; } } while (false)

int main()
{
    for (auto settings : {SettingsState::absent, SettingsState::managed, SettingsState::external}) {
        for (bool exclusive : {false, true}) {
            for (bool registered : {false, true}) {
                for (bool current : {false, true}) {
                    for (unsigned outputs : {0u, 1u, 4u, 5u, 6u}) {
                        const auto plan = planInstall(settings, exclusive, registered, current, outputs);
                        const auto minimum = exclusive && settings != SettingsState::external ? 5u : 1u;
                        CHECK(plan.minimum == minimum);
                        CHECK(plan.upgrade == (registered && !current));
                        CHECK(plan.ready == ((!registered || current) && outputs >= minimum));
                        CHECK(plan.reload == (registered && current && outputs > 0 && outputs < minimum));
                        CHECK(plan.publish == (exclusive && settings == SettingsState::absent && outputs < minimum));
                    }
                }
            }
        }
    }

    constexpr auto remove = L"REMOVE virtual DISPLAY.exe"sv;
    CHECK(parseCommandLine(remove, L"") == CommandAction::removeInteractive);
    CHECK(parseCommandLine(L"Install Virtual Display.exe", L"") == CommandAction::installInteractive);
    CHECK(parseCommandLine(remove, L"/setup") == CommandAction::installSetup);
    CHECK(parseCommandLine(remove, L"/setup-silent") == CommandAction::installSetupSilent);
    CHECK(parseCommandLine(L"", L"/remove") == CommandAction::removeSetup);
    CHECK(parseCommandLine(L"", L"/remove-silent") == CommandAction::removeSetupSilent);
    CHECK(parseCommandLine(remove, L"/probe-owned") == CommandAction::probeOwned);
    CHECK(parseCommandLine(remove, L"/probe-conflicts") == CommandAction::probeConflicts);
    CHECK(parseCommandLine(remove, L"/setup /remove") == CommandAction::invalid);
    CHECK(parseCommandLine(remove, L"/unknown") == CommandAction::invalid);
    CHECK(!isPublishedInf(L"oem0.inf.bak") && !isPublishedInf(L"oem-1.inf"));

    const std::array gpu {L"PCI\\VEN_10DE"sv};
    const std::array filters {L"unrelated"sv, L"iNdIrEcTkMd"sv};
    CHECK(!isThirdPartyIndirectDisplay(gpu, {}, L"nvlddmkm"));
    CHECK(!isThirdPartyIndirectDisplay({}, {}, L""));
    CHECK(isThirdPartyIndirectDisplay(gpu, filters, L""));
    CHECK(isThirdPartyIndirectDisplay({}, {}, L"wUdFrD"));
    for (auto mtt : {L"ROOT\\mTTvDd"sv, L"mttvdd"sv}) {
        const std::array own {L"another-id"sv, mtt};
        CHECK(!isThirdPartyIndirectDisplay(own, filters, L"WUDFRd"));
    }

    const std::vector<TargetHdrRecord> before {
        {-1, 1, 1, L"A", true, true}, {0, 1, 2, L"MonitorB", true, false},
        {0, 1, 3, L"C", false, false}, {0, 1, 4, L"D", true, true},
        {0, 1, 5, L"E", true, true}, {0, 1, 6, L"", true, true}, {0, 1, 7, L"gone", true, false}
    };
    const std::vector<TargetHdrRecord> current {
        {0, 2, 9, L"a", true, true}, {-1, 1, 1, L"renamed", true, false},
        {2, 3, 10, L"MONITORb", true, true}, {0, 1, 3, L"C", true, true},
        {0, 1, 4, L"D", false, false}, {0, 1, 5, L"E", true, true}, {0, 3, 6, L"", true, false}
    };
    const auto actions = planHdrRestorations(before, current);
    CHECK(actions.size() == 2);
    CHECK(actions[0].adapterHigh == -1 && actions[0].adapterLow == 1 && actions[0].targetId == 1 && actions[0].enableHdr);
    CHECK(actions[1].adapterHigh == 2 && actions[1].adapterLow == 3 && actions[1].targetId == 10 && !actions[1].enableHdr);
    CHECK(planHdrRestorations(before, before).empty());
    std::puts("PASS: install decisions, helper commands, adapter classification and HDR restoration");
}
