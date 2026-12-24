// SPDX-License-Identifier: GPL-3.0-only
#define SDL_MAIN_HANDLED
#include "streaming/aurora-session-toolbar.h"
#include "aurora_video.h"
#include "streaming/aurora-session-privacy.h"
#include "backend/aurora-bitrate.h"
#include "qt-session/AuroraConnectionView.h"
#include "cli/aurora-mac-window.h"
#include "qt-session/AuroraMacTitleBarView.h"
#include "qt-session/AuroraMacControlsView.h"
#include "qt-session/AuroraMacPrivacyAppearanceView.h"

#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <objc/runtime.h>
#include <SDL_metal.h>
#include <SDL_syswm.h>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMutex>
#include <QQuickStyle>
#include <QPointer>
#include <QQmlApplicationEngine>
#include <QTemporaryDir>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>

bool installMacTitleBar(QWindow &window);

@protocol AuroraFullscreenTitleFixture
- (void)updateFullscreenTitleAt:(NSPoint)pointer time:(CFTimeInterval)now;
@end

namespace {
std::atomic<unsigned> privacyStatusReads{0};
std::atomic<unsigned> privacyEnableRequests{0};
std::atomic<unsigned> restoredPrivacyRequests{0};
std::atomic<unsigned> postSwitchDisplayReads{0};
constexpr char fixtureSafetySession[] = "0123456789abcdef0123456789abcdef";
QMutex safetyFixtureMutex;

bool isToolbarFixture(const AuroraPrivacyTarget& target)
{
    return target.endpoint == QLatin1String("127.0.0.1:47989") &&
           target.uuid == QLatin1String("12345678-1234-1234-1234-123456789abc");
}

AuroraPrivacyTarget fixtureTarget()
{
    return {QStringLiteral("127.0.0.1:47989"), QStringLiteral("12345678-1234-1234-1234-123456789abc"),
            QString::fromLatin1(fixtureSafetySession)};
}
}

AuroraPrivacyState runAuroraPrivacyCommand(const AuroraPrivacyTarget& target, AuroraPrivacyOperation action,
                                           const std::atomic<bool>& live, const std::atomic<bool>* requestLive)
{
    if (!live || (requestLive && !*requestLive)) return AuroraPrivacyState::Unavailable;
    if (isToolbarFixture(target) && qEnvironmentVariableIsSet("AURORA_FIXTURE_DEVICE_SETTINGS")) {
        if (action == AuroraPrivacyOperation::Status) return AuroraPrivacyState::Off;
        if (action == AuroraPrivacyOperation::DisplayOff) {
            ++restoredPrivacyRequests;
            return AuroraPrivacyState::DisplayOff;
        }
    }
    if (isToolbarFixture(target) && action == AuroraPrivacyOperation::Status) {
        return ++privacyStatusReads == 1 ? AuroraPrivacyState::Unavailable : AuroraPrivacyState::Off;
    }
    if (isToolbarFixture(target) && action == AuroraPrivacyOperation::Enable) {
        ++privacyEnableRequests;
        return AuroraPrivacyState::On;
    }
    if (isToolbarFixture(target) && action == AuroraPrivacyOperation::Disable)
        return AuroraPrivacyState::Off;
    std::abort();
}

AuroraPrivacyAppearanceReply runAuroraPrivacyAppearance(const AuroraPrivacyTarget& target,
    AuroraPrivacyAppearanceAction action, const QString& file, const std::atomic<bool>& sessionLive,
    const std::atomic<bool>& editorLive)
{
    if (isToolbarFixture(target) && action == AuroraPrivacyAppearanceAction::Read &&
        file.isEmpty() && sessionLive && editorLive)
        return {AuroraPrivacyAppearanceState::Default, {}};
    if (!sessionLive || !editorLive) return {};
    std::abort();
}

QByteArray runAuroraDisplayCommand(const AuroraPrivacyTarget& target, const QString& operation, const QString& id,
                                   const std::atomic<bool>& live, const QStringList& parameters,
                                   const std::atomic<bool>* requestLive)
{
    if (!live || (requestLive && !*requestLive)) return {};
    if (isToolbarFixture(target) && operation == QStringLiteral("list") && id.isEmpty() && parameters.isEmpty()) {
        if (qEnvironmentVariableIsSet("AURORA_FIXTURE_DEVICE_SETTINGS")) {
            const bool switched = restoredPrivacyRequests && ++postSwitchDisplayReads > 1;
            if (switched) {
                return R"({"status":"ok","activeDisplayId":20,"canCreate":false,"canSelect":false,
                    "displays":[{"id":20,"name":"Physical screen","kind":"physical","ready":true,"removable":false}]})";
            }
            return R"({"status":"ok","activeDisplayId":10,"canCreate":true,"canSelect":true,
                "displays":[{"id":10,"name":"Physical screen","kind":"physical","ready":true,"removable":false}]})";
        }
        return QByteArrayLiteral("unsupported");
    }
    std::abort();
}

QByteArray runAuroraBitrateCommand(const AuroraPrivacyTarget& target, const AuroraBitrate::Request& request,
                                  const std::atomic<bool>& live, const std::atomic<bool>* requestLive)
{
    if (!live || (requestLive && !*requestLive)) return {};
    if (isToolbarFixture(target) && !request.setting())
        return QByteArrayLiteral("unsupported");
    std::abort();
}

// The toolbar fixture has no paired host. Keep remote calls out of the UI tests.
AuroraPairedControlResult runAuroraPairedControl(const QStringList&, bool, QDeadlineTimer,
                                               std::function<bool()>, const AuroraManualSafety*)
{
    return {1, {}};
}

QByteArray runAuroraSessionSafetyCommand(const AuroraPrivacyTarget& target, const QString& sessionId,
                                        const QString& action, const std::atomic<bool>& live, int,
                                        const std::atomic<bool>* requestLive)
{
    if (!live || (requestLive && !*requestLive)) return {};
    if (!isToolbarFixture(target) || sessionId != QLatin1String(fixtureSafetySession))
        std::abort();

    QMutexLocker lock(&safetyFixtureMutex);
    const auto gainReads = qEnvironmentVariable("AURORA_FIXTURE_GAIN_READS");
    if (!gainReads.isEmpty() && (action == QLatin1String("gain-status") || action == QLatin1String("gain-37"))) {
        QFile current(gainReads + QStringLiteral(".value"));
        if (action == QLatin1String("gain-37")) {
            if (!current.open(QIODevice::WriteOnly) || current.write("37") != 2) std::abort();
            return {}; // The host applied the gain and the acknowledgment was lost.
        }
        QFile reads(gainReads);
        if (!reads.open(QIODevice::WriteOnly | QIODevice::Append)) std::abort();
        const bool first = reads.size() == 0;
        if (reads.write("1", 1) != 1) std::abort();
        if (first) return "unavailable";
        return current.open(QIODevice::ReadOnly) && current.readAll() == "37" ? "gain 37" : "gain 65";
    }

    const auto devicePath = qEnvironmentVariable("AURORA_FIXTURE_DEVICE_SETTINGS");
    const auto retryPath = qEnvironmentVariable("AURORA_TEST_SAFETY_REQUESTS");
    const bool remembered = !devicePath.isEmpty();
    if (remembered || (!retryPath.isEmpty() && (action == QLatin1String("status") || action == QLatin1String("mute-off")))) {
        QFile requests(remembered ? devicePath : retryPath);
        if (!requests.open(QIODevice::ReadWrite | QIODevice::Append) || !requests.seek(0)) std::abort();
        const auto prior = requests.readAll().split('\n');
        const auto record = action.toLatin1() + '\n';
        if (requests.write(record) != record.size() || !requests.flush()) std::abort();
        if (remembered) {
            if (action == QLatin1String("status"))
                return prior.contains("status") ? "ok 0 1 0 1 1 1" : "starting 0 1 0 0 0 1";
            if (action == QLatin1String("lock-on")) return "ok 0 1 1 1 1 1";
            if (action == QLatin1String("gain-status")) return "gain 65";
            if (action == QLatin1String("gain-51")) return "gain 51";
            std::abort();
        }
        if (action == QLatin1String("mute-off")) return "pending";
        if (!prior.contains("status")) return "unavailable";
        return prior.count("mute-off") >= 2 ? "ok 0 1 0 1 1 1" : "ok 1 1 0 1 1 1";
    }

    if (action == QLatin1String("status")) {
        const auto path = qEnvironmentVariable("AURORA_FIXTURE_SAFETY_READS");
        if (!path.isEmpty()) {
            QFile reads(path);
            if (!reads.open(QIODevice::WriteOnly | QIODevice::Append)) std::abort();
            const bool first = reads.size() == 0;
            if (reads.write("1", 1) != 1) std::abort();
            if (first) return "unavailable";
        }
        return "ok 0 1 0 1 1 1";
    }
    if (action == QLatin1String("gain-status")) return "gain 65";
    if (action == QLatin1String("gain-51")) return "gain 51";
    std::abort();
}

