# SPDX-License-Identifier: GPL-3.0-only
# The app and private engine archive reuse the same Qt and upstream dependency settings.
CONFIG(debug, debug|release) {
    aurora_engine_dir = $$OUT_PWD/engine/debug
} else {
    aurora_engine_dir = $$OUT_PWD/engine/release
}

INCLUDEPATH += $$PWD/../shared/moonlight-common-c/src
aurora_stream_engine {
    macx: HEADERS += $$PWD/qt-session/AuroraPrivacyEditor.h
    INCLUDEPATH += $$PWD/shared/protocol $$PWD/shared/session $$PWD/../desktop/app/src/platform
    SOURCES += $$PWD/../desktop/app/src/platform/DirectNetwork.cpp
    # Keep the source list explicit so an incremental build notices new units.
    SOURCES += $$PWD/shared/protocol/aurora_bitrate.c \
               $$PWD/shared/protocol/aurora_display_wire.c \
               $$PWD/shared/protocol/aurora_identity.c \
               $$PWD/shared/protocol/aurora_presence.c \
               $$PWD/shared/protocol/aurora_session.c \
               $$PWD/shared/protocol/aurora_session_wire.c \
               $$PWD/shared/protocol/aurora_video.c \
               $$PWD/shared/session/aurora_adaptive.cpp \
               $$PWD/shared/session/aurora_preferences.cpp \
               $$PWD/shared/session/aurora_clipboard.cpp \
               $$PWD/shared/session/aurora_route.c
    TEMPLATE = lib
    TARGET = AuroraMoonlightEngine
    CONFIG += staticlib
    CONFIG -= app_bundle lib_bundle qtquickcompiler
    DESTDIR = $$aurora_engine_dir
    OBJECTS_DIR = $$aurora_engine_dir/obj
    MOC_DIR = $$aurora_engine_dir/moc
    RESOURCES =
    TRANSLATIONS =
    RC_ICONS =
    QMAKE_BUNDLE_DATA =
} else {
    SOURCES = AuroraStreamMain.cpp AuroraStreamInvocation.cpp
    HEADERS = AuroraStreamEntry.h
    OBJECTIVE_SOURCES =

    win32: aurora_engine_archive = $$aurora_engine_dir/AuroraMoonlightEngine.lib
    else: aurora_engine_archive = $$aurora_engine_dir/libAuroraMoonlightEngine.a
    PRE_TARGETDEPS += $$quote($$aurora_engine_archive)
    LIBS = $$quote($$aurora_engine_archive) $$LIBS
    win32: LIBS += -liphlpapi -lws2_32
}
