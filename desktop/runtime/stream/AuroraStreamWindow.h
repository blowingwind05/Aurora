// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QRect>

namespace Aurora::Stream {

// All dimensions except the source video are logical pixels (points on macOS).
inline QRect initialVideoFrame(QRect frame, QSize viewport, QSize video, QRect work, QSize minimum)
{
    if (video.isEmpty() || viewport.isEmpty() || work.isEmpty()) return frame;
    const QSize chrome = frame.size() - viewport;
    const QSize limit = (work.size() * 0.9).expandedTo(minimum) - chrome;
    if (limit.isEmpty()) return frame;

    const double aspect = double(video.width()) / video.height();
    const int maxWidth = qMin(viewport.width(), limit.width());
    const int height = qRound(qMin(double(limit.height()), maxWidth / aspect));
    const int width = qRound(qMin(double(maxWidth), limit.height() * aspect));
    QRect result(QPoint(), (QSize(width, height) + chrome).expandedTo(minimum));
    result.moveCenter(frame.center());
    result.moveLeft(qBound(work.left(), result.left(), qMax(work.left(), work.right() - result.width() + 1)));
    result.moveTop(qBound(work.top(), result.top(), qMax(work.top(), work.bottom() - result.height() + 1)));
    return result;
}

} // namespace Aurora::Stream