namespace {

bool check(bool value, const char* message)
{
    if (!value) std::fprintf(stderr, "FAIL %s\n", message);
    return value;
}

void postClick(NSView* view, const QRectF& bounds)
{
    const CGPoint anchor = CGPointMake(bounds.center().x(),
        view.isFlipped ? bounds.center().y() : NSHeight(view.bounds) - bounds.center().y());
    const NSPoint point = [view convertPoint:anchor toView:nil];
    const NSTimeInterval now = NSProcessInfo.processInfo.systemUptime;
    for (NSEventType type : {NSEventTypeLeftMouseDown, NSEventTypeLeftMouseUp}) {
        [NSApp postEvent:[NSEvent mouseEventWithType:type location:point
            modifierFlags:0 timestamp:now windowNumber:view.window.windowNumber
            context:nil eventNumber:0 clickCount:1 pressure:type == NSEventTypeLeftMouseDown ? 1 : 0] atStart:NO];
    }
}

void postKey(NSWindow* window, unsigned short code, NSString* text)
{
    const NSTimeInterval now = NSProcessInfo.processInfo.systemUptime;
    for (NSEventType type : {NSEventTypeKeyDown, NSEventTypeKeyUp}) {
        [NSApp postEvent:[NSEvent keyEventWithType:type location:NSZeroPoint
            modifierFlags:0 timestamp:now windowNumber:window.windowNumber
            context:nil characters:text charactersIgnoringModifiers:text isARepeat:NO keyCode:code] atStart:NO];
    }
}

bool routeStreamKey(SDL_Window* window, SDL_Scancode scan, SDL_Keycode key)
{
    SDL_KeyboardEvent event{};
    event.windowID = SDL_GetWindowID(window);
    event.keysym.scancode = scan;
    event.keysym.sym = key;
    event.type = SDL_KEYDOWN;
    const bool pressed = auroraRouteLocalSessionKey(window, event, false);
    event.type = SDL_KEYUP;
    const bool released = auroraRouteLocalSessionKey(window, event, false);
    return pressed && released;
}

struct Viewer {
    SDL_Window* sdl = nullptr;
    SDL_MetalView metal = nullptr;
    NSWindow* window = nil;
    NSView* video = nil;
    NSSize videoSize = {};
    NSRect metalFrame = {};
    int releaseEvents = 0;
    int fullscreenEvents = 0;

    Viewer()
    {
        sdl = SDL_CreateWindow("Aurora toolbar fixture", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                               850, 440, SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_METAL);
        if (!sdl) return;
        SDL_SysWMinfo info{};
        SDL_VERSION(&info.version);
        if (!SDL_GetWindowWMInfo(sdl, &info) || info.subsystem != SDL_SYSWM_COCOA) return;
        window = info.info.cocoa.window;
        // Production starts with a visible SDL window. Capture the baseline
        // after Cocoa applies its initial on-screen frame and backing scale.
        SDL_ShowWindow(sdl);
        SDL_PumpEvents();
        metal = SDL_Metal_CreateView(sdl);
        video = window.contentView;
        videoSize = video.bounds.size;
        metalFrame = reinterpret_cast<NSView*>(metal).frame;
    }

    ~Viewer()
    {
        if (!sdl) return;
        closeAuroraFullscreenControls(sdl);
        clearAuroraSessionToolbar(sdl);
        QThreadPool::globalInstance()->waitForDone();
        if (metal) SDL_Metal_DestroyView(metal);
        SDL_DestroyWindow(sdl);
    }

    bool install(const std::shared_ptr<AuroraSessionPrivacy>& privacy = {})
    {
        if (!window || !metal ||
            !installAuroraSessionToolbar(sdl, QStringLiteral("Fixture"), false, privacy, 850, 440)) return false;
        SDL_ShowWindow(sdl);
        [NSApp activateIgnoringOtherApps:YES];
        [window makeKeyAndOrderFront:nil];
        return true;
    }

    template<class Predicate>
    bool wait(Predicate done)
    {
        QElapsedTimer deadline;
        deadline.start();
        while (!done() && !deadline.hasExpired(2500)) {
            @autoreleasepool {
                serviceAuroraQtChrome(sdl);
                SDL_Event event{};
                if (!SDL_WaitEventTimeout(&event, 16)) continue;
                if (event.type == SDL_USEREVENT && event.user.code == static_cast<Sint32>(AuroraToolbarAction::ReleaseMouse))
                    ++releaseEvents;
                if (event.type == SDL_USEREVENT && event.user.windowID == SDL_GetWindowID(sdl) &&
                    event.user.code == static_cast<Sint32>(AuroraToolbarAction::ToggleFullscreen))
                    ++fullscreenEvents;
                if (event.type == SDL_USEREVENT && event.user.code == static_cast<Sint32>(AuroraToolbarAction::SyncFullscreenChrome))
                    syncAuroraSessionFullscreenChrome(sdl);
                if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP)
                    auroraRouteLocalSessionKey(sdl, event.key, false);
            }
        }
        return done();
    }
};

QQuickItem* visibleItemNamed(QQuickItem* root, const QString& name)
{
    if (!root || !root->isVisible()) return nullptr;
    if (root->objectName() == name && root->width() > 0 && root->height() > 0) return root;
    for (auto* child : root->childItems()) {
        if (auto* found = visibleItemNamed(child, name)) return found;
    }
    return nullptr;
}

bool clickQuickControl(QQuickItem* item)
{
    return item && item->isVisible() && item->isEnabled() && QMetaObject::invokeMethod(item, "clicked");
}

