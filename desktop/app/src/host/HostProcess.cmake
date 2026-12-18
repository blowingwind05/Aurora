# SPDX-License-Identifier: GPL-3.0-only
include_guard(GLOBAL)

add_library(aurora_host_config STATIC
    "${CMAKE_CURRENT_LIST_DIR}/HostSettings.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/HostSettings.h"
    "${CMAKE_CURRENT_LIST_DIR}/aurora_sunshine_options.qrc")
add_library(Aurora::HostConfig ALIAS aurora_host_config)
set_target_properties(aurora_host_config PROPERTIES AUTORCC ON CXX_EXTENSIONS OFF)
target_compile_features(aurora_host_config PUBLIC cxx_std_17)
target_include_directories(aurora_host_config PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
target_link_libraries(aurora_host_config PUBLIC Qt${QT_VERSION_MAJOR}::Core)
if(MSVC)
    target_compile_options(aurora_host_config PRIVATE /utf-8)
endif()

add_library(aurora_host_process STATIC
    "${CMAKE_CURRENT_LIST_DIR}/BundledHost.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/BundledHost.h"
    "${CMAKE_CURRENT_LIST_DIR}/HostProfile.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/NativeHostProcess.cpp")
add_library(Aurora::HostProcess ALIAS aurora_host_process)
target_compile_features(aurora_host_process PUBLIC cxx_std_17)
set_target_properties(aurora_host_process PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(aurora_host_process PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
target_link_libraries(aurora_host_process PUBLIC Aurora::HostConfig)
if(MSVC)
    target_compile_options(aurora_host_process PRIVATE /utf-8)
endif()
