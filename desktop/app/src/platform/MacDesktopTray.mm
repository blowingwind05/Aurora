// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopTray.h"

#include <QFile>

#import <AppKit/AppKit.h>

@interface AuroraStatusMenuTarget : NSObject {
@public
    DesktopTray *tray;
}
- (void)openAurora:(id)sender;
- (void)openSettings:(id)sender;
- (void)quitAurora:(id)sender;
@end

@implementation AuroraStatusMenuTarget
- (void)openAurora:(id)sender
{
    QMetaObject::invokeMethod(tray, &DesktopTray::openRequested, Qt::QueuedConnection);
}

- (void)openSettings:(id)sender
{
    QMetaObject::invokeMethod(tray, &DesktopTray::settingsRequested, Qt::QueuedConnection);
}

- (void)quitAurora:(id)sender
{
    QMetaObject::invokeMethod(tray, &DesktopTray::quitRequested, Qt::QueuedConnection);
}
@end

struct DesktopTray::MacTray
{
    NSImage *icon = nil;
    NSMenu *menu = nil;
    NSStatusItem *item = nil;
    AuroraStatusMenuTarget *target = nil;

    ~MacTray()
    {
        if (item) {
            [NSStatusBar.systemStatusBar removeStatusItem:item];
            [item release];
        }
        [menu release];
        [target release];
        [icon release];
    }
};

DesktopTray::DesktopTray() = default;
DesktopTray::~DesktopTray() = default;

bool DesktopTray::initialize()
{
    if (macTray)
        return true;

    QFile resource(QStringLiteral(":/aurora/brand/AuroraMenuBarTemplate.png"));
    if (!resource.open(QIODevice::ReadOnly))
        return false;
    const auto bytes = resource.readAll();
    auto native = std::make_unique<MacTray>();
    native->icon = [[NSImage alloc] initWithData:[NSData dataWithBytes:bytes.constData() length:bytes.size()]];
    if (!native->icon)
        return false;

    [native->icon setTemplate:YES];
    native->icon.size = NSMakeSize(18, 18);
    native->target = [[AuroraStatusMenuTarget alloc] init];
    native->target->tray = this;
    native->menu = [[NSMenu alloc] init];
    const auto addItem = [&native](const QString &title, SEL action) {
        auto *item = [native->menu addItemWithTitle:title.toNSString() action:action keyEquivalent:@""];
        item.target = native->target;
    };
    addItem(tr("打开 Aurora"), @selector(openAurora:));
    addItem(tr("设置"), @selector(openSettings:));
    [native->menu addItem:NSMenuItem.separatorItem];
    addItem(tr("退出 Aurora"), @selector(quitAurora:));
    macTray = std::move(native);
    return true;
}

bool DesktopTray::isAvailable() const { return bool(macTray); }
bool DesktopTray::isVisible() const { return macTray && macTray->item; }

void DesktopTray::setVisible(bool visible)
{
    if (!macTray || visible == isVisible())
        return;

    if (visible) {
        // Keep menu tracking in AppKit. Qt 6.6's status-item delegate assumes a mouse
        // event and can throw for a menu-bar event delivered by newer macOS releases.
        macTray->item = [[NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength] retain];
        macTray->item.button.image = macTray->icon;
        macTray->item.button.toolTip = tr("Aurora 远程桌面").toNSString();
        macTray->item.menu = macTray->menu;
    } else {
        [NSStatusBar.systemStatusBar removeStatusItem:macTray->item];
        [macTray->item release];
        macTray->item = nil;
    }
}
