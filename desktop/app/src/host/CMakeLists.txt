# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.16)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(AuroraSunshineLifecycle LANGUAGES CXX)
    include(CTest)
endif()

if(NOT DEFINED QT_VERSION_MAJOR)
    find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core Network)
endif()
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Network)

include(HostProcess.cmake)

add_library(aurora_host_admin STATIC HostAdminClient.cpp HostAdminClient.h)
add_library(Aurora::HostAdmin ALIAS aurora_host_admin)
target_compile_features(aurora_host_admin PUBLIC cxx_std_17)
set_target_properties(aurora_host_admin PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(aurora_host_admin PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
include("${CMAKE_CURRENT_SOURCE_DIR}/../../../../shared/AuroraShared.cmake")
target_link_libraries(aurora_host_admin PUBLIC Aurora::Shared Qt${QT_VERSION_MAJOR}::Network)
if(MSVC)
    target_compile_options(aurora_host_admin PRIVATE /utf-8)
endif()

if(NOT TARGET Aurora::HostCompanion)
    add_subdirectory("../companion/host" "${CMAKE_CURRENT_BINARY_DIR}/companion")
endif()

add_library(aurora_host_lifecycle STATIC LifecycleController.cpp LifecycleController.h
    PortPreflight.cpp PortPreflight.h SettingsSession.cpp SettingsSession.h SunshineSettings.h)
add_library(Aurora::HostLifecycle ALIAS aurora_host_lifecycle)
set_target_properties(aurora_host_lifecycle PROPERTIES AUTOMOC ON CXX_EXTENSIONS OFF)
target_compile_features(aurora_host_lifecycle PUBLIC cxx_std_17)
target_include_directories(aurora_host_lifecycle PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(aurora_host_lifecycle PUBLIC Aurora::HostCompanion Aurora::HostAdmin Qt${QT_VERSION_MAJOR}::Network)
if(WIN32)
    target_sources(aurora_host_lifecycle PRIVATE WindowsHostService.cpp InstalledHostService.h
        HostServiceProvisioner.cpp HostServiceProvisioner.h)
    target_link_libraries(aurora_host_lifecycle PRIVATE iphlpapi advapi32 shell32 ole32 uuid)
endif()
if(MSVC)
    target_compile_options(aurora_host_lifecycle PRIVATE /utf-8)
endif()

if(BUILD_TESTING AND (AURORA_BUILD_DESKTOP_TESTS OR CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR))
    add_executable(aurora_host_config_test tests/Equivalence.cpp)
    target_link_libraries(aurora_host_config_test PRIVATE Aurora::HostConfig)
    if(MSVC)
        target_compile_options(aurora_host_config_test PRIVATE /utf-8)
    endif()
    add_test(NAME host_config_equivalence COMMAND aurora_host_config_test
        "${CMAKE_CURRENT_SOURCE_DIR}/SunshineOptions.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/legacy-inputs.json")

    add_executable(aurora_host_process_test tests/BundledHostTest.cpp)
    target_link_libraries(aurora_host_process_test PRIVATE Aurora::HostProcess)
    add_test(NAME host_process_offline COMMAND aurora_host_process_test)

    add_executable(aurora_host_admin_test tests/HostAdminClientTest.cpp)
    target_link_libraries(aurora_host_admin_test PRIVATE Aurora::HostAdmin)
    add_test(NAME host_admin_https COMMAND aurora_host_admin_test "${CMAKE_CURRENT_SOURCE_DIR}/tests/tls")
    set_tests_properties(host_admin_https PROPERTIES TIMEOUT 25)

    add_executable(aurora_host_lifecycle_test tests/LifecycleTest.cpp tests/LoopbackFixture.h)
    target_link_libraries(aurora_host_lifecycle_test PRIVATE Aurora::HostLifecycle)
    add_test(NAME host_lifecycle_offline COMMAND aurora_host_lifecycle_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/tls")
    set_tests_properties(host_lifecycle_offline PROPERTIES TIMEOUT 25)
endif()
