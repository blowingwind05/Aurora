// SPDX-License-Identifier: GPL-3.0-only
#include "MacUpdater.h"
#include "MacUpdateSources.h"
#include "../desktop/DesktopLog.h"

#import <AppKit/AppKit.h>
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
- (void)checkForUpdates;
- (instancetype)initWithHostBundle:(NSBundle *)host applicationBundle:(NSBundle *)application
                        userDriver:(id)driver delegate:(id)hooks;
@end

@protocol AuroraSparkleItem <NSObject>
@property(nonatomic, readonly) NSString *displayVersionString;
@property(nonatomic, readonly) NSString *versionString;
@property(nonatomic, readonly) NSURL *fileURL;
@property(nonatomic, readonly) uint64_t contentLength;
@property(nonatomic, readonly, getter=isDeltaUpdate) BOOL deltaUpdate;
@property(nonatomic, readonly, getter=isInformationOnlyUpdate) BOOL informationOnlyUpdate;
@property(nonatomic, readonly) NSDictionary *propertiesDictionary;
@end

@protocol AuroraAppcast <NSObject>
@property(nonatomic, readonly) NSArray<id<AuroraSparkleItem>> *items;
@end

@protocol AuroraUpdateState <NSObject>
@property(nonatomic, readonly) NSInteger stage;
@end

// SPUUserUpdateState.h (Sparkle 2.11), NS_ENUM(NSInteger, ...).
constexpr NSInteger notDownloaded = 0;
constexpr NSInteger installChoice = 1;
typedef void (^UpdateReply)(NSInteger);

@protocol AuroraStandardDriver <NSObject>
- (instancetype)initWithHostBundle:(NSBundle *)host delegate:(id)hooks;
- (void)showUpdateFoundWithAppcastItem:(id)item state:(id)state reply:(UpdateReply)reply;
- (void)showUpdaterError:(NSError *)error acknowledgement:(void (^)(void))ack;
- (void)dismissUpdateInstallation;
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
    QNetworkAccessManager *network;
    QString architecture;
    bool selecting;
    NSString *sessionFeed;
    NSDictionary *currentManifest;
    NSDictionary *approvedManifest;
    NSDictionary *approvedItem;
    MacUpdate::DownloadPlan plan;
    MacUpdate::PackageRace *race;
    void (^afterRace)(void);
    QElapsedTimer downloadClock;
    MacUpdate::Report report;
    const char *failureReason;
}
@end

static MacUpdate::Package packageFor(id<AuroraSparkleItem> item, const QString &arch)
{
    NSString *installed = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleVersion"];
    return MacUpdate::package(QString::fromNSString(item.fileURL.absoluteString), arch,
                              QString::fromNSString(item.versionString), QString::fromNSString(installed),
                              item.contentLength, item.deltaUpdate);
}

// Compose the same public SPUUpdater + SPUStandardUserDriver pair as
// SPUStandardUpdaterController. Forward all other UI (including cancellation,
// authorization, extraction and relaunch) directly to the standard driver.
@interface AuroraUserDriver : NSObject
@property(nonatomic, strong) id<AuroraStandardDriver> standard;
@property(nonatomic, strong) AuroraUpdateDelegate *hooks;
@end

@implementation AuroraUserDriver
- (BOOL)respondsToSelector:(SEL)selector
{
    return [super respondsToSelector:selector] || [self.standard respondsToSelector:selector];
}

- (id)forwardingTargetForSelector:(SEL)selector
{
    return [self.standard respondsToSelector:selector] ? self.standard : [super forwardingTargetForSelector:selector];
}

