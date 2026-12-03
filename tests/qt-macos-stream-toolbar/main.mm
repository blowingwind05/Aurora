// SPDX-License-Identifier: GPL-3.0-only
#define SDL_MAIN_HANDLED
#include "streaming/aurora-session-toolbar.h"
#include "streaming/aurora-session-privacy.h"
#include "qt-session/AuroraMacTitleBarView.h"
#include "qt-session/AuroraMacControlsView.h"
#include "qt-session/AuroraMacPrivacyAppearanceView.h"

#import <AppKit/AppKit.h>
#include <SDL_metal.h>
#include <SDL_syswm.h>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQuickStyle>
#include <QPointer>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>

bool installMacTitleBar(QWindow &window);

namespace {
std::atomic<unsigned> privacyStatusReads{0};
std::atomic<unsigned> privacyEnableRequests{0};
std::atomic<unsigned> restoredPrivacyRequests{0};
std::atomic<unsigned> postSwitchDisplayReads{0};
constexpr char fixtureSafetySession[] = "0123456789abcdef0123456789abcdef";

bool isToolbarFixture(const AuroraPrivacyTarget& target)
{
    return target.program == QCoreApplication::applicationFilePath();
}
}

AuroraPrivacyState runAuroraPrivacyCommand(const AuroraPrivacyTarget& target, AuroraPrivacyOperation action,
                                           const std::atomic<bool>&)
{
    if (isToolbarFixture(target) && target.environment.contains("AURORA_FIXTURE_DEVICE_SETTINGS")) {
        if (action == AuroraPrivacyOperation::Status) return AuroraPrivacyState::Off;
        if (action == AuroraPrivacyOperation::DisplayOff) {
            ++restoredPrivacyRequests;
            return AuroraPrivacyState::DisplayOff;
        }
    }
    if (isToolbarFixture(target) && action == AuroraPrivacyOperation::Status) {
        ++privacyStatusReads;
        return AuroraPrivacyState::Error;
    }
    if (isToolbarFixture(target) && action == AuroraPrivacyOperation::Enable) {
        ++privacyEnableRequests;
        return AuroraPrivacyState::On;
    }
    std::abort();
}

AuroraPrivacyAppearanceReply runAuroraPrivacyAppearance(const AuroraPrivacyTarget& target,
    AuroraPrivacyAppearanceAction action, const QString& file, const std::atomic<bool>& sessionLive,
    const std::atomic<bool>& editorLive)
{
    if (isToolbarFixture(target) && action == AuroraPrivacyAppearanceAction::Read &&
        file.isEmpty() && sessionLive && editorLive)
        return {AuroraPrivacyAppearanceState::Default, {}};
    std::abort();
}

QByteArray runAuroraDisplayCommand(const AuroraPrivacyTarget& target, const QString& operation, const QString& id,
                                   const std::atomic<bool>& live)
{
    if (isToolbarFixture(target) && operation == QStringLiteral("list") && id.isEmpty() && live) {
        if (target.environment.contains("AURORA_FIXTURE_DEVICE_SETTINGS")) {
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

QByteArray runAuroraBitrateCommand(const AuroraPrivacyTarget&, const AuroraBitrate::Request&,
                                  const std::atomic<bool>&)
{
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

struct Viewer {
    SDL_Window* sdl = nullptr;
    SDL_MetalView metal = nullptr;
    NSWindow* window = nil;
    NSView* video = nil;
    NSSize videoSize = {};
    NSRect metalFrame = {};
    int releaseEvents = 0;
    int localKeys = 0;
    int forwardedKeys = 0;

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
                if (event.type == SDL_USEREVENT && event.user.code == static_cast<Sint32>(AuroraToolbarAction::SyncFullscreenChrome))
                    syncAuroraSessionFullscreenChrome(sdl);
                if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) {
                    if (auroraRouteLocalSessionKey(sdl, event.key, false))
                        ++localKeys;
                    else
                        ++forwardedKeys;
                }
            }
        }
        return done();
    }
};

NSButton* appearanceButton(NSView* root)
{
    if ([root isKindOfClass:NSButton.class] && [root.identifier isEqualToString:@"auroraPrivacyAppearance"])
        return (NSButton*)root;
    for (NSView* child in root.subviews) {
        if (auto* button = appearanceButton(child)) return button;
    }
    return nil;
}

