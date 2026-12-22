// SPDX-License-Identifier: GPL-3.0-only
#include "MacUpdater.h"

#import <Foundation/Foundation.h>
#include <QCoreApplication>
#include <QTimer>
#include <utility>

// Load the packaged framework lazily so source-built development binaries can
// still run without a separately installed Sparkle SDK.
@protocol AuroraSparkleUpdater <NSObject>
- (BOOL)startUpdater:(NSError **)error;
@end

@protocol AuroraSparkleController <NSObject>
@property(nonatomic, readonly) id<AuroraSparkleUpdater> updater;
- (instancetype)initWithStartingUpdater:(BOOL)startingUpdater
                        updaterDelegate:(id)updaterDelegate
                     userDriverDelegate:(id)userDriverDelegate;
- (void)checkForUpdates:(id)sender;
@end

// SPUStandardUserDriverDelegate and SPUUpdaterDelegate, Sparkle 2.11.
@interface AuroraUpdateDelegate : NSObject {
@public
    std::function<bool()> busy;
    std::function<void()> available;
}
@end

@implementation AuroraUpdateDelegate
- (BOOL)supportsGentleScheduledUpdateReminders { return YES; }

- (BOOL)standardUserDriverShouldHandleShowingScheduledUpdate:(id)item
                                        andInImmediateFocus:(BOOL)focus
{
    return NO;
}

- (void)standardUserDriverWillHandleShowingUpdate:(BOOL)handled
                                       forUpdate:(id)item state:(id)state
{
    if (!handled)
        available();
}

// A veto in updaterShouldRelaunchApplication would abort the installation
// before Sparkle offers this one-shot continuation.
- (void)waitForIdle:(void (^)(void))install
{
    QTimer::singleShot(1000, QCoreApplication::instance(), [self, install] {
        if (self->busy())
            [self waitForIdle:install];
        else
            install();
    });
}

- (BOOL)updater:(id)updater shouldPostponeRelaunchForUpdate:(id)item
                                         untilInvokingBlock:(void (^)(void))install
{
    if (!busy())
        return NO;
    [self waitForIdle:[install copy]];
    return YES;
}
@end

namespace {
// Sparkle holds weak delegate references.
AuroraUpdateDelegate *delegate = nil;
id<AuroraSparkleController> controller = nil;
}

bool startMacUpdater(std::function<bool()> busy, std::function<void()> available)
{
    @autoreleasepool {
        if (controller)
            return true;
        if (!busy || !available || !QCoreApplication::instance())
            return false;
        NSBundle *app = NSBundle.mainBundle;
        NSString *feed = [app objectForInfoDictionaryKey:@"SUFeedURL"];
        NSString *key = [app objectForInfoDictionaryKey:@"SUPublicEDKey"];
        if (![feed isKindOfClass:NSString.class] || ![key isKindOfClass:NSString.class] ||
            ![[NSURL URLWithString:feed].scheme isEqualToString:@"https"] ||
            [[NSData alloc] initWithBase64EncodedString:key options:0].length != 32)
            return false;

        NSURL *frameworkURL = [app.privateFrameworksURL URLByAppendingPathComponent:@"Sparkle.framework"];
        NSBundle *framework = [NSBundle bundleWithURL:frameworkURL];
        NSError *error = nil;
        if (![framework loadAndReturnError:&error]) {
            NSLog(@"Could not load the bundled Sparkle updater: %@", error.localizedDescription);
            return false;
        }
        Class updaterClass = NSClassFromString(@"SPUStandardUpdaterController");
        if (!updaterClass)
            return false;
        AuroraUpdateDelegate *hooks = [AuroraUpdateDelegate new];
        hooks->busy = std::move(busy);
        hooks->available = std::move(available);
        id<AuroraSparkleController> candidate =
            [[updaterClass alloc] initWithStartingUpdater:NO updaterDelegate:hooks userDriverDelegate:hooks];
        if (![candidate.updater startUpdater:&error]) {
            NSLog(@"Could not start Sparkle: %@", error.localizedDescription);
            return false;
        }
        delegate = hooks;
        controller = candidate;
        return true;
    }
}

bool checkMacUpdates()
{
    @autoreleasepool {
        if (!controller)
            return false;
        [controller checkForUpdates:nil];
        return true;
    }
}
