// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QColor>

class QWindow;

bool installWindowsWindowFrame(QWindow &window, QColor resizeBackground = Qt::white, bool nativeResizeBorder = false);
