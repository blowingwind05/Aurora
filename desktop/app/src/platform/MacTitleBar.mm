// SPDX-License-Identifier: GPL-3.0-only
#import <AppKit/AppKit.h>

#include <QVariant>
#include <QWindow>

#include <cmath>

namespace {

void syncWindowChrome(QWindow &window, int titleBarHeight)
{
    if (!window.handle())
        return;
    auto *content = reinterpret_cast<NSView *>(window.winId());
    auto *native = content.window;
    if (!native)
        return;

    const bool fullScreen = window.windowState() == Qt::WindowFullScreen ||
        (native.styleMask & NSWindowStyleMaskFullScreen);
    NSToolbar *toolbar = native.toolbar;
    const bool showToolbar = !fullScreen;
    if (toolbar && toolbar.visible != showToolbar)
        toolbar.visible = showToolbar;
    if (fullScreen)
        return;

    [content.superview layoutSubtreeIfNeeded];
    const CGFloat centerY = NSHeight(native.frame) - titleBarHeight / 2.0;
    for (const auto type : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton}) {
        auto *button = [native standardWindowButton:type];
        if (!button.superview)
            continue;
        const auto center = [button.superview convertPoint:NSMakePoint(0, centerY) fromView:nil];
        const auto frame = button.frame;
        if (std::abs(NSMidY(frame) - center.y) > 0.25)
            [button setFrameOrigin:NSMakePoint(NSMinX(frame), center.y - NSHeight(frame) / 2.0)];
    }
}

} // namespace

bool installMacTitleBar(QWindow &window)
{
    @autoreleasepool {
        // On Cocoa QWindow::winId() is the content NSView.
        auto *view = reinterpret_cast<NSView *>(window.winId());
        NSWindow *native = view.window;
        const int titleBarHeight = window.property("macTitleBarHeight").toInt();
        if (!(native.styleMask & NSWindowStyleMaskTitled) || titleBarHeight <= 0)
            return false;

        const NSSize contentSize = view.bounds.size;
        native.styleMask |= NSWindowStyleMaskFullSizeContentView;
        native.titleVisibility = NSWindowTitleHidden;

        // Keep native window behavior while QML owns the fixed design height.
        auto *toolbar = [[NSToolbar alloc] initWithIdentifier:@"AuroraMainWindow"];
        if (@available(macOS 11.0, *)) {
            native.toolbarStyle = NSWindowToolbarStyleUnifiedCompact;
            native.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
        }
        native.toolbar = toolbar;
        [toolbar release];
        native.titlebarAppearsTransparent = YES;

        if (!NSEqualSizes(view.bounds.size, contentSize))
            [native setContentSize:contentSize];

        const auto sync = [&window, titleBarHeight] { syncWindowChrome(window, titleBarHeight); };
        sync();
        QObject::connect(&window, &QWindow::windowStateChanged, &window, sync);
        QObject::connect(&window, &QWindow::visibilityChanged, &window, sync);
        QObject::connect(&window, &QWindow::heightChanged, &window, sync);
        QObject::connect(&window, &QWindow::widthChanged, &window, sync);
        return (native.styleMask & NSWindowStyleMaskFullSizeContentView) &&
            native.titlebarAppearsTransparent &&
            [native standardWindowButton:NSWindowCloseButton] != nil &&
            [native standardWindowButton:NSWindowMiniaturizeButton] != nil &&
            [native standardWindowButton:NSWindowZoomButton] != nil;
    }
}

void configureMacSessionDialog(QWindow &window)
{
    auto *view = reinterpret_cast<NSView *>(window.winId());
    NSWindow *native = view.window;
    if (!native) return;
    native.hidesOnDeactivate = NO;
    native.opaque = NO;
    native.backgroundColor = [NSColor clearColor];
    native.hasShadow = YES;
    native.collectionBehavior = NSWindowCollectionBehaviorMoveToActiveSpace |
                                NSWindowCollectionBehaviorFullScreenAuxiliary;
    native.level = NSModalPanelWindowLevel;
}

void presentMacSessionDialog(QWindow &window)
{
    configureMacSessionDialog(window);
    auto *view = reinterpret_cast<NSView *>(window.winId());
    NSWindow *native = view.window;
    if (!native) return;

    const NSPoint pointer = [NSEvent mouseLocation];
    NSScreen *targetScreen = nil;
    for (NSScreen *screen in [NSScreen screens]) {
        if (NSPointInRect(pointer, screen.frame)) {
            targetScreen = screen;
            break;
        }
    }
    if (!targetScreen) targetScreen = [NSScreen mainScreen];
    if (targetScreen) {
        const NSRect area = targetScreen.visibleFrame;
        const NSRect frame = native.frame;
        const CGFloat x = std::round(NSMidX(area) - frame.size.width / 2.0);
        const CGFloat y = std::round(NSMidY(area) - frame.size.height / 2.0);
        [native setFrameOrigin:NSMakePoint(x, y)];
    }

    // Activate only this process without NSApplicationActivateAllWindows so Aurora's
    // main window does not jump above the separate AuroraStream window or switch Spaces.
    [[NSRunningApplication currentApplication]
        activateWithOptions:NSApplicationActivateIgnoringOtherApps];
    [native makeKeyAndOrderFront:nil];
    [native orderFrontRegardless];
}
