// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QString>
#include <functional>

class DesktopLog;

// GUI thread only. Supply both hooks for the lifetime of the application.
// available(version, detailsSeen): true marks this version as seen. A later false
// is a discovery event only and must not reset the caller's reminder history.
// An empty version clears the badge. Failed probes leave it alone.
bool startMacUpdater(std::function<bool()> busy = {}, std::function<void(QString, bool)> available = {},
                     DesktopLog *log = nullptr);
bool checkMacUpdatesInBackground();
// Verify the strings selected by Foundation in the packaged application.
bool verifyMacUpdateLanguage();
// Opens or focuses Sparkle. A click during a probe is queued until it finishes.
bool checkMacUpdates();