AuroraMacControlsView* openSettingsPage(Viewer& viewer, const QString& page)
{
    AuroraMacControlsView* controls = nullptr;
    QQuickItem* entry = nullptr;
    if (!check(viewer.wait([&] {
        for (auto* window : QGuiApplication::allWindows()) {
            auto* view = qobject_cast<AuroraMacControlsView*>(window);
            if (!view || !view->isVisible()) continue;
            entry = visibleItemNamed(view->rootObject(), QStringLiteral("controlPage:") + page);
            if (entry) {
                controls = view;
                return true;
            }
        }
        return false;
    }), "find the setting category in the shared control center")) return nullptr;
    auto* view = reinterpret_cast<NSView*>(controls->winId());
    postClick(view, entry->mapRectToScene(QRectF(0, 0, entry->width(), entry->height())));
    if (!check(viewer.wait([&] { return visibleItemNamed(controls->rootObject(), QStringLiteral("controlBack")); }),
               "show the shared QML settings page")) return nullptr;
    return controls;
}

bool testAudioPage(Viewer& viewer, const QString& gainReads)
{
    auto* controls = openSettingsPage(viewer, QStringLiteral("audio"));
    if (!controls) return false;
    auto* root = controls->rootObject();
    if (!check(viewer.wait([&] { return visibleItemNamed(root, QStringLiteral("captureAudioGainSlider")); }) &&
               !visibleItemNamed(root, QStringLiteral("remoteAudioMuted")),
               "offer remote mute only on the shared Safety page when live mute is available")) return false;
    QQuickItem* slider = nullptr;
    if (!check(viewer.wait([&] {
        slider = visibleItemNamed(root, QStringLiteral("captureAudioGainSlider"));
        return slider && slider->isEnabled() && slider->property("value").toInt() == 65;
    }) && QFileInfo(gainReads).size() >= 2, "recover capture gain after the startup status was unavailable")) return false;
    for (const auto value : {37, 51}) {
        slider->setProperty("value", value);
        QMetaObject::invokeMethod(slider, "moved");
    }
    if (!check(viewer.wait([&] {
        const auto state = root->property("controlState").toMap();
        return state.value("audioGain").toMap().value("confirmedValue").toInt() == 51;
    }) && QFileInfo(gainReads).size() >= 3, "read back an unacknowledged write before applying the queued gain")) return false;
    auto* host = reinterpret_cast<NSView*>(controls->winId());
    postKey(host.window, 53, @"\033");
    return check(viewer.wait([&] { return visibleItemNamed(root, QStringLiteral("controlPage:audio")); }),
                 "return home from the shared audio page with Escape");
}

bool testAppearanceEditor(Viewer& viewer, const std::shared_ptr<AuroraSessionPrivacy>& privacy)
{
    auto* controls = openSettingsPage(viewer, QStringLiteral("safety"));
    if (!controls) return false;
    auto* root = controls->rootObject();
    auto* host = reinterpret_cast<NSView*>(controls->winId());
    auto* panel = (NSPanel*)host.window;
    auto* screensaver = visibleItemNamed(root, QStringLiteral("privacyScreen:screensaver"));
    if (!check(screensaver && viewer.wait([&] {
        return privacy->state == AuroraPrivacyState::Off && screensaver->isEnabled();
    }), "enable privacy controls after the background read confirms the mode")) return false;
    const auto reads = privacyStatusReads.load();
    if (!check(clickQuickControl(screensaver) && viewer.wait([&] {
        return privacy->state == AuroraPrivacyState::On;
    }) && privacyStatusReads.load() == reads && privacyEnableRequests.load() == 1,
               "confirm the requested privacy mode without another state read")) return false;
    if (!check(clickQuickControl(visibleItemNamed(root, QStringLiteral("privacyAppearance"))),
               "open the appearance editor from the shared safety page")) return false;

    QPointer<AuroraMacPrivacyAppearanceView> editor;
    if (!check(viewer.wait([&] {
        for (auto* window : QGuiApplication::allWindows()) {
            if (auto* view = qobject_cast<AuroraMacPrivacyAppearanceView*>(window)) editor = view;
        }
        return editor && editor->rootObject()->property("available").toBool();
    }), "load the appearance editor and read the fixture default")) return false;
    auto* view = reinterpret_cast<NSView*>(editor->winId());
    if (!check(view.window == panel && panel.parentWindow == viewer.window &&
               (panel.collectionBehavior & NSWindowCollectionBehaviorFullScreenAuxiliary) && auroraPrivacyEditorOwnsInput(),
        "reuse the playback auxiliary panel and route input locally")) return false;
    auto* close = visibleItemNamed(editor->rootObject(), QStringLiteral("privacyEditorClose"));
    if (!check(close, "locate the appearance editor close button")) return false;
    postClick(view, close->mapRectToScene(QRectF(0, 0, close->width(), close->height())));
    if (!check(viewer.wait([&] { return !auroraPrivacyEditorOwnsInput() &&
        visibleItemNamed(root, QStringLiteral("privacyAppearance")); }), "close editor and restore the shared safety page"))
        return false;
    return check(viewer.wait([&] {
        return privacy->state == AuroraPrivacyState::On && privacy->canKeepApplication();
    }), "keep the screensaver active and allow playback replacement");
}

