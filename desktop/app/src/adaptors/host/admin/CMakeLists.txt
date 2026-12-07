# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.16)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(AuroraSunshineAdmin LANGUAGES CXX)
    include(CTest)
endif()

if(NOT TARGET Qt${QT_VERSION_MAJOR}::Network)
    find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Network)
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Network)
endif()

add_library(aurora_host_admin STATIC HostAdminClient.cpp HostAdminClient.h)
add_library(Aurora::HostAdmin ALIAS aurora_host_admin)
target_compile_features(aurora_host_admin PUBLIC cxx_std_17)
set_target_properties(aurora_host_admin PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(aurora_host_admin PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(aurora_host_admin PUBLIC Qt${QT_VERSION_MAJOR}::Network)
if(MSVC)
    target_compile_options(aurora_host_admin PRIVATE /utf-8)
endif()

if(BUILD_TESTING AND (AURORA_BUILD_DESKTOP_TESTS OR CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR))
    add_executable(aurora_host_admin_test tests/HostAdminClientTest.cpp)
    target_link_libraries(aurora_host_admin_test PRIVATE Aurora::HostAdmin)
    add_test(NAME host_admin_https COMMAND aurora_host_admin_test "${CMAKE_CURRENT_SOURCE_DIR}/tests/tls")
    set_tests_properties(host_admin_https PROPERTIES TIMEOUT 25)
endif()
