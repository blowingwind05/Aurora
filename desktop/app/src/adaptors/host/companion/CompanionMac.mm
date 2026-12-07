// SPDX-License-Identifier: GPL-3.0-only
#include "HostCompanionServer.h"
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import <CoreGraphics/CoreGraphics.h>
#import <IOKit/pwr_mgt/IOPMLib.h>
#include <dlfcn.h>
#include <QScopeGuard>

namespace Aurora::Host {
CompanionPlatform nativeCompanionPlatform()
{
    return {[](QString &text) -> QString {
        @autoreleasepool {
            NSPasteboard *board = NSPasteboard.generalPasteboard;
            NSInteger snapshot = board.changeCount;
            NSArray<NSPasteboardType> *types = board.types;
            return readClipboardText(text, [types](const QString &type){ return [types containsObject:type.toNSString()]; },
                [board, snapshot](QString &out) -> QString {
                    if (board.changeCount != snapshot) return {};
                    NSString *value = [board stringForType:NSPasteboardTypeString];
                    if (board.changeCount != snapshot || !value) return {};
                    if ([value lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > CompanionChunkLimit) return "clipboard exceeds size limit";
                    out = QString::fromNSString(value);
                    return {};
                });
        }
    }, [](const QString &text) -> QString {
        @autoreleasepool {
            NSPasteboard *board = NSPasteboard.generalPasteboard;
            [board clearContents];
            return [board setString:text.toNSString() forType:NSPasteboardTypeString] ? QString{} : QStringLiteral("clipboard write failed");
        }
    }, [](const QString &action) -> QString {
        if (action == "lock") {
            auto lib = dlopen("/System/Library/PrivateFrameworks/login.framework/Versions/Current/login", RTLD_LOCAL | RTLD_LAZY);
            if (!lib) return "screen lock unavailable";
            auto close = qScopeGuard([&]{ dlclose(lib); });
            auto lock = reinterpret_cast<int (*)()>(dlsym(lib, "SACLockScreenImmediate"));
            return lock && lock() == 0 ? QString{} : QStringLiteral("screen lock failed");
        }
        if (action == "sleep") {
            auto handle = IOPMFindPowerManagement(MACH_PORT_NULL);
            if (!handle) return "power control unavailable";
            auto result = IOPMSleepSystem(handle);
            IOServiceClose(handle);
            return result == kIOReturnSuccess ? QString{} : QStringLiteral("sleep failed");
        }
        if (action != "restart" && action != "shutdown") return "invalid power action";
        ProcessSerialNumber system{0, kSystemProcess};
        AEAddressDesc target{};
        AppleEvent event{};
        auto cleanup = qScopeGuard([&]{ AEDisposeDesc(&event); AEDisposeDesc(&target); });
        if (AECreateDesc(typeProcessSerialNumber, &system, sizeof(system), &target) != noErr ||
            AECreateAppleEvent(kCoreEventClass, action == "restart" ? kAERestart : kAEShutDown, &target,
                               kAutoGenerateReturnID, kAnyTransactionID, &event) != noErr ||
            AESendMessage(&event, nullptr, kAENoReply, kAEDefaultTimeout) != noErr) return "power request failed";
        return {};
    }, [](bool &locked, bool &supported) -> QString {
        const auto session = CGSessionCopyCurrentDictionary();
        supported = session != nullptr;
        locked = false;
        if (!session) return {};
        auto release = qScopeGuard([&]{ CFRelease(session); });
        const auto value = CFDictionaryGetValue(session, CFSTR("CGSSessionScreenIsLocked"));
        if (value && CFGetTypeID(value) != CFBooleanGetTypeID()) return "invalid macOS screen lock state";
        locked = value && CFBooleanGetValue(static_cast<CFBooleanRef>(value));
        return {};
    }};
}
}