bool testQtToolbar()
{
    const QTemporaryDir safetyFixture;
    if (!check(safetyFixture.isValid(), "create the safety status fixture")) return false;
    Viewer viewer;
    const auto statusReads = safetyFixture.filePath(QStringLiteral("status-reads"));
    const auto gainReads = safetyFixture.filePath(QStringLiteral("gain-reads"));
    qputenv("AURORA_FIXTURE_SAFETY_READS", QFile::encodeName(statusReads));
    qputenv("AURORA_FIXTURE_GAIN_READS", QFile::encodeName(gainReads));
    auto privacy = std::make_shared<AuroraSessionPrivacy>(fixtureTarget());
    if (!check(viewer.install(privacy), "create SDL/Metal window and install toolbar")) return false;
    if (!check(viewer.wait([&] { return privacy->state == AuroraPrivacyState::Off; }) &&
               privacyStatusReads.load() == 2, "recover privacy status after one unavailable reply while starting playback")) return false;

    QPointer<AuroraMacTitleBarView> bar;
    for (auto* window : QGuiApplication::allWindows()) {
        if (auto* view = qobject_cast<AuroraMacTitleBarView*>(window)) bar = view;
    }
    if (!check(bar, "Qt titlebar exists")) return false;
    bool frame = false;
    QObject frameObserver;
    QObject::connect(bar.data(), &QQuickWindow::frameSwapped, &frameObserver,
                     [&] { frame = true; }, Qt::QueuedConnection);
    bar->requestUpdate();
    if (!check(viewer.wait([&] { return frame && viewer.window.keyWindow; }), "draw through the SDL Cocoa pump")) return false;

    auto* view = reinterpret_cast<NSView*>(bar->winId());
    const auto preservesVideoGeometry = [&] {
        if (!bar) return false;
        const NSRect toolbar = [view convertRect:view.bounds toView:nil];
        const NSRect video = [viewer.video convertRect:viewer.video.bounds toView:nil];
        return view.window == viewer.window && NSHeight(toolbar) == 44 &&
               NSMinY(toolbar) >= NSMaxY(video) - 1 &&
               viewer.video == viewer.window.contentView &&
               NSEqualSizes(viewer.videoSize, viewer.video.bounds.size) &&
               NSEqualRects(viewer.metalFrame, reinterpret_cast<NSView*>(viewer.metal).frame);
    };
    if (!check(viewer.wait(preservesVideoGeometry), "44-point toolbar outside the SDL/Metal view")) {
        const auto height = bar ? NSHeight(view.bounds) : 0;
        const auto title = bar ? [view convertRect:view.bounds toView:nil] : NSZeroRect;
        const auto video = [viewer.video convertRect:viewer.video.bounds toView:nil];
        const auto metal = reinterpret_cast<NSView*>(viewer.metal).frame;
        std::fprintf(stderr,
            "Cocoa layout: title=%s, height=%.2f, video=%s, expected video=%s, metal=%s, expected metal=%s, same content=%d, same window=%d\n",
            NSStringFromRect(title).UTF8String, double(height), NSStringFromRect(video).UTF8String,
            NSStringFromSize(viewer.videoSize).UTF8String, NSStringFromRect(metal).UTF8String,
            NSStringFromRect(viewer.metalFrame).UTF8String, viewer.video == viewer.window.contentView,
            bar && view.window == viewer.window);
        return false;
    }
    const auto closesTabGap = [&] {
        const auto tab = bar->activeDisplayTabRect();
        if (tab.isEmpty()) return false;
        const NSRect bounds = NSMakeRect(tab.x(), view.isFlipped ? tab.y() : NSHeight(view.bounds) - tab.bottom(),
                                         tab.width(), tab.height());
        const NSRect tabInWindow = [view convertRect:bounds toView:nil];
        const CGFloat bottom = NSMaxY(viewer.window.contentLayoutRect);
        if (NSMinY(tabInWindow) <= bottom) return true;

        NSView* frameView = viewer.video;
        while (frameView.superview) frameView = frameView.superview;
        for (NSView* child in frameView.subviews) {
            if (![child.identifier isEqualToString:@"AuroraQtDisplayTabFooter"] || child.hidden) continue;
            const NSRect foot = [child convertRect:child.bounds toView:nil];
            return std::abs(NSMinY(foot) - bottom) < 0.5 && std::abs(NSMaxY(foot) - NSMinY(tabInWindow)) < 0.5 &&
                   std::abs(NSMinX(foot) - NSMinX(tabInWindow)) < 0.5 && std::abs(NSWidth(foot) - NSWidth(tabInWindow)) < 0.5;
        }
        return false;
    };
    if (!check(viewer.wait(closesTabGap), "selected display tab fills AppKit padding to the video boundary")) {
        const auto tab = bar->activeDisplayTabRect();
        const auto toolbar = [view convertRect:view.bounds toView:nil];
        NSLog(@"Selected tab geometry: (%g %g %g %g), toolbar: %@, content: %@",
              tab.x(), tab.y(), tab.width(), tab.height(), NSStringFromRect(toolbar),
              NSStringFromRect(viewer.window.contentLayoutRect));
        return false;
    }
    if (!check([viewer.window standardWindowButton:NSWindowCloseButton] &&
               [viewer.window standardWindowButton:NSWindowMiniaturizeButton] &&
               [viewer.window standardWindowButton:NSWindowZoomButton], "three native window buttons")) return false;

    postClick(view, bar->connectionRect());
    if (!check(viewer.wait([&] {
        return bar && bar->rootObject()->property("panelKind").toString() == QStringLiteral("connection");
    }), "Cocoa coordinate click opens connection details")) return false;
    postClick(view, bar->controlsRect());
    if (!check(viewer.wait([&] {
        return bar && bar->rootObject()->property("panelKind").toString() == QStringLiteral("controls");
    }), "Cocoa coordinate click reaches the existing Qt control center")) return false;

    postKey(NSApp.keyWindow, 53, @"\033");
    if (!check(viewer.wait([&] {
        return bar && bar->rootObject()->property("panelKind").toString().isEmpty() && viewer.window.keyWindow;
    }), "Escape restores parent focus")) return false;

    auroraRestoreSessionVideoFocus(viewer.sdl);
    if (!check(routeStreamKey(viewer.sdl, SDL_SCANCODE_F6, SDLK_F6) && viewer.wait([&] {
        return bar && bar->activeFocusItem() && bar->activeFocusItem()->objectName() == QStringLiteral("controlCenter");
    }), "F6 reaches the Qt titlebar and stays local")) return false;
    const bool spaceStaysLocal = routeStreamKey(viewer.sdl, SDL_SCANCODE_SPACE, SDLK_SPACE);
    // SDL consumes the video copy of the event. Cocoa delivers Space to Qt.
    postKey(viewer.window, 49, @" ");
    if (!check(spaceStaysLocal && viewer.wait([&] {
        return bar && bar->rootObject()->property("panelKind").toString() == QStringLiteral("controls");
    }), "Space opens controls without forwarding a video key")) return false;

    if (!testAppearanceEditor(viewer, privacy)) return false;
    if (!check(viewer.wait([&] {
        const auto state = bar->rootObject()->property("sessionSafetySnapshot").toMap();
        return state.value("confirmed").toBool() && state.value("muteAvailable").toBool();
    }) && QFileInfo(statusReads).size() == 2, "recover the host safety state after the initial read failed")) return false;
    postKey(NSApp.keyWindow, 53, @"\033");
    if (!check(viewer.wait([&] {
        for (auto* window : QGuiApplication::allWindows()) {
            if (auto* view = qobject_cast<AuroraMacControlsView*>(window))
                return view->isVisible() && visibleItemNamed(view->rootObject(), QStringLiteral("controlPage:audio"));
        }
        return false;
    }), "return to the control center home")) return false;
    if (!testAudioPage(viewer, gainReads)) return false;
    postKey(NSApp.keyWindow, 53, @"\033");
    if (!check(viewer.wait([&] { return bar && bar->rootObject()->property("panelKind").toString().isEmpty(); }),
               "close the menu before resizing")) return false;

    SDL_SetWindowSize(viewer.sdl, 420, 250);
    if (!check(viewer.wait([&] { return bar && bar->rootObject()->property("tight").toBool(); }),
               "Qt titlebar follows an SDL window resize")) return false;
    if (!check(bar->hasButtonAt(bar->controlsRect().center()) &&
               bar->hasButtonAt(bar->connectionRect().center()) && viewer.releaseEvents >= 2,
               "narrow hit targets and existing SDL release actions")) return false;

    [view setHidden:YES];
    return check(viewer.wait([&] {
        return bar && view.window == viewer.window && !view.hiddenOrHasHiddenAncestor &&
            viewer.video == viewer.window.contentView && reinterpret_cast<NSView*>(viewer.metal).superview == viewer.video;
    }), "restore the Qt title bar after AppKit hides its native view");
}

bool testNativeToolbarWithQtControls()
{
    qputenv("AURORA_QT_SESSION", "0");
    Viewer viewer;
    if (!check(viewer.install(), "install with the native toolbar")) return false;
    if (!check([viewer.window.toolbar.items.firstObject.itemIdentifier isEqualToString:@"AuroraSessionContext"] &&
               viewer.video == viewer.window.contentView, "native toolbar preserves SDL content")) return false;

    NSButton* trigger = nil;
    for (NSToolbarItem* item in viewer.window.toolbar.items) {
        if (![item.itemIdentifier isEqualToString:@"AuroraSessionActions"]) continue;
        for (NSView* view in item.view.subviews) {
            if (![view isKindOfClass:NSButton.class]) continue;
            auto* button = (NSButton*)view;
            if (button.action == NSSelectorFromString(@"showControls:")) {
                trigger = button;
                break;
            }
        }
    }
    if (!check(trigger != nil, "the native toolbar contains a control center trigger")) return false;
    [trigger performClick:nil];
    return check(viewer.wait([] {
        for (auto* window : QGuiApplication::allWindows()) {
            if (auto* controls = qobject_cast<AuroraMacControlsView*>(window); controls && controls->isVisible()) {
                auto* root = controls->rootObject();
                return visibleItemNamed(root, QStringLiteral("controlPage:quality")) &&
                    visibleItemNamed(root, QStringLiteral("fullScreen"));
            }
        }
        return false;
    }), "the native toolbar opens the shared Qt control center even with Qt chrome disabled");
}

