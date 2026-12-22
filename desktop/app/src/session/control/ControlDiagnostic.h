// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <optional>

namespace Aurora::Stream::Control {

// All labels refer to static literals selected by the adapter. No raw replies.
struct Diagnostic
{
    const char *operation;
    const char *status;
    const char *detail;
    std::optional<int> exitCode;
    bool viaPlayback;
};

} // namespace Aurora::Stream::Control
