# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.16)
project(AuroraNativeSessionFixtures LANGUAGES CXX)
if(NOT WIN32 AND NOT APPLE)
    message(FATAL_ERROR "The native session fixtures require Windows or macOS.")
endif()

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Quick Test)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Quick Test)
if(NOT TARGET aurora_native_session)
    include(../Stream.cmake)
    add_subdirectory(../../tailscale tailscale)
    add_subdirectory(../control stream-control)
    add_subdirectory(.. session)
endif()

set(stream_entry "${CMAKE_CURRENT_LIST_DIR}/../../../../runtime/stream")
add_executable(AuroraSessionFakeChild FakeChild.cpp "${stream_entry}/AuroraStreamInvocation.cpp")
target_compile_features(AuroraSessionFakeChild PRIVATE cxx_std_17)
target_compile_definitions(AuroraSessionFakeChild PRIVATE AURORA_STREAM_HOST_IDENTITY)
target_include_directories(AuroraSessionFakeChild PRIVATE "${stream_entry}")
target_link_libraries(AuroraSessionFakeChild PRIVATE Aurora::Shared Qt${QT_VERSION_MAJOR}::Core)
if(WIN32)
    target_link_libraries(AuroraSessionFakeChild PRIVATE user32 gdi32)
endif()

enable_testing()
add_executable(AuroraFakeMoonlight FakeMoonlight.cpp "${stream_entry}/AuroraStreamInvocation.cpp")
target_compile_features(AuroraFakeMoonlight PRIVATE cxx_std_17)
target_include_directories(AuroraFakeMoonlight PRIVATE "${stream_entry}")
target_link_libraries(AuroraFakeMoonlight PRIVATE aurora_native_stream)

add_executable(AuroraNativeStreamTests StreamTests.cpp)
target_link_libraries(AuroraNativeStreamTests PRIVATE aurora_native_stream)
add_dependencies(AuroraNativeStreamTests AuroraFakeMoonlight)
add_test(NAME AuroraNativeStreamTests COMMAND AuroraNativeStreamTests $<TARGET_FILE:AuroraFakeMoonlight>)
set_tests_properties(AuroraNativeStreamTests PROPERTIES TIMEOUT 30)

add_executable(AuroraStreamIdentityTests StreamIdentityTests.cpp)
target_link_libraries(AuroraStreamIdentityTests PRIVATE aurora_native_stream)
add_dependencies(AuroraStreamIdentityTests AuroraFakeMoonlight)
add_test(NAME AuroraStreamIdentityTests COMMAND AuroraStreamIdentityTests $<TARGET_FILE:AuroraFakeMoonlight>)

add_executable(ClipboardSyncTests ClipboardSyncTests.cpp)
set_target_properties(ClipboardSyncTests PROPERTIES AUTOMOC ON)
target_link_libraries(ClipboardSyncTests PRIVATE aurora_native_session Qt${QT_VERSION_MAJOR}::Test)
if(MSVC)
    target_compile_options(ClipboardSyncTests PRIVATE /utf-8)
endif()
add_test(NAME ClipboardSyncTests COMMAND ClipboardSyncTests)

if(WIN32)
    add_executable(AuroraSessionFixtures SessionFixtures.cpp)
    set_target_properties(AuroraSessionFixtures PROPERTIES AUTOMOC ON)
    target_link_libraries(AuroraSessionFixtures PRIVATE aurora_native_session
        Qt${QT_VERSION_MAJOR}::Quick Qt${QT_VERSION_MAJOR}::Test)
    target_compile_definitions(AuroraSessionFixtures PRIVATE
        SESSION_PREVIEW_QML="${CMAKE_CURRENT_SOURCE_DIR}/SessionPreview.qml"
        SESSION_FAKE_CHILD="$<TARGET_FILE:AuroraSessionFakeChild>")
    add_dependencies(AuroraSessionFixtures AuroraSessionFakeChild)

    add_test(NAME AuroraSessionFixtures COMMAND AuroraSessionFixtures)
    set_tests_properties(AuroraSessionFixtures PROPERTIES TIMEOUT 45 ENVIRONMENT
        "QT_QPA_PLATFORM=windows;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Fusion;QML_DISABLE_DISK_CACHE=1")
endif()

add_executable(AuroraSessionTailnetFixture ../../tailscale/tests/TailnetFixture.cpp)
target_compile_features(AuroraSessionTailnetFixture PRIVATE cxx_std_17)
target_link_libraries(AuroraSessionTailnetFixture PRIVATE Qt${QT_VERSION_MAJOR}::Core)

add_executable(AuroraSessionSupervisorTests SupervisorTests.cpp ../../preferences/DesktopPreferences.cpp)
target_include_directories(AuroraSessionSupervisorTests PRIVATE ../../preferences)
set_target_properties(AuroraSessionSupervisorTests PROPERTIES AUTOMOC ON)
target_link_libraries(AuroraSessionSupervisorTests PRIVATE aurora_native_session Qt${QT_VERSION_MAJOR}::Test)
target_compile_definitions(AuroraSessionSupervisorTests PRIVATE
    SESSION_FAKE_CHILD="$<TARGET_FILE:AuroraSessionFakeChild>"
    SESSION_TAILNET_FIXTURE="$<TARGET_FILE:AuroraSessionTailnetFixture>")
add_dependencies(AuroraSessionSupervisorTests AuroraSessionFakeChild AuroraSessionTailnetFixture)
add_test(NAME AuroraSessionSupervisor COMMAND AuroraSessionSupervisorTests)
set_tests_properties(AuroraSessionSupervisor PROPERTIES TIMEOUT 150)
if(WIN32)
    set_tests_properties(AuroraSessionSupervisor PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows;QT_FORCE_STDERR_LOGGING=1")
endif()

if(WIN32)
    if(NOT TARGET Aurora::HostCompanion)
        add_subdirectory(../../companion/host host-companion)
    endif()
    add_executable(CompanionEndToEndTest CompanionEndToEndTest.cpp)
    set_target_properties(CompanionEndToEndTest PROPERTIES AUTOMOC ON)
    target_compile_options(CompanionEndToEndTest PRIVATE /utf-8)
    add_dependencies(CompanionEndToEndTest AuroraSessionFakeChild)
    target_compile_definitions(CompanionEndToEndTest PRIVATE
        SESSION_FAKE_CHILD="$<TARGET_FILE:AuroraSessionFakeChild>"
        TLS_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/../../host/tests/tls")
    target_link_libraries(CompanionEndToEndTest PRIVATE aurora_native_session Aurora::HostCompanion Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME CompanionEndToEndTest COMMAND CompanionEndToEndTest)
endif()