bool testPlaybackTeardownHidesWindow()
{
    qputenv("AURORA_QT_SESSION", "1");
    Viewer viewer;
    if (!check(viewer.install() && viewer.wait([&] { return viewer.window.visible; }),
               "show the playback window before teardown")) return false;
    hideAuroraSessionForTeardown(viewer.sdl);
    if (!check(viewer.wait([&] { return !viewer.window.visible && (SDL_GetWindowFlags(viewer.sdl) & SDL_WINDOW_HIDDEN); }),
               "hide the playback window before releasing video")) return false;
    clearAuroraSessionToolbar(viewer.sdl);
    return check(!viewer.window.visible, "removing the toolbar keeps the window hidden");
}

bool testFullscreenTransitions(bool revealOnly)
{
    SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, "1");
    Viewer viewer;
    if (!check(viewer.install(), "install the toolbar for native fullscreen")) return false;
    if (!check(NSEqualSizes(viewer.window.contentAspectRatio, NSZeroSize),
               "start with an unconstrained windowed aspect ratio"))
        return false;
    AuroraMacTitleBarView* title = nullptr;
    if (!check(viewer.wait([&] {
        for (auto* window : QGuiApplication::allWindows()) {
            if (auto* bar = qobject_cast<AuroraMacTitleBarView*>(window)) title = bar;
        }
        return title && title->isVisible() && title->onControls;
    }), "playback starts with a windowed title bar")) return false;

    const auto changeMode = [&](bool fullscreen) {
        prepareAuroraSessionToolbarForFullscreenChange(viewer.sdl);
        bool accepted = false;
        @try {
            accepted = SDL_SetWindowFullscreen(viewer.sdl, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) == 0;
        } @catch (NSException* exception) {
            std::fprintf(stderr, "Native fullscreen exception: %s\n", exception.reason.UTF8String);
            return false;
        }
        finishAuroraSessionToolbarFullscreenChange(viewer.sdl, accepted);
        const bool reached = accepted && viewer.wait([&] {
            return !auroraSessionToolbarTransitioning(viewer.sdl) &&
                bool(viewer.window.styleMask & NSWindowStyleMaskFullScreen) == fullscreen &&
                bool(viewer.window.toolbar.visible) != fullscreen &&
                title->isVisible() != fullscreen &&
                NSEqualSizes(viewer.window.contentAspectRatio, NSZeroSize);
        });
        if (!reached) {
            const auto aspect = viewer.window.contentAspectRatio;
            std::fprintf(stderr, "Fullscreen target=%d accepted=%d native=%d SDL=0x%x transition=%d toolbar=%d title=%d aspect=%gx%g\n",
                         fullscreen, accepted, bool(viewer.window.styleMask & NSWindowStyleMaskFullScreen),
                         SDL_GetWindowFlags(viewer.sdl), auroraSessionToolbarTransitioning(viewer.sdl),
                         viewer.window.toolbar.visible, title->isVisible(), aspect.width, aspect.height);
        }
        return reached;
    };

    const auto toggleFromControls = [&] {
        QQuickItem* button = nullptr;
        return viewer.wait([&] {
            for (auto* window : QGuiApplication::allWindows()) {
                if (auto* controls = qobject_cast<AuroraMacControlsView*>(window); controls && controls->isVisible())
                    button = visibleItemNamed(controls->rootObject(), QStringLiteral("fullScreen"));
            }
            return button != nullptr;
        }) && clickQuickControl(button);
    };
    for (int trial = 0; trial < (revealOnly ? 1 : 3); ++trial) {
        if (trial > 0) {
            [viewer.window setContentSize:trial == 1 ? NSMakeSize(960, 540) : NSMakeSize(800, 410)];
            QCoreApplication::processEvents();
        }
        const auto windowedFrame = viewer.window.frame;
        const auto windowedVideo = [viewer.video convertRectToBacking:viewer.video.bounds].size;
        const auto entry = viewer.fullscreenEvents;
        if (trial == 1) {
            auto* titleView = reinterpret_cast<NSView*>(title->winId());
            postClick(titleView, title->controlsRect());
            if (!check(toggleFromControls(), "open fullscreen from the windowed control center")) return false;
        } else {
            auto* green = [viewer.window standardWindowButton:NSWindowZoomButton];
            if (!check(green && green.enabled, "the native green button is available")) return false;
            [green performClick:nil];
        }
        if (!check(viewer.wait([&] { return viewer.fullscreenEvents == entry + 1; }),
                   "both entry points dispatch exactly one playback fullscreen request") ||
            !check(changeMode(true), "enter fullscreen with the title bar hidden")) return false;

        if (trial == 0) {
            auto controller = (id<AuroraFullscreenTitleFixture>)viewer.window.toolbar.delegate;
            const auto frame = viewer.window.frame;
            const NSPoint edge = NSMakePoint(NSMidX(frame), NSMaxY(viewer.window.screen.frame) - 1);
            const auto video = [viewer.window convertRectToScreen:[viewer.video convertRect:viewer.video.bounds toView:nil]];
            const auto viewport = aurora_viewport_compute(NSWidth(video), NSHeight(video), 850, 440, 1, 0, 0);
            const NSPoint innerEdge = NSMakePoint(edge.x, NSMaxY(video) - viewport.y - 16);
            const NSPoint outside = NSMakePoint(edge.x, innerEdge.y - 1);
            const NSPoint gap = NSMakePoint(edge.x, (NSMaxY(video) + NSMaxY(viewer.window.screen.frame)) / 2);
            const NSPoint away = NSMakePoint(NSMidX(frame), NSMidY(frame));
            const auto now = CACurrentMediaTime();
            auto* view = reinterpret_cast<NSView*>(title->winId());
            [controller updateFullscreenTitleAt:away time:now];
            [controller updateFullscreenTitleAt:outside time:now + 0.01];
            [controller updateFullscreenTitleAt:outside time:now + 0.25];
            if (!check(!title->isVisible(), "the video below the reveal band stays interactive")) return false;
            [controller updateFullscreenTitleAt:edge time:now + 0.26];
            [controller updateFullscreenTitleAt:gap time:now + 0.35];
            if (!check(!title->isVisible(), "brief edge contact leaves the bar hidden")) return false;
            [controller updateFullscreenTitleAt:innerEdge time:now + 0.46];
            if (!check(title->isVisible() && view.window.parentWindow == viewer.window &&
                       NSHeight(view.window.frame) == 44 && NSEqualRects(frame, viewer.window.frame) &&
                       !viewer.window.toolbar.visible, "hover reveals a separate full-width title panel")) return false;
            [controller updateFullscreenTitleAt:innerEdge time:now + 0.5];
            [controller updateFullscreenTitleAt:innerEdge time:now + 0.9];
            if (!check(title->isVisible(), "the letterbox and image edge keep the panel open")) return false;
            [controller updateFullscreenTitleAt:away time:now + 0.95];
            [controller updateFullscreenTitleAt:away time:now + 1.4];
            if (!check(!title->isVisible(), "leaving the top edge hides the overlay")) return false;
            updateAuroraCompanionState(viewer.sdl, R"({"fullScreenTopBarReveal":false,"fullScreenFloatingBall":false})");
            [controller updateFullscreenTitleAt:edge time:now + 1.5];
            [controller updateFullscreenTitleAt:edge time:now + 1.9];
            if (!check(!title->isVisible(), "disabled hover stays hidden")) return false;
            SDL_KeyboardEvent key{};
            key.type = SDL_KEYDOWN;
            key.keysym.scancode = SDL_SCANCODE_Z;
            key.keysym.sym = SDLK_z;
            key.keysym.mod = KMOD_LCTRL | KMOD_LALT | KMOD_LSHIFT;
            if (!check(auroraRouteLocalSessionKey(viewer.sdl, key, true) && title->isVisible(),
                       "the local shortcut works with both hover and orb off")) return false;
            key.type = SDL_KEYUP;
            if (!check(auroraRouteLocalSessionKey(viewer.sdl, key, false), "shortcut release stays local")) return false;
            if (!check(viewer.wait([&] { return title->isExposed() && !title->controlsRect().isEmpty(); }),
                       "the revealed title is ready for interaction")) return false;
            postClick(view, title->controlsRect());
            if (!check(toggleFromControls(), "open controls from the fullscreen title")) return false;
            updateAuroraCompanionState(viewer.sdl, "{}");
        } else {
            bool opened = false;
            for (NSWindow* panel in viewer.window.childWindows) {
                if ([NSStringFromClass(panel.contentView.class) isEqualToString:@"AuroraFloatingControlsButton"]) {
                    [((NSButton*)panel.contentView) performClick:nil];
                    opened = true;
                    break;
                }
            }
            if (!check(opened && toggleFromControls(), "open the fullscreen control center and request exit")) return false;
        }
        if (!check(viewer.wait([&] { return viewer.fullscreenEvents == entry + 2; }),
                   "exiting fullscreen dispatches exactly one playback request") ||
            !check(changeMode(false), "exit fullscreen directly to the windowed title bar")) return false;
        if (!check(viewer.wait([&] {
            const auto frame = viewer.window.frame;
            const auto video = [viewer.video convertRectToBacking:viewer.video.bounds].size;
            auto* green = [viewer.window standardWindowButton:NSWindowZoomButton];
            return std::abs(NSWidth(frame) - NSWidth(windowedFrame)) <= 0.5 &&
                std::abs(NSHeight(frame) - NSHeight(windowedFrame)) <= 0.5 &&
                std::abs(video.width - windowedVideo.width) <= 1 &&
                std::abs(video.height - windowedVideo.height) <= 1 && green.enabled;
        }), "restore the original window and video size and enable the green button")) {
            NSLog(@"Fullscreen restore: frame %@ → %@, video %@ → %@, green=%d",
                  NSStringFromRect(windowedFrame), NSStringFromRect(viewer.window.frame),
                  NSStringFromSize(windowedVideo),
                  NSStringFromSize([viewer.video convertRectToBacking:viewer.video.bounds].size),
                  [viewer.window standardWindowButton:NSWindowZoomButton].enabled);
            return false;
        }
    }
    return check(viewer.window.contentView == viewer.video &&
                 reinterpret_cast<NSView*>(viewer.metal).superview == viewer.video,
                 "preserve the SDL window and its Metal view through fullscreen changes");
}

