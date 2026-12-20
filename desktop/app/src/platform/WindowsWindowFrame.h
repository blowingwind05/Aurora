// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "WindowsPalette.h"

class QWindow;

bool installWindowsWindowFrame(QWindow &window, QColor resizeBackground = Aurora::WindowsPalette::surface, bool nativeResizeBorder = false);
