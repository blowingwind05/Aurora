# SPDX-License-Identifier: GPL-3.0-only
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Quick QuickControls2 Network Widgets)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Quick QuickControls2 Network Widgets)

add_executable(Aurora src/main.cpp src/ui/AuroraMore.cpp src/ui/AuroraMore.h)
target_sources(Aurora PRIVATE
    src/ui/aurora-brand.qrc
    src/ui/DesktopBridge.cpp src/ui/DesktopBridge.h
    src/ui/StreamSessionWindow.cpp src/ui/StreamSessionWindow.h
    ../runtime/stream/qt-session/AuroraPrivacyEditor.h
    src/desktop/DesktopLog.cpp src/desktop/DesktopLog.h
    src/desktop/HostNetworkInfo.cpp src/desktop/HostNetworkInfo.h
    src/desktop/NativeDesktop.cpp src/desktop/NativeDesktop.h
    src/desktop/NativeDesktopCompanion.cpp src/desktop/NativeDesktopSessions.cpp src/desktop/NativeDesktopPath.cpp src/desktop/NativeDesktopRouteQuality.cpp src/desktop/NativeDesktopPairing.cpp src/desktop/NativeDesktopPairingHost.cpp
    src/desktop/NativeDesktopWallpapers.cpp src/desktop/NativeDesktopPower.cpp
    src/desktop/NativeDevicePresence.cpp src/desktop/NativeDevicePresence.h
    src/platform/DesktopTray.cpp src/platform/DesktopTray.h src/platform/TrayMenuPlacement.h
    src/platform/NativeInstance.cpp src/platform/NativeInstance.h
    src/preferences/DesktopPreferences.cpp src/preferences/DesktopPreferences.h
    src/preferences/ProviderSelection.cpp src/preferences/ProviderSelection.h)