QQuickItem* visibleItemNamed(QQuickItem* root, const QString& name)
{
    if (!root || !root->isVisible()) return nullptr;
    if (root->objectName() == name && root->width() > 0 && root->height() > 0) return root;
    for (auto* child : root->childItems()) {
        if (auto* found = visibleItemNamed(child, name)) return found;
    }
    return nullptr;
}

NSSegmentedControl* privacyMode(NSView* root)
{
    if ([root isKindOfClass:NSSegmentedControl.class] && [root.identifier isEqualToString:@"auroraPrivacyMode"])
        return (NSSegmentedControl*)root;
    for (NSView* child in root.subviews) {
        if (auto* control = privacyMode(child)) return control;
    }
    return nil;
}

NSView* viewWithIdentifier(NSView* root, NSString* identifier)
{
    if ([root.identifier isEqualToString:identifier]) return root;
    for (NSView* child in root.subviews) {
        if (auto* view = viewWithIdentifier(child, identifier)) return view;
    }
    return nil;
}

bool emitsPlaybackReconfiguration(NSControl* control, const QByteArray& expected)
{
    if (!control || !control.enabled) return false;
    auto* capture = std::tmpfile();
    if (!capture) return false;
    std::fflush(stdout);
    const int saved = dup(STDOUT_FILENO);
    if (saved < 0 || dup2(fileno(capture), STDOUT_FILENO) < 0) {
        if (saved >= 0) close(saved);
        std::fclose(capture);
        return false;
    }
    [NSApp sendAction:control.action to:control.target from:control];
    std::fflush(stdout);
    const bool restored = dup2(saved, STDOUT_FILENO) >= 0;
    close(saved);
    std::rewind(capture);
    char recorded[256];
    const auto size = std::fread(recorded, 1, sizeof(recorded), capture);
    std::fclose(capture);
    return restored && QByteArray(recorded, static_cast<int>(size)).contains(expected);
}

bool testAudioPage(Viewer& viewer, const std::shared_ptr<AuroraSessionPrivacy>& privacy)
{
    NSPanel* panel = nil;
    NSView* host = nil;
    QPointer<AuroraMacControlsView> home;
    QQuickItem* audio = nullptr;
    if (!check(viewer.wait([&] {
        for (auto* window : QGuiApplication::allWindows()) {
            auto* controls = qobject_cast<AuroraMacControlsView*>(window);
            if (!controls || !controls->isVisible()) continue;
            home = controls;
            host = reinterpret_cast<NSView*>(controls->winId());
            panel = (NSPanel*)host.window;
            audio = visibleItemNamed(controls->rootObject(), QStringLiteral("controlPage:audio"));
            return panel && audio;
        }
        return false;
    }), "locate the audio menu entry")) return false;
    postClick(host, audio->mapRectToScene(QRectF(0, 0, audio->width(), audio->height())));
    if (!check(viewer.wait([&] { return viewWithIdentifier(panel.contentView, @"stereo") != nil; }) &&
               !viewWithIdentifier(panel.contentView, @"audio-on-host"),
               "offer remote mute only on the Safety page when live mute is available")) return false;
    if (!check(viewer.wait([&] {
        auto* slider = (NSSlider*)viewWithIdentifier(panel.contentView, @"capture-audio-gain");
        return slider && slider.enabled && slider.continuous && slider.intValue == 65;
    }), "show the confirmed live capture gain")) return false;
    auto* slider = (NSSlider*)viewWithIdentifier(panel.contentView, @"capture-audio-gain");
    for (const auto value : {37, 51}) {
        slider.intValue = value;
        [NSApp sendAction:slider.action to:slider.target from:slider];
    }
    if (!check(viewer.wait([&] {
        auto* confirmation = (NSTextField*)viewWithIdentifier(panel.contentView, @"capture-audio-gain-confirmed");
        return [confirmation.stringValue isEqualToString:@"已确认 51%"];
    }), "apply the final gain while the audio page remains open")) return false;
    const auto previous = privacy->state;
    privacy->state = AuroraPrivacyState::Off;
    auto* surround = (NSControl*)viewWithIdentifier(panel.contentView, @"5.1-surround");
    const bool requested = emitsPlaybackReconfiguration(surround, "aurora-stream-reconfigure/1\taudio-config\t5.1-surround\n");
    privacy->state = previous;
    if (!check(requested, "request audio format reconfiguration from the active toolbar")) return false;
    postKey(panel, 53, @"\033");
    return check(viewer.wait([&] { return home && home->isVisible(); }), "return home from the audio page");
}

