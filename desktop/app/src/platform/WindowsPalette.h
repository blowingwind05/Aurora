// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QColor>

namespace Aurora::WindowsPalette {
inline const QColor surface = Qt::white;
inline const QColor streamSurface{0x15, 0x1d, 0x2a};
inline const QColor shadowOuter{0, 0, 0, 3};
inline const QColor shadowInner{0, 0, 0, 6};

struct TrayColors
{
    QColor panel;
    QColor border;
    QColor divider;
    QColor text;
    QColor hover;
    QColor hoverText;
    bool shadow = true;
};

inline TrayColors trayColors(bool dark)
{
    if (dark)
        return {{0x29, 0x2D, 0x35}, {0x4B, 0x52, 0x60}, {0x43, 0x49, 0x55},
                {0xEA, 0xED, 0xF4}, {0x39, 0x40, 0x4C}, {0xEA, 0xED, 0xF4}};
    return {surface, {0xDB, 0xE2, 0xED}, {0xE6, 0xEA, 0xF1},
            {0x24, 0x36, 0x50}, {0xED, 0xF1, 0xF7}, {0x24, 0x36, 0x50}};
}

} // namespace Aurora::WindowsPalette
