// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <functional>

// GUI thread only. Supply both hooks for the lifetime of the application.
bool startMacUpdater(std::function<bool()> busy = {}, std::function<void()> available = {});
bool checkMacUpdates();
