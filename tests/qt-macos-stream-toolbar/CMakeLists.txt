# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.20)
project(AuroraMacStreamToolbar LANGUAGES CXX)

if(NOT APPLE)
    message(FATAL_ERROR "This fixture requires macOS Cocoa and a logged-in desktop session")
endif()
enable_language(OBJCXX)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Quick)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Quick QuickControls2 Svg)

set(CMAKE_AUTOMOC ON)
set(CMAKE_OBJCXX_STANDARD 17)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(desktop "${CMAKE_CURRENT_LIST_DIR}/../../desktop")
set(MOONLIGHT_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../../engine/moonlight-aurora" CACHE PATH "Prepared AuroraStream engine source")
set(moonlight "${MOONLIGHT_SOURCE}")
set(frameworks "${moonlight}/libs/mac/Frameworks")
find_library(sdl SDL2 PATHS "${frameworks}" NO_DEFAULT_PATH REQUIRED)
find_library(appkit AppKit REQUIRED)
find_library(quartz QuartzCore REQUIRED)
find_library(foundation CoreFoundation REQUIRED)
find_library(metal Metal REQUIRED)

# Mirror the source layout assembled by Build-Mac-Streamer.
set(engine "${CMAKE_CURRENT_BINARY_DIR}/engine")
foreach(name aurora-session-toolbar.mm aurora-session-toolbar.h aurora-session-toolbar-layout.h
             aurora-session-privacy.h aurora-connection-details.h aurora-display-barrier.h
             aurora-mac-session-transport.h)
    configure_file("${desktop}/runtime/stream/session/${name}" "${engine}/streaming/${name}" COPYONLY)
endforeach()
foreach(name aurora-mac-window.h aurora-mac-window.mm)
    configure_file("${desktop}/runtime/stream/cli/${name}" "${engine}/cli/${name}" COPYONLY)
endforeach()
foreach(name AuroraNativePalette.h AuroraConnectionView.h AuroraMacConnectionDrag.h AuroraMacTitleBarView.h AuroraMacControlsView.h AuroraMacPrivacyAppearanceView.h
             AuroraPrivacyArtwork.h AuroraPrivacyLibrary.h AuroraPrivacyEditor.h AuroraDisplayControls.h)
    configure_file("${desktop}/runtime/stream/qt-session/${name}" "${engine}/qt-session/${name}" COPYONLY)
endforeach()
configure_file("${desktop}/runtime/stream/backend/aurora-paired-control.h" "${engine}/backend/aurora-paired-control.h" COPYONLY)
configure_file("${desktop}/runtime/stream/qt-session/QtBitrate.h" "${engine}/backend/aurora-bitrate.h" COPYONLY)
configure_file("${desktop}/runtime/stream/AuroraStreamSessionProtocol.h" "${engine}/AuroraStreamSessionProtocol.h" COPYONLY)
configure_file("${desktop}/runtime/stream/AuroraStreamSessionSafety.h" "${engine}/AuroraStreamSessionSafety.h" COPYONLY)

configure_file("${desktop}/runtime/stream/AuroraStreamWindow.h" "${engine}/AuroraStreamWindow.h" COPYONLY)

set(session_control "${desktop}/runtime/stream/session-control")
file(GLOB control_sources CONFIGURE_DEPENDS RELATIVE "${session_control}"
    "${session_control}/*.h" "${session_control}/*.cpp")
set(control_mirror)
foreach(name IN LISTS control_sources)
    configure_file("${session_control}/${name}" "${engine}/session-control/${name}" COPYONLY)
    list(APPEND control_mirror "${engine}/session-control/${name}")
endforeach()

add_executable(AuroraMacStreamToolbar MACOSX_BUNDLE main.mm
    "${desktop}/app/src/platform/MacTitleBar.mm"
    "${engine}/cli/aurora-mac-window.mm"
    "${engine}/streaming/aurora-session-toolbar.mm"
    ${control_mirror}
    "${engine}/qt-session/AuroraConnectionView.h"
    "${engine}/qt-session/AuroraMacTitleBarView.h"
    "${engine}/qt-session/AuroraMacControlsView.h"
    "${engine}/qt-session/AuroraMacPrivacyAppearanceView.h"
    "${engine}/qt-session/AuroraPrivacyEditor.h")
target_include_directories(AuroraMacStreamToolbar PRIVATE "${engine}" "${frameworks}/SDL2.framework/Versions/A/Headers")
include("${CMAKE_CURRENT_SOURCE_DIR}/../../shared/AuroraShared.cmake")
target_link_libraries(AuroraMacStreamToolbar PRIVATE Aurora::Shared Qt${QT_VERSION_MAJOR}::Quick
    Qt${QT_VERSION_MAJOR}::QuickControls2 Qt${QT_VERSION_MAJOR}::Svg
    "${sdl}" "${appkit}" "${quartz}" "${foundation}" "${metal}")
set_target_properties(AuroraMacStreamToolbar PROPERTIES BUILD_RPATH "${frameworks}")

set(ui "$<TARGET_BUNDLE_CONTENT_DIR:AuroraMacStreamToolbar>/Resources/ui/desktop")
add_custom_target(StageStreamToolbarFixture ALL
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ui}/app" "${ui}/Assets"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${desktop}/app/qml" "${ui}/app/qml"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${desktop}/Assets/icons" "${ui}/Assets/icons"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${desktop}/Assets/Wallpapers" "${ui}/Assets/Wallpapers"
    COMMAND "${CMAKE_COMMAND}" -E copy "${desktop}/Assets/Aurora.png" "${ui}/Assets/Aurora.png"
    COMMAND "${CMAKE_COMMAND}" -E copy "${desktop}/Assets/panel-top-tight.svg" "${desktop}/Assets/tailscale-dot.svg" "${ui}/Assets"
    VERBATIM)
add_dependencies(StageStreamToolbarFixture AuroraMacStreamToolbar)

enable_testing()
add_test(NAME MacStreamToolbarCocoa COMMAND $<TARGET_FILE:AuroraMacStreamToolbar>)
add_test(NAME MacStreamFullscreenCocoa COMMAND $<TARGET_FILE:AuroraMacStreamToolbar> --fullscreen)
add_test(NAME MacStreamUnconfirmedSafetyCocoa COMMAND $<TARGET_FILE:AuroraMacStreamToolbar> --unconfirmed-safety)
add_test(NAME MacStreamRememberedSettingsCocoa COMMAND $<TARGET_FILE:AuroraMacStreamToolbar> --remembered-settings)
add_test(NAME MacMainTitleBarCocoa COMMAND $<TARGET_FILE:AuroraMacStreamToolbar> --main-titlebar)
add_test(NAME MacConnectionTitleDragCocoa COMMAND $<TARGET_FILE:AuroraMacStreamToolbar> --connection-drag)
set_tests_properties(MacStreamToolbarCocoa MacStreamFullscreenCocoa MacStreamUnconfirmedSafetyCocoa
    MacStreamRememberedSettingsCocoa MacMainTitleBarCocoa MacConnectionTitleDragCocoa
    PROPERTIES TIMEOUT 20 RUN_SERIAL TRUE)