target_include_directories(Aurora PRIVATE src)
target_compile_definitions(Aurora PRIVATE AURORA_DESKTOP_VERSION="${PROJECT_VERSION}")
set_target_properties(Aurora PROPERTIES AUTOMOC ON AUTORCC ON CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin")
if(WIN32)
    if(NOT MSVC)
        message(FATAL_ERROR "Use the MSVC toolchain for Aurora on Windows.")
    endif()
    enable_language(RC)
    # Embed the unprivileged restart stub so setup can replace every installed binary.
    add_executable(AuroraUpdateRunner WIN32 src/platform/WindowsUpdateRunner.cpp)
    set_target_properties(AuroraUpdateRunner PROPERTIES CXX_STANDARD 17
        MSVC_RUNTIME_LIBRARY MultiThreaded RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_CURRENT_BINARY_DIR}/handoff>")
    target_link_libraries(AuroraUpdateRunner PRIVATE bcrypt shell32)
    add_dependencies(Aurora AuroraUpdateRunner)
    target_sources(Aurora PRIVATE src/platform/WindowsUpdates.cpp)
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/aurora-icon.rc" PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/handoff/AuroraUpdateRunner.exe")
    configure_file(src/ui/aurora-icon.rc.in aurora-icon.rc @ONLY)
    target_sources(Aurora PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/aurora-icon.rc")
    target_sources(Aurora PRIVATE src/platform/WindowsWindowFrame.cpp src/platform/WindowsWindowFrame.h
        src/desktop/NativeDesktopHostProvisioning.cpp)
    target_link_libraries(Aurora PRIVATE dwmapi iphlpapi ole32 uuid)
    set_target_properties(Aurora PROPERTIES WIN32_EXECUTABLE ON)
    # Let CMake supply the manifest to both incremental mt.exe and release link.exe.
    target_sources(Aurora PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../Aurora.manifest")
    target_link_options(Aurora PRIVATE "/ENTRY:mainCRTStartup")
endif()
if(APPLE)
    enable_language(OBJCXX)
    find_library(APPKIT_FRAMEWORK AppKit)
    find_library(APPLICATIONSERVICES_FRAMEWORK ApplicationServices)
    find_library(COREGRAPHICS_FRAMEWORK CoreGraphics)
    target_sources(Aurora PRIVATE src/platform/MacTitleBar.mm src/platform/MacDesktopTray.mm src/platform/MacUpdater.mm)
    set_source_files_properties(src/platform/MacUpdater.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(Aurora PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    target_link_libraries(Aurora PRIVATE "${APPKIT_FRAMEWORK}" "${APPLICATIONSERVICES_FRAMEWORK}" "${COREGRAPHICS_FRAMEWORK}")
endif()
if(MSVC)
    target_compile_options(Aurora PRIVATE /utf-8)
endif()
add_subdirectory(src/platform)
add_subdirectory(src/discovery)
add_subdirectory(src/discovery/serverinfo)
add_subdirectory(src/pairing)
add_subdirectory(src/presence)
include(src/session/Stream.cmake)
add_subdirectory(src/host)
add_subdirectory(src/tailscale)
add_subdirectory(src/session/control)
if(WIN32)
    add_subdirectory(src/tailscale/system)
endif()
add_subdirectory(src/pairing/client)
add_subdirectory(src/companion)
add_subdirectory(src/security)
add_subdirectory(src/session)
add_subdirectory(src/pairing/host)
add_subdirectory(src/ui/avatar)
add_subdirectory(src/wallpaper/host)
add_subdirectory(src/wallpaper/client)
if(WIN32)
    add_subdirectory(src/pairing/systemhost)
    target_link_libraries(Aurora PRIVATE AuroraSystemTailscale Aurora::SystemPairingCoordinator)
endif()
target_link_libraries(Aurora PRIVATE Aurora::Shared Qt${QT_VERSION_MAJOR}::Quick Qt${QT_VERSION_MAJOR}::QuickControls2
    Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Widgets
    aurora_direct_network aurora_companion_client aurora_security
    aurora_native_platform aurora_native_discovery aurora_native_serverinfo aurora_native_pairing_client aurora_native_presence aurora_native_session
    Aurora::HostLifecycle Aurora::EmbeddedPairingHost Aurora::HostWallpaper
    aurora_native_stream AuroraNativeTailscale AuroraAvatarLoader aurora_native_wallpaper_client)

if(AURORA_BUILD_DESKTOP_TESTS AND BUILD_TESTING)
    if(WIN32 OR APPLE)
        add_executable(AuroraDirectNetworkTests src/platform/tests/DirectNetworkTests.cpp)
        target_link_libraries(AuroraDirectNetworkTests PRIVATE aurora_direct_network)
        add_test(NAME desktop-direct-network COMMAND AuroraDirectNetworkTests)
        add_executable(AuroraDirectHttpTests src/platform/tests/DirectHttpTests.cpp)
        target_link_libraries(AuroraDirectHttpTests PRIVATE Aurora::Shared Qt${QT_VERSION_MAJOR}::Network)
        add_test(NAME desktop-direct-http COMMAND AuroraDirectHttpTests "${CMAKE_CURRENT_SOURCE_DIR}/src/host/tests/tls")
    endif()
    add_executable(AuroraPrivacyLibraryTests ../../tests/privacy-library/main.cpp)
    target_link_libraries(AuroraPrivacyLibraryTests PRIVATE Aurora::Shared Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME AuroraPrivacyLibraryTests COMMAND AuroraPrivacyLibraryTests)
    add_executable(AuroraPrivacyEditorTests ../../tests/privacy-library/editor.cpp
        ../runtime/stream/qt-session/AuroraPrivacyEditor.h)
    set_target_properties(AuroraPrivacyEditorTests PROPERTIES AUTOMOC ON)
    target_link_libraries(AuroraPrivacyEditorTests PRIVATE Aurora::Shared Qt${QT_VERSION_MAJOR}::Quick Qt${QT_VERSION_MAJOR}::QuickControls2)
    add_test(NAME AuroraPrivacyEditorTests COMMAND AuroraPrivacyEditorTests)
    set_tests_properties(AuroraPrivacyEditorTests PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../.."
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Fusion"
        DEPENDS AuroraPrivacyLibraryTests)
    add_executable(AuroraDevicePresenceFixtures src/desktop/NativeDevicePresenceFixtures.cpp
        src/desktop/NativeDevicePresence.cpp src/desktop/NativeDevicePresence.h src/desktop/DesktopLog.cpp)
    set_target_properties(AuroraDevicePresenceFixtures PROPERTIES AUTOMOC ON)
    target_include_directories(AuroraDevicePresenceFixtures PRIVATE src)
    target_link_libraries(AuroraDevicePresenceFixtures PRIVATE aurora_direct_network aurora_native_presence aurora_native_serverinfo
        AuroraNativeTailscale Aurora::HostLifecycle)
    add_test(NAME discovery-desktop-cold-lan COMMAND AuroraDevicePresenceFixtures)
    add_test(NAME AuroraNativeUi COMMAND Aurora --check-native "${CMAKE_CURRENT_SOURCE_DIR}/qml/Main.qml")
    add_subdirectory(../../tests/qt-more "${CMAKE_CURRENT_BINARY_DIR}/qt-more")
    add_subdirectory(src/session/tests)
    add_subdirectory(src/preferences)
    add_subdirectory(src/platform/tests)
endif()