bool testUnconfirmedSafety()
{
    QTemporaryDir log;
    if (!check(log.isValid(), "create temporary safety fixture state")) return false;
    Viewer viewer;
    const auto requestsPath = log.filePath(QStringLiteral("requests"));
    const auto requests = [&] {
        QFile file(requestsPath);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    qputenv("AURORA_TEST_SAFETY_REQUESTS", QFile::encodeName(requestsPath));
    auto privacy = std::make_shared<AuroraSessionPrivacy>(fixtureTarget());
    if (!check(viewer.install(privacy), "install toolbar for unconfirmed safety controls")) return false;
    QPointer<AuroraMacTitleBarView> title;
    if (!check(viewer.wait([&] {
        for (auto* window : QGuiApplication::allWindows())
            if (auto* view = qobject_cast<AuroraMacTitleBarView*>(window)) title = view;
        return title && title->isVisible() && viewer.window.keyWindow && title->onControls;
    }), "show the toolbar before opening safety controls")) return false;
    title->onControls(false);
    auto* controls = openSettingsPage(viewer, QStringLiteral("safety"));
    if (!controls) return false;
    auto* root = controls->rootObject();
    auto* mute = visibleItemNamed(root, QStringLiteral("sessionSafetyMute"));
    auto* lock = visibleItemNamed(root, QStringLiteral("sessionSafetyLockOnEnd"));
    const auto selected = [&] { return mute->property("setting").toMap().value("value").toBool(); };
    if (!check(mute && lock && viewer.wait([&] {
        return requests().count("status\n") >= 2 && mute->isEnabled() && selected();
    }), "update the same switch after the automatic status read")) return false;
    const auto initialY = mute->y();
    if (!check(clickQuickControl(mute) && viewer.wait([&] {
        return requests().count("mute-off\n") == 1 && mute->isEnabled() && !selected() && lock->isEnabled();
    }), "show the requested value and keep both switches usable during readback")) return false;
    const bool confirmed = viewer.wait([&] {
        const auto log = requests();
        return log.count("mute-off\n") == 2 && log.endsWith("status\n") &&
               mute->isEnabled() && !selected();
    });
    if (!confirmed)
        std::fprintf(stderr, "Safety commands:\n%s", requests().constData());
    if (!check(confirmed, "read back the unchanged value, retry the write, and confirm it")) return false;

    const auto confirmedRequests = requests();
    QElapsedTimer observation;
    observation.start();
    viewer.wait([&] { return observation.hasExpired(850); });
    return check(confirmedRequests.endsWith("status\n") && requests() == confirmedRequests &&
        mute == visibleItemNamed(root, QStringLiteral("sessionSafetyMute")) && mute->y() == initialY,
        "stop after confirmation without replacing the switch or moving it");
}

bool testRememberedDeviceSettings()
{
    QTemporaryDir log;
    if (!check(log.isValid(), "create the device preference fixture")) return false;
    const auto requestsPath = log.filePath(QStringLiteral("requests"));
    Viewer viewer;
    qputenv("AURORA_FIXTURE_DEVICE_SETTINGS", QFile::encodeName(requestsPath));
    auto privacy = std::make_shared<AuroraSessionPrivacy>(fixtureTarget());
    if (!check(viewer.install(privacy), "start a new session with saved device preferences")) return false;
    QByteArray recorded;
    QVariantMap display;
    QVariantMap safety;
    const bool passed = viewer.wait([&] {
        QFile requests(requestsPath);
        if (!requests.open(QIODevice::ReadOnly)) return false;
        recorded = requests.readAll();
        for (auto* window : QGuiApplication::allWindows()) {
            if (auto* title = qobject_cast<AuroraMacTitleBarView*>(window)) {
                safety = title->rootObject()->property("sessionSafetySnapshot").toMap();
                display = title->rootObject()->property("displaySnapshot").toMap();
                const auto outputs = display.value("displays").toList();
                return recorded.count("lock-on\n") == 1 && recorded.count("gain-51\n") == 1 &&
                       safety.value("lockOnEnd").toBool() && restoredPrivacyRequests == 1 &&
                       postSwitchDisplayReads >= 2 && display.value("activeDisplayId").toString() == "20" &&
                       outputs.size() == 1 && outputs.front().toMap().value("name").toString() == "Aurora Virtual Display";
            }
        }
        return false;
    });
    if (!passed) {
        std::fprintf(stderr, "Recorded commands:\n%sPrivacy changes: %u, display reads after switch: %u, active: %s, lock: %d\n",
            recorded.constData(), restoredPrivacyRequests.load(), postSwitchDisplayReads.load(),
            display.value("activeDisplayId").toString().toUtf8().constData(), safety.value("lockOnEnd").toBool());
    }
    const auto firstStatus = recorded.indexOf("status\n");
    const auto readyStatus = recorded.indexOf("status\n", firstStatus + 7);
    return check(passed && firstStatus >= 0 && readyStatus > firstStatus &&
        recorded.indexOf("lock-on\n") > readyStatus && recorded.indexOf("gain-51\n") > readyStatus,
        "wait for ready safety before restoring settings, then follow the virtual display after display-off");
}

bool testMainWindowTitleBar()
{
    QQmlApplicationEngine engine;
    engine.load(auroraMacSessionQml(QStringLiteral("../shell/AuroraMainWindow.qml")));
    auto* window = engine.rootObjects().isEmpty() ? nullptr : qobject_cast<QWindow*>(engine.rootObjects().first());
    if (!check(window && installMacTitleBar(*window), "load the main window and its native title bar")) return false;
    window->resize(800, 500);
    window->show();
    auto* workspace = window->findChild<QQuickItem*>(QStringLiteral("workspace"));
    const auto nativeWindow = [&] {
        return reinterpret_cast<NSView*>(window->winId()).window;
    };
    const auto wait = [](auto condition) {
        QElapsedTimer timer;
        timer.start();
        while (!condition() && !timer.hasExpired(5000)) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, true);
        }
        return condition();
    };
    const auto buttonsAreCentered = [&] {
        auto* native = nativeWindow();
        for (const auto type : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton}) {
            auto* button = [native standardWindowButton:type];
            if (!button) return false;
            const auto bounds = [button convertRect:button.bounds toView:nil];
            const auto centerFromTop = NSHeight(native.frame) - NSMidY(bounds);
            if (std::abs(centerFromTop - 26) > 0.5) return false;
        }
        return true;
    };
    QCoreApplication::processEvents();
    if (!check(workspace && workspace->y() == 52 && buttonsAreCentered(),
        "preserve the design height and align native controls after showing the main window")) return false;
    window->resize(900, 560);
    QCoreApplication::processEvents();
    if (!check(buttonsAreCentered(), "keep the main window controls centered after resizing")) return false;

    [NSApp activateIgnoringOtherApps:YES];
    [nativeWindow() makeKeyAndOrderFront:nil];
    bool entered = false;
    auto* enteredFlag = &entered;
    auto* notifications = NSNotificationCenter.defaultCenter;
    const id observer = [notifications addObserverForName:NSWindowDidEnterFullScreenNotification
        object:nil queue:nil usingBlock:^(NSNotification*) { *enteredFlag = true; }];
    [nativeWindow() toggleFullScreen:nil];
    const bool fullScreen = wait([&] {
        auto* native = nativeWindow();
        return entered && (native.styleMask & NSWindowStyleMaskFullScreen) && !native.toolbar.visible &&
            workspace->y() == 52;
    });
    [notifications removeObserver:observer];
    if (!fullScreen) {
        auto* native = nativeWindow();
        NSLog(@"Entering full screen: entered=%d nativeFullscreen=%d toolbarVisible=%d workspaceY=%g",
            entered, !!(native.styleMask & NSWindowStyleMaskFullScreen), native.toolbar.visible, workspace->y());
    }
    if (nativeWindow().styleMask & NSWindowStyleMaskFullScreen)
        [nativeWindow() toggleFullScreen:nil];
    const bool windowed = wait([&] {
        auto* native = nativeWindow();
        return !(native.styleMask & NSWindowStyleMaskFullScreen) && native.toolbar.visible &&
            workspace->y() == 52 && buttonsAreCentered();
    });
    if (!fullScreen || !windowed) {
        auto* native = nativeWindow();
        NSLog(@"Main window state: entered=%d nativeFullscreen=%d toolbarVisible=%d workspaceY=%g centered=%d",
            entered, !!(native.styleMask & NSWindowStyleMaskFullScreen), native.toolbar.visible,
            workspace->y(), buttonsAreCentered());
    }
    return check(fullScreen, "keep the Aurora title bar and hide the native toolbar in full screen") &&
        check(windowed, "restore the title bar height and traffic lights after exiting full screen");
}

