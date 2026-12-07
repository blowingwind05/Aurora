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

if(NOT TARGET Aurora::HostProcess)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../process" "${CMAKE_CURRENT_BINARY_DIR}/host")
endif()
if(NOT TARGET Aurora::HostAdmin)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../admin" "${CMAKE_CURRENT_BINARY_DIR}/admin")
endif()

if(NOT TARGET Aurora::HostCompanion)
    add_subdirectory("../companion" "${CMAKE_CURRENT_BINARY_DIR}/companion")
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
    add_executable(aurora_host_lifecycle_test tests/LifecycleTest.cpp tests/LoopbackFixture.h)
    target_link_libraries(aurora_host_lifecycle_test PRIVATE Aurora::HostLifecycle)
    add_test(NAME host_lifecycle_offline COMMAND aurora_host_lifecycle_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../admin/tests/tls")
    set_tests_properties(host_lifecycle_offline PROPERTIES TIMEOUT 25)
endif()
