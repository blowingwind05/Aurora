// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QColor>

// QQuickView may paint before its QML root is ready.
namespace Aurora::NativePalette {
inline const QColor surface = Qt::white;
inline const QColor frame{0xed, 0xf1, 0xf8};
inline const QColor clear = Qt::transparent;
} // namespace Aurora::NativePalette