bool testConnectionTitleDrag()
{
    auto* stage = [[AuroraConnectWindow alloc] initWithDeviceName:@"Fixture"];
    if (!check(stage != nil, "create the SDL window for the connection stage")) return false;
    [stage showTitle:@"Connecting" detail:@"" progress:YES failure:NO offerQuit:NO];
    [NSApp activateIgnoringOtherApps:YES];
    QCoreApplication::processEvents();

    auto* window = stage.window;
    auto* sdl = stage->playbackWindow;
    const auto windowId = SDL_GetWindowID(sdl);
    AuroraConnectionView* connection = nullptr;
    for (auto* candidate : QGuiApplication::allWindows())
        if (auto* quick = qobject_cast<AuroraConnectionView*>(candidate)) connection = quick;
    auto* view = connection ? reinterpret_cast<NSView*>(connection->winId()) : nil;
    if (!check(view.window == window && view != window.contentView && windowId,
               "the Qt connection page is attached to the SDL window")) {
        [stage finish];
        [stage release];
        return false;
    }

    // Observe the AppKit handoff on this window. Posted test events do not
    // hold down the physical mouse button for a WindowServer drag.
    int dragCount = 0;
    auto* drags = &dragCount;
    const auto drag = @selector(performWindowDragWithEvent:);
    const auto method = class_getInstanceMethod(object_getClass(window), drag);
    const auto original = method_getImplementation(method);
    auto implementation = imp_implementationWithBlock(^(NSWindow* target, NSEvent* event) {
        if (target != window)
            reinterpret_cast<void(*)(NSWindow*, SEL, NSEvent*)>(original)(target, drag, event);
        else if (event.type == NSEventTypeLeftMouseDown && event.window == target)
            ++*drags;
    });
    method_setImplementation(method, implementation);
    int dismissed = 0;
    const bool passed = [&] {
        const auto buttonsMatchDeviceName = [&] {
            auto* device = visibleItemNamed(connection->rootObject(), QStringLiteral("streamDeviceName"));
            if (!device) return false;
            const qreal deviceCenter = device->mapToScene(QPointF(0, device->property("inkCenter").toReal())).y();
            const auto stageBounds = [view convertRect:view.bounds toView:nil];
            for (const auto type : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton}) {
                auto* button = [window standardWindowButton:type];
                if (!button) return false;
                const auto bounds = [button convertRect:button.bounds toView:nil];
                if (std::abs(NSMaxY(stageBounds) - NSMidY(bounds) - deviceCenter) > 1.0) return false;
            }
            return true;
        };
        if (!check(buttonsMatchDeviceName(), "the connecting traffic lights align with the device name")) return false;
        const auto initialConnectionFrame = window.frame;
        auto resized = initialConnectionFrame;
        resized.size.width -= 40;
        [window setFrame:resized display:YES];
        QCoreApplication::processEvents();
        if (!check(buttonsMatchDeviceName(), "keep the connecting traffic lights aligned after resizing")) return false;
        // The rest of the fixture verifies the automatic initial video aspect
        // fit, which is intentionally skipped if the user has resized the window.
        [window setFrame:initialConnectionFrame display:YES];
        QCoreApplication::processEvents();
        const auto click = [&](const QRectF& bounds) {
            postClick(view, bounds);
            QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
        };
        stage->dismiss = [&] { ++dismissed; };
        const QRectF titleSpace(400, 22, 2, 2);
        click(titleSpace);
        if (!check(dragCount == 1, "blank connecting title bar passes the Cocoa mouse-down to system drag"))
            return false;

        click(QRectF(400, 90, 2, 2));
        auto* cancel = visibleItemNamed(connection->rootObject(), QStringLiteral("endSession"));
        if (!check(cancel != nullptr, "connecting still offers Cancel")) return false;
        click(cancel->mapRectToScene(cancel->boundingRect()));
        if (!check(dragCount == 1 && dismissed == 1, "body and Cancel do not start a drag")) return false;

        [stage showTitle:@"Connection failed" detail:@"test" progress:NO failure:YES offerQuit:NO];
        QCoreApplication::processEvents();
        click(titleSpace);
        if (!check(dragCount == 2, "failure stage retains the draggable title bar")) return false;

        [stage showTitle:@"Connecting again" detail:@"" progress:YES failure:NO offerQuit:NO];
        if (!check(view.window == window && SDL_GetWindowID(sdl) == windowId && buttonsMatchDeviceName(),
                   "retry uses the existing window")) return false;

        auto metal = SDL_Metal_CreateView(sdl);
        if (!check(metal != nullptr, "the renderer can attach while the connection stage is visible")) return false;
        auto* videoView = reinterpret_cast<NSView*>(metal);
        const bool attachedBefore = videoView.window == window && view.window == window &&
            view.superview == window.contentView.superview && [view.superview.subviews indexOfObject:view] >
            [view.superview.subviews indexOfObject:window.contentView];
        auto* device = [MTLCreateSystemDefaultDevice() autorelease];
        bool frameReady = true;
        if (device) {
            auto* layer = reinterpret_cast<CAMetalLayer*>(SDL_Metal_GetLayer(metal));
            layer.device = device;
            auto* drawable = [layer nextDrawable];
            auto* queue = [[device newCommandQueue] autorelease];
            auto* command = [queue commandBuffer];
            auto* pass = [MTLRenderPassDescriptor renderPassDescriptor];
            pass.colorAttachments[0].texture = drawable.texture;
            pass.colorAttachments[0].loadAction = MTLLoadActionClear;
            pass.colorAttachments[0].storeAction = MTLStoreActionStore;
            if (drawable) {
                [[command renderCommandEncoderWithDescriptor:pass] endEncoding];
                [command presentDrawable:drawable];
                [command commit];
                [command waitUntilCompleted];
            }
            frameReady = drawable && command.status == MTLCommandBufferStatusCompleted;
        }
        [window setFrameOrigin:NSMakePoint(NSMinX(window.frame) + 32, NSMinY(window.frame) + 12)];
        const auto frame = window.frame;
        [stage showPlayback];
        const bool installed = installAuroraSessionToolbar(sdl, QStringLiteral("Fixture"), false, {}, 800, 450, true);
        QCoreApplication::processEvents();
        const auto size = [window.contentView convertRectToBacking:window.contentView.bounds].size;
        const bool reused = attachedBefore && frameReady && installed && stage.window == window && window.visible &&
            (window.styleMask & NSWindowStyleMaskResizable) && (SDL_GetWindowFlags(sdl) & SDL_WINDOW_RESIZABLE) &&
            SDL_GetWindowID(sdl) == windowId && videoView.window == window && !view.superview &&
            std::abs(size.height - size.width * 450 / 800) <= window.backingScaleFactor &&
            NSContainsRect(window.screen.visibleFrame, window.frame);
        if (!reused) {
            NSLog(@"Playback geometry: backing=%@ SDL flags=0x%x native style=0x%lx controller=%@",
                 NSStringFromSize(size), SDL_GetWindowFlags(sdl), (unsigned long)window.styleMask, window.windowController);
            NSLog(@"Playback handoff: attached=%d rendered=%d toolbar=%d sameWindow=%d sameId=%d videoAttached=%d stageDetached=%d before=%@ after=%@",
                attachedBefore, frameReady, installed, stage.window == window, SDL_GetWindowID(sdl) == windowId,
                videoView.window == window, !view.superview, NSStringFromRect(frame), NSStringFromRect(window.frame));
        }
        // Later toolbar refreshes must respect a freely resized window.
        [window setContentSize:NSMakeSize(800, 390)];
        const auto resizedFrame = window.frame;
        installAuroraSessionToolbar(sdl, QStringLiteral("Fixture"), false, {}, 800, 450);
        QCoreApplication::processEvents();
        const bool freeResize = NSEqualRects(window.frame, resizedFrame);
        SDL_Metal_DestroyView(metal);
        return check(reused, "playback keeps a resizable window and aligns the initial video height") &&
            check(freeResize, "later toolbar updates preserve a freely resized window");
    }();
    method_setImplementation(method, original);
    imp_removeBlock(implementation);
    [stage finish];
    [stage release];
    return passed;
}

} // namespace