NSPanel* openSafetyPage(Viewer& viewer)
{
    NSView* homeView = nil;
    NSPanel* panel = nil;
    QPointer<QQuickItem> safety;
    if (!check(viewer.wait([&] {
        for (auto* window : QGuiApplication::allWindows()) {
            auto* controls = qobject_cast<AuroraMacControlsView*>(window);
            if (!controls || !controls->isVisible()) continue;
            auto* view = reinterpret_cast<NSView*>(controls->winId());
            safety = visibleItemNamed(controls->rootObject(), QStringLiteral("controlPage:safety"));
            if (view.window && safety) {
                homeView = view;
                panel = (NSPanel*)view.window;
                return true;
            }
        }
        return false;
    }), "locate the safety control in the attached Qt panel")) return nil;
    postClick(homeView, safety->mapRectToScene(QRectF(0, 0, safety->width(), safety->height())));
    if (!check(viewer.wait([&] { return appearanceButton(panel.contentView).enabled; }), "open the AppKit safety page"))
        return nil;
    return panel;
}

bool testAppearanceEditor(Viewer& viewer, const std::shared_ptr<AuroraSessionPrivacy>& privacy)
{
    auto* panel = openSafetyPage(viewer);
    if (!panel) return false;
    auto* modes = privacyMode(panel.contentView);
    if (!check(modes && modes.enabled && modes.selectedSegment < 0, "offer privacy settings after the initial read failed"))
        return false;
    for (NSInteger index = 0; index < modes.segmentCount; ++index) {
        if ([[modes labelForSegment:index] isEqualToString:@"隐私屏保"]) {
            modes.selectedSegment = index;
            [modes sendAction:modes.action to:modes.target];
            break;
        }
    }
    if (!check(viewer.wait([&] { return privacy->state == AuroraPrivacyState::On && !privacy->busy; }) &&
               privacyStatusReads.load() == 1 && privacyEnableRequests.load() == 1,
               "confirm the requested privacy mode without another state read")) return false;

    auto* button = appearanceButton(panel.contentView);
    postClick(button, QRectF(0, 0, NSWidth(button.bounds), NSHeight(button.bounds)));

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
    return check(viewer.wait([&] { return !auroraPrivacyEditorOwnsInput() &&
                       appearanceButton(panel.contentView).enabled; }), "close editor and restore the safety page");
}

bool testQtToolbar()
{
    Viewer viewer;
    const QTemporaryDir safetyFixture;
    if (!check(safetyFixture.isValid(), "create the safety status fixture")) return false;
    const auto statusReads = safetyFixture.filePath(QStringLiteral("status-reads"));
    AuroraPrivacyTarget target{QCoreApplication::applicationFilePath(), QCoreApplication::applicationDirPath(),
                               QStringLiteral("fixture-host"), QStringLiteral("fixture-uuid"),
                               QProcessEnvironment::systemEnvironment()};
    target.environment.insert(QStringLiteral("AURORA_STREAM_SAFETY_SESSION"), QString::fromLatin1(fixtureSafetySession));
    target.environment.insert(QStringLiteral("AURORA_FIXTURE_SAFETY_READS"), statusReads);
    auto privacy = std::make_shared<AuroraSessionPrivacy>(target);
    if (!check(viewer.install(privacy), "create SDL/Metal window and install toolbar")) return false;
    if (!check(viewer.wait([&] { return privacy->state == AuroraPrivacyState::Error && !privacy->busy; }) &&
               privacyStatusReads.load() == 1, "read privacy once while starting playback")) return false;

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
    const int alreadyLocal = viewer.localKeys;
    const int forwarded = viewer.forwardedKeys;
    postKey(viewer.window, 97, [NSString stringWithFormat:@"%C", (unichar)NSF6FunctionKey]);
    if (!check(viewer.wait([&] {
        return bar && viewer.localKeys >= alreadyLocal + 2 &&
            bar->activeFocusItem() && bar->activeFocusItem()->objectName() == QStringLiteral("controlCenter");
    }) && viewer.forwardedKeys == forwarded, "F6 reaches the Qt titlebar and stays local")) return false;
    postKey(viewer.window, 49, @" ");
    if (!check(viewer.wait([&] {
        return bar && bar->rootObject()->property("panelKind").toString() == QStringLiteral("controls");
    }) && viewer.forwardedKeys == forwarded, "Space opens controls without forwarding a video key")) return false;

    if (!testAppearanceEditor(viewer, privacy)) return false;
    if (!check(viewer.wait([&] {
        const auto state = bar->rootObject()->property("sessionSafetySnapshot").toMap();
        return state.value("confirmed").toBool() && state.value("muteAvailable").toBool();
    }) && QFileInfo(statusReads).size() == 2, "recover the host safety state after the initial read failed")) return false;
    if (!check(privacyStatusReads.load() == 1, "reuse privacy state when opening Safety")) return false;
    postKey(NSApp.keyWindow, 53, @"\033");
    if (!check(viewer.wait([&] {
        for (auto* window : QGuiApplication::allWindows()) {
            if (auto* view = qobject_cast<AuroraMacControlsView*>(window)) return view->isVisible();
        }
        return false;
    }), "return to the control center home")) return false;
    if (!testAudioPage(viewer, privacy)) return false;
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
        return !bar && [viewer.window.toolbar.items.firstObject.itemIdentifier isEqualToString:@"AuroraSessionContext"];
    }), "loss of the Cocoa host selects the native fallback");
}

