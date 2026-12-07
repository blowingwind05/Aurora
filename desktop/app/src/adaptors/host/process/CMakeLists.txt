# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.16)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(AuroraSunshineHost LANGUAGES CXX)
    include(CTest)
endif()

if(NOT TARGET Aurora::HostConfig)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/.." "${CMAKE_CURRENT_BINARY_DIR}/catalog")
endif()

add_library(aurora_host_process STATIC BundledHost.cpp BundledHost.h HostProfile.cpp NativeHostProcess.cpp)
add_library(Aurora::HostProcess ALIAS aurora_host_process)
target_compile_features(aurora_host_process PUBLIC cxx_std_17)
set_target_properties(aurora_host_process PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(aurora_host_process PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(aurora_host_process PUBLIC Aurora::HostConfig)
if(MSVC)
    target_compile_options(aurora_host_process PRIVATE /utf-8)
endif()

if(BUILD_TESTING AND (AURORA_BUILD_DESKTOP_TESTS OR CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR))
    add_executable(aurora_host_process_test tests/BundledHostTest.cpp)
    target_link_libraries(aurora_host_process_test PRIVATE Aurora::HostProcess)
    add_test(NAME host_process_offline COMMAND aurora_host_process_test)
endif()
