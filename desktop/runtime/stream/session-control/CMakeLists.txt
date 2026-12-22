# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.16)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(AuroraSessionControl LANGUAGES CXX)
    include(CTest)
endif()

if(NOT DEFINED QT_VERSION_MAJOR)
    find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core)
endif()
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core)

add_library(aurora_session_control STATIC
    SessionControlCore.cpp SessionControlCore.h
    SessionControlTransport.h SessionControlTypes.h SessionControlText.h SessionControlCodec.h
    BitrateSessionController.cpp BitrateSessionController.h
    DisplaySessionController.cpp DisplaySessionController.h
    PrivacySessionController.cpp PrivacySessionController.h
    SafetySessionController.cpp SafetySessionController.h)
set_target_properties(aurora_session_control PROPERTIES AUTOMOC ON CXX_EXTENSIONS OFF)
target_compile_features(aurora_session_control PUBLIC cxx_std_17)
target_include_directories(aurora_session_control PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
include("${CMAKE_CURRENT_SOURCE_DIR}/../../../../shared/AuroraShared.cmake")
target_link_libraries(aurora_session_control PUBLIC Aurora::Shared Qt${QT_VERSION_MAJOR}::Core)
if(MSVC)
    target_compile_options(aurora_session_control PRIVATE /utf-8)
endif()

if(BUILD_TESTING AND (AURORA_BUILD_DESKTOP_TESTS OR CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR))
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Test)
    add_executable(aurora_session_control_tests tests/SessionControlTests.cpp)
    set_target_properties(aurora_session_control_tests PROPERTIES AUTOMOC ON)
    target_link_libraries(aurora_session_control_tests PRIVATE aurora_session_control Qt${QT_VERSION_MAJOR}::Test)
    if(MSVC)
        target_compile_options(aurora_session_control_tests PRIVATE /utf-8)
    endif()
    add_test(NAME AuroraSessionControl COMMAND aurora_session_control_tests)
    # Includes real barrier deadlines and multiple presentation generations.
    set_tests_properties(AuroraSessionControl PROPERTIES TIMEOUT 90)
endif()
