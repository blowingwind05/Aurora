// SPDX-License-Identifier: GPL-3.0-only
#include "MacUpdater.h"

#import <Foundation/Foundation.h>
#include <QCoreApplication>
#include <QTimer>
#include <optional>
#include <utility>

// Load the packaged framework lazily so source-built development binaries can
// still run without a separately installed Sparkle SDK.
@protocol AuroraSparkleUpdater <NSObject>
@property(nonatomic) BOOL automaticallyChecksForUpdates;
@property(nonatomic) BOOL automaticallyDownloadsUpdates;
@property(nonatomic, readonly) BOOL sessionInProgress;
@property(nonatomic, readonly) BOOL canCheckForUpdates;
- (BOOL)startUpdater:(NSError **)error;
- (void)checkForUpdateInformation;
@end

@protocol AuroraSparkleItem <NSObject>
@property(nonatomic, readonly) NSString *displayVersionString;
@property(nonatomic, readonly) NSString *versionString;
@end

@protocol AuroraSparkleController <NSObject>
@property(nonatomic, readonly) id<AuroraSparkleUpdater> updater;
- (instancetype)initWithStartingUpdater:(BOOL)startingUpdater
                        updaterDelegate:(id)updaterDelegate
                     userDriverDelegate:(id)userDriverDelegate;
- (void)checkForUpdates:(id)sender;
@end

static QString updateVersion(id<AuroraSparkleItem> item)
{
    QString version = QString::fromNSString(item.displayVersionString).trimmed();
    return version.isEmpty() ? QString::fromNSString(item.versionString).trimmed() : version;
}

// SPUUpdaterDelegate and SPUStandardUserDriverDelegate, Sparkle 2.11.
@interface AuroraUpdateDelegate : NSObject {
@public
    std::function<bool()> busy;
    std::function<void(QString, bool)> available;
    bool probing;
    bool detailsRequested;
    std::optional<QString> result;
}
@end

@implementation AuroraUpdateDelegate
- (void)updater:(id)updater didFindValidUpdate:(id<AuroraSparkleItem>)item
{
    if (!probing)
        return;
    const QString version = updateVersion(item);
    if (!version.isEmpty())
        result = version;
}

// Covers manual checks too. Sparkle sends this when the alert gets attention
// or the user responds, including Remind Me Later. Keep the badge clickable.
- (void)standardUserDriverDidReceiveUserAttentionForUpdate:(id<AuroraSparkleItem>)item
{
    const QString version = updateVersion(item);
    if (!version.isEmpty())
        available(version, true);
}

- (void)updaterDidNotFindUpdate:(id)updater error:(NSError *)error
{
    if (probing)
        result = QString();
    else
        available(QString(), false);
}

- (void)updater:(id)updater didFinishUpdateCycleForUpdateCheck:(NSInteger)check
          error:(NSError *)error
{
    if (!probing)
        return;
    // Sparkle has released the session now. Qt may request details synchronously.
    probing = false;
    const auto version = std::exchange(result, std::nullopt);
    const bool showDetails = std::exchange(detailsRequested, false);
    if (version)
        available(*version, false);
    if (showDetails)
        checkMacUpdates();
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

bool startMacUpdater(std::function<bool()> busy, std::function<void(QString, bool)> available)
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
        // Override any persisted automatic preferences from older builds before startup.
        candidate.updater.automaticallyChecksForUpdates = NO;
        candidate.updater.automaticallyDownloadsUpdates = NO;
        if (![candidate.updater startUpdater:&error]) {
            NSLog(@"Could not start Sparkle: %@", error.localizedDescription);
            return false;
        }
        delegate = hooks;
        controller = candidate;
        return true;
    }
}

bool verifyMacUpdateLanguage()
{
    @autoreleasepool {
        NSBundle *app = NSBundle.mainBundle;
        if (![app objectForInfoDictionaryKey:@"SUFeedURL"])
            return true; // Development builds can run without Sparkle.
        NSURL *url = [app.privateFrameworksURL URLByAppendingPathComponent:@"Sparkle.framework"];
        NSBundle *sparkle = [NSBundle bundleWithURL:url];
        // Use the same bundle lookup as the updater, without picking a language by hand.
        for (NSString *key in @[@"Install Update", @"Remind Me Later", @"Skip This Version"]) {
            NSString *label = [sparkle localizedStringForKey:key value:nil table:@"Sparkle"];
            if (!label.length || [label isEqualToString:key]) {
                NSLog(@"Sparkle localization missing for %@ (app %@, framework %@)",
                      key, app.preferredLocalizations, sparkle.preferredLocalizations);
                return false;
            }
        }
        return true;
    }
}

bool checkMacUpdatesInBackground()
{
    @autoreleasepool {
        if (!controller || delegate->probing || controller.updater.sessionInProgress || delegate->busy())
            return false;
        // Scheduled checks can present UI or leave a gentle reminder session open.
        delegate->probing = true;
        [controller.updater checkForUpdateInformation];
        return true;
    }
}

bool checkMacUpdates()
{
    @autoreleasepool {
        if (!controller)
            return false;
        if (delegate->probing) {
            delegate->detailsRequested = true;
            return true;
        }
        // An active standard driver can bring an existing dialog back into focus.
        if (!controller.updater.canCheckForUpdates)
            return false;
        [controller checkForUpdates:nil];
        return true;
    }
}
