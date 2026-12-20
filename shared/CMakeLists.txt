# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.16)
project(AuroraShared LANGUAGES C CXX)

add_library(aurora_shared STATIC
    session/aurora_adaptive.cpp
    session/aurora_preferences.cpp
    session/aurora_clipboard.cpp
    session/aurora_unlock.cpp
    session/aurora_route.c
    protocol/aurora_bitrate.c
    protocol/aurora_display_wire.c
    protocol/aurora_identity.c
    protocol/aurora_presence.c
    protocol/aurora_session.c
    protocol/aurora_session_wire.c
    protocol/aurora_video.c)
add_library(Aurora::Shared ALIAS aurora_shared)
if(WIN32)
    target_link_libraries(aurora_shared PUBLIC ws2_32)
endif()
target_compile_features(aurora_shared PRIVATE c_std_11 cxx_std_17)
target_include_directories(aurora_shared PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/protocol" "${CMAKE_CURRENT_SOURCE_DIR}/session")
set_target_properties(aurora_shared PROPERTIES OUTPUT_NAME AuroraCore POSITION_INDEPENDENT_CODE ON)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include(CTest)
    if(BUILD_TESTING)
        add_subdirectory(session/tests)
    endif()
endif()
