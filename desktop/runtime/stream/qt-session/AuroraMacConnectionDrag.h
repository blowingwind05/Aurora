// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#import <AppKit/AppKit.h>
#include <QPointer>
#include <QQuickItem>

inline id installAuroraMacConnectionDrag(NSView* view, QQuickItem* stage)
{
    const QPointer<QQuickItem> root(stage);
    const QPointer<QQuickItem> title = stage->findChild<QQuickItem*>(QStringLiteral("streamTitleBar"));
    const QPointer<QQuickItem> cancel = stage->findChild<QQuickItem*>(QStringLiteral("endSession"));

    // Qt Quick can deliver the press after AppKit's current event has changed.
    // Hand the original mouse-down to the window server before Qt queues it.
    return [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown handler:^NSEvent*(NSEvent* event) {
        NSWindow* window = view.window;
        if (!window || event.window != window || !window.visible || !window.movable || !root || !title)
            return event;

        const NSPoint local = [view convertPoint:event.locationInWindow fromView:nil];
        const QPointF point(local.x, view.isFlipped ? local.y : NSHeight(view.bounds) - local.y);
        if (point.x() < root->property("trafficLightsInset").toInt() ||
            !title->contains(title->mapFromScene(point)) ||
            (cancel && cancel->isVisible() && cancel->isEnabled() && cancel->contains(cancel->mapFromScene(point))))
            return event;

        [window performWindowDragWithEvent:event];
        return nil;
    }];
}