bool testNativeFallback()
{
    qputenv("AURORA_QT_SESSION_TOOLBAR", "0");
    Viewer viewer;
    if (!check(viewer.install(), "install fallback toolbar")) return false;
    return check([viewer.window.toolbar.items.firstObject.itemIdentifier isEqualToString:@"AuroraSessionContext"] &&
                 viewer.video == viewer.window.contentView, "native toolbar opt-out preserves SDL content");
}

bool testFullscreenTransitions()
{
    Viewer viewer;
    if (!check(viewer.install(), "install the toolbar for native fullscreen")) return false;
    const auto windowedAspect = viewer.window.contentAspectRatio;
    if (!check(windowedAspect.width > 0 && windowedAspect.height > 0, "start with a constrained windowed aspect"))
        return false;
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
        return accepted && viewer.wait([&] {
            const auto aspect = fullscreen ? NSZeroSize : windowedAspect;
            return !auroraSessionToolbarTransitioning(viewer.sdl) &&
                bool(viewer.window.styleMask & NSWindowStyleMaskFullScreen) == fullscreen &&
                bool(viewer.window.toolbar.visible) != fullscreen &&
                NSEqualSizes(viewer.window.contentAspectRatio, aspect);
        });
    };
    for (int trial = 0; trial < 3; ++trial) {
        if (!check(changeMode(true), "enter native fullscreen") ||
            !check(changeMode(false), "exit native fullscreen and restore the toolbar")) return false;
    }
    return check(viewer.window.contentView == viewer.video &&
                 reinterpret_cast<NSView*>(viewer.metal).superview == viewer.video,
                 "preserve the SDL window and its Metal view through fullscreen changes");
}