int main(int argc, char** argv)
{
    const bool revealOnly = argc == 2 && QByteArray(argv[1]) == "--fullscreen-reveal";
    const bool fullscreenOnly = revealOnly || (argc == 2 && QByteArray(argv[1]) == "--fullscreen");
    const bool unconfirmedSafetyOnly = argc == 2 && QByteArray(argv[1]) == "--unconfirmed-safety";
    const bool rememberedSettingsOnly = argc == 2 && QByteArray(argv[1]) == "--remembered-settings";
    const bool mainTitleBarOnly = argc == 2 && QByteArray(argv[1]) == "--main-titlebar";
    const bool connectionDragOnly = argc == 2 && QByteArray(argv[1]) == "--connection-drag";
    qputenv("AURORA_QT_SESSION", "1");
    qputenv("AURORA_QT_SESSION_TOOLBAR", "1");
    qputenv("AURORA_STREAM_ROUTE_SWITCH", "1");
    qputenv("AURORA_STREAM_PREFERENCES", rememberedSettingsOnly
        ? R"({"lock-on-end":"on","capture-audio-gain":"51","privacy-mode":"display-off"})"
        : R"({"audio-on-host":"off"})");
    QGuiApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QQuickStyle::setStyle(QStringLiteral("Fusion"));
    if (!check(QGuiApplication::platformName() == QStringLiteral("cocoa"), "Cocoa is required")) return 1;
    SDL_SetMainReady();
    if (!check(SDL_Init(SDL_INIT_VIDEO) == 0, SDL_GetError())) return 1;
    QTimer::singleShot(0, &app, [&] {
        const bool passed = fullscreenOnly ? testFullscreenTransitions(revealOnly) :
            unconfirmedSafetyOnly ? testUnconfirmedSafety() :
            rememberedSettingsOnly ? testRememberedDeviceSettings() :
            connectionDragOnly ? testConnectionTitleDrag() :
            mainTitleBarOnly ? testMainWindowTitleBar() : testQtToolbar() && testNativeToolbarWithQtControls() && testPlaybackTeardownHidesWindow();
        if (passed) {
            std::puts(fullscreenOnly ? "PASS native fullscreen round trips reuse the SDL and Metal views"
                                     : "PASS windowed Qt titlebar, Cocoa delivery, local focus, and shared controls from the native toolbar");
        }
        app.exit(passed ? 0 : 1);
    });
    const int result = app.exec();
    SDL_Quit();
    return result;
}
