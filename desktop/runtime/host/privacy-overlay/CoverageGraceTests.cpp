// SPDX-License-Identifier: GPL-3.0-only
#include "CoverageGrace.h"

#include <string_view>

using aurora::privacy::CoverageGrace;
using Coverage = CoverageGrace::Coverage;
using namespace std::chrono_literals;

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    const std::string_view test = argv[1];
    const CoverageGrace::Clock::time_point first{};
    CoverageGrace grace;
    if (test == "heal") {
        const auto recovered = first + CoverageGrace::duration - 1ms;
        return grace.shouldExit(first, Coverage::RepairFailed) ||
            grace.shouldExit(recovered, Coverage::Healthy) || grace.deadline().has_value() ||
            grace.shouldExit(recovered + 1ms, Coverage::RepairFailed) ||
            grace.shouldExit(recovered + 400ms, Coverage::RepairFailed);
    }
    if (test == "timeout") {
        return grace.shouldExit(first, Coverage::RepairFailed) ||
            grace.shouldExit(first + CoverageGrace::duration - 1ms, Coverage::RepairFailed) ||
            !grace.shouldExit(first + CoverageGrace::duration, Coverage::RepairFailed);
    }
    if (test == "affinity") {
        CoverageGrace alreadyFailing;
        return !grace.shouldExit(first, Coverage::CaptureExclusionLost) ||
            alreadyFailing.shouldExit(first, Coverage::RepairFailed) ||
            !alreadyFailing.shouldExit(first + 1ms, Coverage::CaptureExclusionLost);
    }
    return 2;
}