bool testUnconfirmedSafety()
{
    Viewer viewer;
    QTemporaryDir log;
    if (!check(log.isValid(), "create temporary safety fixture state")) return false;
    const auto requestsPath = log.filePath(QStringLiteral("requests"));
    const auto requests = [&] {
        QFile file(requestsPath);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    AuroraPrivacyTarget target{QCoreApplication::applicationFilePath(), QCoreApplication::applicationDirPath(),
                               QStringLiteral("fixture-host"), QStringLiteral("fixture-uuid"),
                               QProcessEnvironment::systemEnvironment()};
    target.environment.insert(QStringLiteral("AURORA_STREAM_SAFETY_SESSION"), QString::fromLatin1(fixtureSafetySession));
    target.environment.insert(QStringLiteral("AURORA_TEST_SAFETY_REQUESTS"), requestsPath);
    auto privacy = std::make_shared<AuroraSessionPrivacy>(target);
    if (!check(viewer.install(privacy), "install toolbar for unconfirmed safety controls")) return false;
    QPointer<AuroraMacTitleBarView> title;
    if (!check(viewer.wait([&] {
        for (auto* window : QGuiApplication::allWindows())
            if (auto* view = qobject_cast<AuroraMacTitleBarView*>(window)) title = view;
        return title && title->isVisible() && viewer.window.keyWindow && !privacy->busy && title->onControls;
    }), "show the toolbar before opening safety controls")) return false;
    title->onControls(false);
    QPointer<AuroraMacControlsView> controls;
    NSPanel* panel = nil;
    if (!check(viewer.wait([&] {
        for (auto* window : QGuiApplication::allWindows()) {
            auto* view = qobject_cast<AuroraMacControlsView*>(window);
            if (!view || !view->isVisible() || !view->onOpenPage) continue;
            controls = view;
            auto* host = reinterpret_cast<NSView*>(view->winId());
            panel = (NSPanel*)host.window;
            return panel != nil;
        }
        return false;
    }), "show the native control panel")) return false;
    controls->onOpenPage(4);

    NSPopUpButton* dropdown = nil;
    NSButton* retry = nil;
    if (!check(viewer.wait([&] {
        dropdown = (NSPopUpButton*)viewWithIdentifier(panel.contentView, @"mute:unconfirmed");
        retry = (NSButton*)viewWithIdentifier(panel.contentView, @"auroraRetrySafetyStatus");
        return dropdown && !dropdown.hidden && dropdown.enabled && retry && retry.enabled;
    }), "show a compact menu and a retry button for an unread state")) return false;
    if (!check(dropdown.numberOfItems == 3 && [[dropdown itemTitleAtIndex:0] isEqualToString:@"未确认"],
        "reserve the initial label for an unknown state")) return false;
    [retry performClick:nil];
    if (!check(!retry.enabled && viewer.wait([&] { return retry.enabled; }),
        "retry only a status read while remaining unconfirmed")) return false;
    const auto beforeAutomatic = requests().count("status\n");
    if (!check(viewer.wait([&] { return requests().count("status\n") > beforeAutomatic && retry.enabled; }),
        "continue reading status without interaction")) return false;

    const auto beforeChange = requests().count("status\n");
    [retry performClick:nil];
    if (!check(viewer.wait([&] {
        return requests().count("status\n") > beforeChange && !retry.enabled && dropdown.enabled;
    }), "keep the setting actionable during a background read")) return false;
    const CGFloat unconfirmedHeight = NSHeight(panel.contentView.bounds);
    auto* off = [dropdown itemAtIndex:2];
    [NSApp sendAction:off.action to:off.target from:off];
    const auto showsConfirmation = [&] {
        auto* control = (NSSwitch*)viewWithIdentifier(panel.contentView, @"mute");
        return control && !control.hidden && control.enabled && control.state == NSControlStateValueOff &&
            dropdown.hidden && retry.hidden;
    };
    if (!check(viewer.wait(showsConfirmation), "show the regular switch once a scheduled read confirms the request")) return false;
    if (!check(std::abs(unconfirmedHeight - NSHeight(panel.contentView.bounds) - 25) < 0.5,
        "remove the empty status row after confirmation")) return false;
    const auto confirmedRequests = requests();
    QElapsedTimer observation;
    observation.start();
    viewer.wait([&] { return observation.hasExpired(850); });
    return check(confirmedRequests.count("mute-off\n") == 1 && confirmedRequests.endsWith("status\n") &&
        requests() == confirmedRequests && showsConfirmation(),
        "ignore the previous read and stop polling after the setting change is confirmed once");
}

bool testRememberedDeviceSettings()
{
    QTemporaryDir log;
    if (!check(log.isValid(), "create the device preference fixture")) return false;
    const auto requestsPath = log.filePath(QStringLiteral("requests"));
    Viewer viewer;
    AuroraPrivacyTarget target{QCoreApplication::applicationFilePath(), QCoreApplication::applicationDirPath(),
                               QStringLiteral("fixture-host"), QStringLiteral("fixture-uuid"),
                               QProcessEnvironment::systemEnvironment()};
    target.environment.insert(QStringLiteral("AURORA_STREAM_SAFETY_SESSION"), QString::fromLatin1(fixtureSafetySession));
    target.environment.insert(QStringLiteral("AURORA_FIXTURE_DEVICE_SETTINGS"), requestsPath);
    auto privacy = std::make_shared<AuroraSessionPrivacy>(target);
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
    return check(passed, "restore safety and gain, then follow the virtual display after display-off");
}

bool testMainWindowTitleBar()
{
    QWindow window;
    window.resize(800, 500);
    window.setProperty("macTitleBarHeight", 52);
    if (!check(installMacTitleBar(window), "install the native main window controls")) return false;
    window.show();
    const auto buttonsAreCentered = [&] {
        auto* content = reinterpret_cast<NSView*>(window.winId());
        auto* native = content.window;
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
    if (!check(window.property("macTitleBarHeight").toInt() == 52 && buttonsAreCentered(),
        "preserve the design height and align native controls after showing the main window")) return false;
    window.resize(900, 560);
    QCoreApplication::processEvents();
    return check(buttonsAreCentered(), "keep the main window controls centered after resizing");
}

} // namespace

int main(int argc, char** argv)
{
    if (argc == 7 && QByteArray(argv[1]) == "--aurora-runtime" && QByteArray(argv[2]) == "session-safety") {
        if (QByteArray(argv[5]) != fixtureSafetySession) return 2;
        const auto action = QByteArray(argv[6]);
        const auto devicePath = qEnvironmentVariable("AURORA_FIXTURE_DEVICE_SETTINGS");
        if (!devicePath.isEmpty()) {
            QFile requests(devicePath);
            if (!requests.open(QIODevice::WriteOnly | QIODevice::Append)) return 2;
            const auto record = action + '\n';
            if (requests.write(record) != record.size() || !requests.flush()) return 2;
            if (action == "status") std::puts("ok 0 1 0 1 1 1");
            else if (action == "lock-on") std::puts("ok 0 1 1 1 1 1");
            else if (action == "gain-status") std::puts("gain 65");
            else if (action == "gain-51") std::puts("gain 51");
            else return 2;
            return 0;
        }
        const auto requestsPath = qEnvironmentVariable("AURORA_TEST_SAFETY_REQUESTS");
        if (!requestsPath.isEmpty() && (action == "status" || action == "mute-off")) {
            QFile requests(requestsPath);
            if (!requests.open(QIODevice::ReadWrite | QIODevice::Append) || !requests.seek(0)) return 2;
            const bool changed = requests.readAll().contains("mute-off\n");
            const auto record = action + '\n';
            if (requests.write(record) != record.size() || !requests.flush()) return 2;
            if (action == "status" && !changed) QThread::msleep(550);
            std::puts(action == "mute-off" ? "pending" : changed ? "ok 0 1 0 1 1 1" : "unavailable");
        } else if (action == "status") {
            const auto path = qEnvironmentVariable("AURORA_FIXTURE_SAFETY_READS");
            bool first = false;
            if (!path.isEmpty()) {
                QFile reads(path);
                if (!reads.open(QIODevice::WriteOnly | QIODevice::Append)) return 2;
                first = reads.size() == 0;
                if (reads.write("1", 1) != 1) return 2;
            }
            std::puts(first ? "unavailable" : "ok 0 1 0 1 1 1");
        } else if (action == "gain-status") std::puts("gain 65");
        else if (action == "gain-37") std::puts("gain 37");
        else if (action == "gain-51") std::puts("gain 51");
        else return 2;
        return 0;
    }
    const bool fullscreenOnly = argc == 2 && QByteArray(argv[1]) == "--fullscreen";
    const bool unconfirmedSafetyOnly = argc == 2 && QByteArray(argv[1]) == "--unconfirmed-safety";
    const bool rememberedSettingsOnly = argc == 2 && QByteArray(argv[1]) == "--remembered-settings";
    const bool mainTitleBarOnly = argc == 2 && QByteArray(argv[1]) == "--main-titlebar";
    qputenv("AURORA_QT_SESSION", "1");
    qputenv("AURORA_QT_SESSION_TOOLBAR", "1");
    qputenv("AURORA_STREAM_ROUTE_SWITCH", "1");
    qputenv("AURORA_STREAM_PREFERENCES", rememberedSettingsOnly
        ? R"({"lock-on-end":"on","capture-audio-gain":"51","privacy-mode":"display-off"})"
        : R"({"audio-config":"stereo","audio-on-host":"off"})");
    QGuiApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QQuickStyle::setStyle(QStringLiteral("Fusion"));
    if (!check(QGuiApplication::platformName() == QStringLiteral("cocoa"), "Cocoa is required")) return 1;
    SDL_SetMainReady();
    if (!check(SDL_Init(SDL_INIT_VIDEO) == 0, SDL_GetError())) return 1;
    QTimer::singleShot(0, &app, [&] {
        const bool passed = fullscreenOnly ? testFullscreenTransitions() :
            unconfirmedSafetyOnly ? testUnconfirmedSafety() :
            rememberedSettingsOnly ? testRememberedDeviceSettings() :
            mainTitleBarOnly ? testMainWindowTitleBar() : testQtToolbar() && testNativeFallback();
        if (passed) {
            std::puts(fullscreenOnly ? "PASS native fullscreen round trips reuse the SDL and Metal views"
                                     : "PASS windowed Qt titlebar, Cocoa delivery, local focus, and native fallback");
        }
        app.exit(passed ? 0 : 1);
    });
    const int result = app.exec();
    SDL_Quit();
    return result;
}
