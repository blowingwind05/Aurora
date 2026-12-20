// SPDX-License-Identifier: GPL-3.0-only
#include "MacUpdater.h"

#import <Foundation/Foundation.h>

// Load the packaged framework lazily so source-built development binaries can
// still run without a separately installed Sparkle SDK.
@protocol AuroraSparkleController <NSObject>
- (instancetype)initWithStartingUpdater:(BOOL)startingUpdater
                        updaterDelegate:(id)updaterDelegate
                     userDriverDelegate:(id)userDriverDelegate;
- (void)checkForUpdates:(id)sender;
@end

namespace {
id<AuroraSparkleController> controller = nil;
}

void startMacUpdater()
{
    @autoreleasepool {
        if (controller)
            return;
        NSBundle *app = NSBundle.mainBundle;
        NSString *feed = [app objectForInfoDictionaryKey:@"SUFeedURL"];
        NSString *key = [app objectForInfoDictionaryKey:@"SUPublicEDKey"];
        if (![feed isKindOfClass:NSString.class] || ![key isKindOfClass:NSString.class] ||
            ![[NSURL URLWithString:feed].scheme isEqualToString:@"https"] ||
            [[NSData alloc] initWithBase64EncodedString:key options:0].length != 32)
            return;

        NSURL *frameworkURL = [app.privateFrameworksURL URLByAppendingPathComponent:@"Sparkle.framework"];
        NSBundle *framework = [NSBundle bundleWithURL:frameworkURL];
        NSError *error = nil;
        if (![framework loadAndReturnError:&error]) {
            NSLog(@"Could not load the bundled Sparkle updater: %@", error.localizedDescription);
            return;
        }
        Class updaterClass = NSClassFromString(@"SPUStandardUpdaterController");
        if (updaterClass)
            controller = [[updaterClass alloc] initWithStartingUpdater:YES updaterDelegate:nil userDriverDelegate:nil];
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
