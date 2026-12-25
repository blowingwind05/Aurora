// SPDX-License-Identifier: GPL-3.0-only
// Windows standalone test. Link against the stream engine with the test
// translation unit first. No input hook, real user keystrokes, or host.
#define SDL_MAIN_HANDLED
#include "streaming/session.h"
#include "streaming/auroraembedded.h"
#include "cli/commandlineparser.h"
#include "AuroraStreamOptions.h"
#include <QGuiApplication>
#include <QSettings>
#include <cstdio>
#include <vector>

struct Surface {
    static Surface& current() { static Surface surface; return surface; }
    bool enabled() const { return true; }
    bool keyboardFocused() const { return focused; }
    bool ownerFullscreen() const { return fullscreen; }
    void minimize() {}
    bool focused = true, fullscreen = false;
};
struct Stroke { unsigned short key; char action, mods; };
static std::vector<Stroke> sent;
static int sendTestKey(short key, char action, char mods)
{
    sent.push_back({static_cast<unsigned short>(key), action, mods});
    return 0;
}
#include "settings/mappingmanager.h"
struct NoGamepadMappings { void applyMappings() {} };
static bool grabbed = false;
#define SDL_SetWindowKeyboardGrab(window, value) (grabbed = ((value) == SDL_TRUE))
#define MappingManager NoGamepadMappings
#define AuroraEmbeddedSession Surface
#define LiSendKeyboardEvent sendTestKey
#include "streaming/input/input.cpp"
#include "streaming/input/keyboard.cpp"
#undef SDL_SetWindowKeyboardGrab
#undef LiSendKeyboardEvent
#undef AuroraEmbeddedSession
#undef MappingManager

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "failed line %d\n", __LINE__); return 1; } } while (0)
int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "windows");
    QGuiApplication app(argc, argv);
    app.setOrganizationName("AuroraShortcutFixture");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QDir::currentPath());
    SDL_SetMainReady();
    SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
    CHECK(SDL_Init(SDL_INIT_VIDEO) == 0);
    SDL_Window* video = SDL_CreateWindow("Test", 0, 0, 800, 600, SDL_WINDOW_HIDDEN);
    CHECK(video);
    auto* prefs = StreamingPreferences::get();
    bool untagged = false;
    for (auto option : {"", "never", "fullscreen", "always"}) {
        QJsonObject options;
        if (*option) options.insert("capture-system-keys", QString::fromLatin1(option));
        QStringList args{"AuroraStream", "stream", "127.0.0.1:48989", "Desktop"};
        args.append(Aurora::Stream::engineArguments(options, true, true));
        StreamCommandLineParser parser;
        parser.parse(args, prefs);
        const auto mode = prefs->captureSysKeysMode;
        auto expected = *option ? option : "always";
        CHECK(args.count("--capture-system-keys") == 1);
        CHECK(args.at(args.indexOf("--capture-system-keys")+1) == expected);
        CHECK(mode == (options.value("capture-system-keys") == "never" ? StreamingPreferences::CSK_OFF :
            options.value("capture-system-keys") == "fullscreen" ? StreamingPreferences::CSK_FULLSCREEN :
            StreamingPreferences::CSK_ALWAYS));
        SdlInputHandler handler(*prefs,800,600);
        handler.setWindow(video);
        auto& surface = Surface::current();
        surface.focused = true;
        surface.fullscreen = false;
        auto key = [&](SDL_Scancode code, bool press, Uint16 modifiers) {
            SDL_KeyboardEvent e{};
            e.windowID = untagged ? 0 : SDL_GetWindowID(video);
            e.keysym.scancode = code;
            e.keysym.mod = modifiers;
            e.type = press ? SDL_KEYDOWN : SDL_KEYUP;
            e.state = press ? SDL_PRESSED : SDL_RELEASED;
            handler.handleKeyEvent(&e);
        };
        auto chord = [&](SDL_Scancode mod, SDL_Scancode main, Uint16 flags) {
            sent.clear();
            key(mod,true,flags); key(main,true,flags);
            key(main,false,flags); key(mod,false,0);
        };
        const bool always = mode == StreamingPreferences::CSK_ALWAYS;
        CHECK(handler.isSystemKeyCaptureActive() == always);
        chord(SDL_SCANCODE_LCTRL,SDL_SCANCODE_C,KMOD_LCTRL);
        CHECK(sent.size()==4 && sent[1].key==0x8043 && (sent[1].mods & MODIFIER_CTRL));
        chord(SDL_SCANCODE_RALT,SDL_SCANCODE_X,KMOD_RALT);
        CHECK(sent.size()==4 && (sent[1].mods & MODIFIER_ALT));
        chord(SDL_SCANCODE_LALT,SDL_SCANCODE_TAB,KMOD_LALT);
        CHECK(sent.size()==(always?4:2) && (!always || sent[1].key==0x8009));
        chord(SDL_SCANCODE_LGUI,SDL_SCANCODE_E,KMOD_LGUI);
        CHECK(sent.size()==(always?4:0) && (!always || (sent[1].mods & MODIFIER_META)));
        untagged=true;
        chord(SDL_SCANCODE_LGUI,SDL_SCANCODE_E,KMOD_LGUI);
        CHECK(sent.size()==(always?4:0) && (!always || (sent[1].mods & MODIFIER_META)));
        surface.focused=false;
        chord(SDL_SCANCODE_LCTRL,SDL_SCANCODE_C,KMOD_LCTRL);
        CHECK(sent.empty());
        surface.focused=true;
        untagged=false;
        surface.fullscreen=true;
        chord(SDL_SCANCODE_RGUI,SDL_SCANCODE_TAB,KMOD_RGUI);
        CHECK(sent.size()==(mode==StreamingPreferences::CSK_OFF?0:4));
        sent.clear();
        key(SDL_SCANCODE_LCTRL,true,KMOD_LCTRL);
        key(SDL_SCANCODE_C,true,KMOD_LCTRL);
        surface.focused=false;
        handler.notifyFocusLost();
        CHECK(sent.size()==4 && sent[2].key==0x8043 && sent[2].action==KEY_ACTION_UP &&
              sent[3].key==0x80a2 && sent[3].action==KEY_ACTION_UP);
        CHECK(!handler.isSystemKeyCaptureActive());
        key(SDL_SCANCODE_V,true,0);
        surface.focused=true;
        key(SDL_SCANCODE_V,false,0);
        key(SDL_SCANCODE_C,false,0);
        CHECK(sent.size()==4);

        surface.fullscreen = false;
        handler.setCaptureActive(true);
        auto grabMatches = [&](bool expected) {
            return grabbed == expected &&
                SDL_GetHintBoolean("SDL_ALLOW_ALT_TAB_WHILE_GRABBED", SDL_FALSE) == (expected ? SDL_FALSE : SDL_TRUE) &&
                SDL_GetHintBoolean(SDL_HINT_WINDOWS_NO_CLOSE_ON_ALT_F4, SDL_FALSE) == (expected ? SDL_TRUE : SDL_FALSE);
        };
        CHECK(grabMatches(always));
        handler.setCaptureSystemKeysMode(StreamingPreferences::CSK_ALWAYS);
        CHECK(grabMatches(true));
        chord(SDL_SCANCODE_LGUI,SDL_SCANCODE_L,KMOD_LGUI);
        CHECK(sent.size()==2 && sent.front().key==0x805b && sent.back().key==0x805b);
        sent.clear();
        key(SDL_SCANCODE_LALT,true,KMOD_LALT);
        key(SDL_SCANCODE_TAB,true,KMOD_LALT);
        handler.setCaptureSystemKeysMode(StreamingPreferences::CSK_ALWAYS);
        CHECK(sent.size()==2);
        handler.setCaptureSystemKeysMode(StreamingPreferences::CSK_FULLSCREEN);
        CHECK(grabMatches(false));
        CHECK(sent.size()==4 && sent[2].key==0x8009 && sent[2].action==KEY_ACTION_UP &&
              sent[3].key==0x80a4 && sent[3].action==KEY_ACTION_UP);
        key(SDL_SCANCODE_TAB,false,KMOD_LALT);
        key(SDL_SCANCODE_LALT,false,0);
        CHECK(sent.size()==4);
        surface.fullscreen = true;
        handler.updateKeyboardGrabState();
        CHECK(grabMatches(true));
        sent.clear();
        key(SDL_SCANCODE_LGUI,true,KMOD_LGUI);
        handler.setCaptureSystemKeysMode(StreamingPreferences::CSK_OFF);
        CHECK(grabMatches(false));
        key(SDL_SCANCODE_LGUI,false,0);
        CHECK(sent.size()==2 && sent.back().key==0x805b && sent.back().action==KEY_ACTION_UP);
        chord(SDL_SCANCODE_LALT,SDL_SCANCODE_TAB,KMOD_LALT);
        CHECK(sent.size()==2);
        surface.focused = false;
        handler.setCaptureSystemKeysMode(StreamingPreferences::CSK_ALWAYS);
        CHECK(grabMatches(false));
        surface.focused = true;
        handler.updateKeyboardGrabState();
        CHECK(grabMatches(true));
        chord(SDL_SCANCODE_LALT,SDL_SCANCODE_TAB,KMOD_LALT);
        CHECK(sent.size()==4 && sent[1].key==0x8009);
        handler.setCaptureActive(false);
        CHECK(grabMatches(false));
        std::printf("PASS %s -> --capture-system-keys %s, Ctrl/Alt/Meta, Tab, untagged, focus cleanup, live modes\n",
                    *option ? option : "default",expected);
    }
    SDL_DestroyWindow(video);
    SDL_Quit();
}