- (void)showUpdateFoundWithAppcastItem:(id<AuroraSparkleItem>)item
                                 state:(id<AuroraUpdateState>)state reply:(UpdateReply)reply
{
    AuroraUpdateDelegate *hooks = self.hooks;
    const auto target = packageFor(item, hooks->architecture);
    if (state.stage != notDownloaded || item.informationOnlyUpdate || !target) {
        [self.standard showUpdateFoundWithAppcastItem:item state:state reply:reply];
        return;
    }

    // Never carry consent across a changed feed, signature, delta or installation stage.
    if (hooks->plan.retrying && [hooks->approvedManifest isEqual:hooks->currentManifest] &&
        [hooks->approvedItem isEqual:item.propertiesDictionary] && target.path == hooks->plan.offered.path) {
        [self.standard dismissUpdateInstallation]; // close the retry's checking window
        reply(installChoice);
        return;
    }

    hooks->approvedManifest = hooks->approvedItem = nil;
    hooks->plan.total.invalidate();
    hooks->plan.offered = target;
    hooks->race = new MacUpdate::PackageRace(*hooks->network, target, [hooks](bool cnb) {
        hooks->plan.firstCNB = cnb;
        hooks->race = nullptr;
        void (^resume)(void) = hooks->afterRace;
        hooks->afterRace = nil;
        if (resume)
            resume();
    }, 4500, hooks->report);
    // Race while the native offer is visible. Only an early Install reply waits.
    [self.standard showUpdateFoundWithAppcastItem:item state:state reply:^(NSInteger choice) {
        if (choice == installChoice) {
            hooks->approvedManifest = hooks->currentManifest;
            hooks->approvedItem = item.propertiesDictionary;
            if (hooks->race) {
                hooks->afterRace = ^{ reply(choice); };
                return;
            }
        }
        reply(choice);
    }];
}

- (void)showUpdaterError:(NSError *)error acknowledgement:(void (^)(void))ack
{
    if (self.hooks->plan.pending) {
        ack();
    } else {
        [self.standard showUpdaterError:error acknowledgement:ack];
    }
}
@end

@implementation AuroraUpdateDelegate
- (void)updater:(id)updater didFinishLoadingAppcast:(id<AuroraAppcast>)appcast
{
    currentManifest = appcast.items.count == 1 ? appcast.items.firstObject.propertiesDictionary : nil;
}

- (void)updater:(id)updater willDownloadUpdate:(id<AuroraSparkleItem>)item
     withRequest:(NSMutableURLRequest *)request
{
    const auto next = packageFor(item, architecture);
    if (!approvedItem || ![request.URL isEqual:item.fileURL] || !plan.begin(next))
        return;
    // Sparkle falls back immediately, without another offer callback.
    if (plan.offered.delta && !next.delta)
        report("full", MacUpdate::source(plan.cnb()), "switch", downloadClock.elapsed(), "delta-fallback", plan.total.elapsed());
    request.URL = [NSURL URLWithString:next.url(plan.cnb()).toNSString()];
    downloadClock.start();
    report(MacUpdate::stage(next.delta), MacUpdate::source(plan.cnb()), "download", 0,
           plan.retrying ? "retry" : "sparkle", plan.total.elapsed());
}

- (void)updater:(id)updater didDownloadUpdate:(id)item
{
    if (plan.active)
        report(MacUpdate::stage(plan.active.delta), MacUpdate::source(plan.cnb()), "downloaded",
               downloadClock.elapsed(), "sparkle", plan.total.elapsed());
}

- (void)updater:(id)updater failedToDownloadUpdate:(id<AuroraSparkleItem>)item error:(NSError *)error
{
    // SPUDownloader owns NSURLSession and exposes no resume data or task.
    // Its HTTP errors use SUDownloadError (SUErrors.h), with no HTTP status field.
    const bool http = [error.domain isEqualToString:@"SUSparkleErrorDomain"] && error.code == 2001;
    const bool transport = http || ([error.domain isEqualToString:NSURLErrorDomain] &&
        ((error.code <= NSURLErrorTimedOut && error.code >= NSURLErrorNotConnectedToInternet) ||
         error.code == NSURLErrorBadServerResponse || error.code == NSURLErrorCannotLoadFromNetwork));
    failureReason = http ? "http" : !transport ? "other" :
                    error.code == NSURLErrorTimedOut ? "timeout" : "network";
    plan.failed(packageFor(item, architecture), transport, approvedManifest != nil);
    if (plan.active)
        report(MacUpdate::stage(plan.active.delta), MacUpdate::source(plan.cnb()), "failed",
               downloadClock.elapsed(), failureReason, plan.total.elapsed());
}

- (void)userDidCancelDownload:(id)updater
{
    plan = {};
    approvedManifest = nil;
}

