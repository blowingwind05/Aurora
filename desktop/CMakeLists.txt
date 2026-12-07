# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.16)
project(Aurora VERSION 0.8.0 LANGUAGES CXX)

option(AURORA_BUILD_DESKTOP_TESTS "Build the desktop regression suites together" OFF)
if(AURORA_BUILD_DESKTOP_TESTS)
    include(CTest)
endif()
add_subdirectory(app)

option(AURORA_BUILD_VIRTUAL_DISPLAY_SETUP "Build the Windows virtual display driver installer" OFF)
if(WIN32 AND AURORA_BUILD_VIRTUAL_DISPLAY_SETUP)
    add_executable(AuroraVirtualDisplaySetup WIN32 packaging/Install-VirtualDisplay.cpp)
    target_link_libraries(AuroraVirtualDisplaySetup PRIVATE setupapi newdev ole32 shell32 advapi32 crypt32)
    target_compile_options(AuroraVirtualDisplaySetup PRIVATE /utf-8)
    target_link_options(AuroraVirtualDisplaySetup PRIVATE "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
    set_target_properties(AuroraVirtualDisplaySetup PROPERTIES
        CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin")
endif()

if(WIN32 AND (AURORA_BUILD_VIRTUAL_DISPLAY_SETUP OR AURORA_BUILD_DESKTOP_TESTS))
    include(CTest)
    if(BUILD_TESTING)
        add_executable(VirtualDisplayLogicTests packaging/tests/VirtualDisplayLogicTests.cpp)
        target_compile_features(VirtualDisplayLogicTests PRIVATE cxx_std_20)
        add_test(NAME VirtualDisplayLogicTests COMMAND VirtualDisplayLogicTests)
    endif()
endif()