- (NSString *)feedURLStringForUpdater:(id)updater
{
    // nil outside an Aurora-initiated check leaves the packaged SUFeedURL intact.
    return sessionFeed;
}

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
    if (race) {
        race->cancel();
        race = nullptr;
    }
    afterRace = nil;
    currentManifest = nil;
    if (plan.retry()) {
        report(MacUpdate::stage(plan.offered.delta), MacUpdate::source(plan.cnb()), "switch",
               downloadClock.elapsed(), failureReason, plan.total.elapsed());
        // Sparkle has dismissed the failed session. Re-fetch the same feed,
        // retaining the original approval only for identical item metadata.
        [(id<AuroraSparkleUpdater>)updater checkForUpdates];
        return;
    }
    plan = {};
    approvedManifest = approvedItem = nil;
    if (!probing) {
        sessionFeed = nil;
        return;
    }
    // Reporting the badge can synchronously request details. Queue that request
    // together with any click during the probe, then reuse its validated source.
    const auto version = std::exchange(result, std::nullopt);
    if (version)
        available(*version, false);
    probing = false;
    const bool showDetails = std::exchange(detailsRequested, false);
    if (!showDetails || !version)
        sessionFeed = nil;
    if (showDetails && !checkMacUpdates())
        sessionFeed = nil;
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
id<AuroraSparkleUpdater> controller = nil;

void selectMacFeed(bool manual)
{
    delegate->selecting = true;
    MacUpdate::selectFeed(*delegate->network, delegate->architecture, [manual](QString url) {
        delegate->selecting = false;
        // A click while the background probe is selecting a source promotes
        // the same request to an interactive check.
        const bool requested = std::exchange(delegate->detailsRequested, false) || manual;
        if (url.isEmpty()) {
            if (requested) {
                NSAlert *alert = [NSAlert new];
                alert.messageText = @"无法检查更新";
                alert.informativeText = @"请检查网络连接后重试。";
                [alert runModal];
            }
            return;
        }
        if (controller.sessionInProgress || (!requested && delegate->busy()))
            return;
        delegate->sessionFeed = url.toNSString();
        delegate->probing = !requested;
        if (requested)
            [controller checkForUpdates];
        else
            [controller checkForUpdateInformation];
    }, MacUpdate::selectionTimeoutMs, delegate->report);
}
}

bool startMacUpdater(std::function<bool()> busy, std::function<void(QString, bool)> available,
                     DesktopLog *log)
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
        Class updaterClass = NSClassFromString(@"SPUUpdater");
        Class driverClass = NSClassFromString(@"SPUStandardUserDriver");
        if (!updaterClass || !driverClass)
            return false;
        AuroraUpdateDelegate *hooks = [AuroraUpdateDelegate new];
        const auto configured = QString::fromNSString(feed);
#if defined(Q_PROCESSOR_ARM_64)
        const QString arch = QStringLiteral("arm64");
#else
        const QString arch = QStringLiteral("x64");
#endif
        if (configured != MacUpdate::feed(arch, false))
            return false;
        hooks->report = [log](const char *stage, const char *source, const char *event,
                              qint64 elapsed, const char *reason, qint64 totalMs) {
            if (log)
                log->updateSource(stage, source, event, elapsed, reason, 0, totalMs);
        };
        hooks->architecture = arch;
        hooks->busy = std::move(busy);
        hooks->available = std::move(available);
        AuroraUserDriver *driver = [AuroraUserDriver new];
        driver.hooks = hooks;
        driver.standard = [[driverClass alloc] initWithHostBundle:app delegate:hooks];
        if (!driver.standard)
            return false;
        id<AuroraSparkleUpdater> candidate =
            [[updaterClass alloc] initWithHostBundle:app applicationBundle:app userDriver:driver delegate:hooks];
        // Override any persisted automatic preferences from older builds before startup.
        candidate.automaticallyChecksForUpdates = NO;
        candidate.automaticallyDownloadsUpdates = NO;
        if (![candidate startUpdater:&error]) {
            NSLog(@"Could not start Sparkle: %@", error.localizedDescription);
            return false;
        }
        hooks->network = new QNetworkAccessManager(QCoreApplication::instance());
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
        if (!controller || delegate->selecting || delegate->probing ||
            controller.sessionInProgress || delegate->busy())
            return false;
        // Scheduled checks can present UI or leave a gentle reminder session open.
        selectMacFeed(false);
        return true;
    }
}

bool checkMacUpdates()
{
    @autoreleasepool {
        if (!controller)
            return false;
        if (delegate->selecting || delegate->probing) {
            delegate->detailsRequested = true;
            return true;
        }
        // An active standard driver can bring an existing dialog back into focus.
        if (controller.sessionInProgress) {
            if (controller.canCheckForUpdates)
                [controller checkForUpdates];
            return true;
        }
        if (!controller.canCheckForUpdates)
            return false;
        if (delegate->sessionFeed)
            [controller checkForUpdates];
        else
            selectMacFeed(true);
        return true;
    }
}
