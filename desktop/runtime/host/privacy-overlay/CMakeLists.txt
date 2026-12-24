cmake_minimum_required(VERSION 3.21)
project(AuroraPrivacyOverlay LANGUAGES CXX)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "AuroraPrivacyOverlay requires a native Windows x64 MSVC build.")
endif()

enable_language(RC)
add_executable(AuroraPrivacyOverlay WIN32
    PrivacyOverlay.cpp
    PrivacyOverlay.rc
)
set_property(TARGET AuroraPrivacyOverlay PROPERTY
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)
target_compile_features(AuroraPrivacyOverlay PRIVATE cxx_std_17)
target_compile_definitions(AuroraPrivacyOverlay PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00
)
target_include_directories(AuroraPrivacyOverlay PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(AuroraPrivacyOverlay PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:/W4;/permissive-;/guard:cf>"
)
# Resource 1 supplies the manifest. Suppress the linker's generated manifest.
set_source_files_properties(PrivacyOverlay.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/PrivacyOverlay.manifest"
)
target_link_options(AuroraPrivacyOverlay PRIVATE /MANIFEST:NO /guard:cf /DEPENDENTLOADFLAG:0x800)
target_link_libraries(AuroraPrivacyOverlay PRIVATE advapi32 dwmapi gdi32 msimg32 shell32 user32)

include(CTest)
if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_executable(AuroraArtworkTests ArtworkTests.cpp)
    target_compile_features(AuroraArtworkTests PRIVATE cxx_std_17)
    target_compile_definitions(AuroraArtworkTests PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    target_link_libraries(AuroraArtworkTests PRIVATE
        windowscodecs ole32 advapi32 dwmapi gdi32 shell32 user32)
    add_test(NAME PrivacyArtworkRefresh COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../../tests/windows-privacy-image/replay.py"
        "$<TARGET_FILE:AuroraArtworkTests>" "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
    set_tests_properties(PrivacyArtworkRefresh PROPERTIES TIMEOUT 30)

    add_executable(AuroraPrivacyCoverageTests CoverageGraceTests.cpp)
    target_compile_features(AuroraPrivacyCoverageTests PRIVATE cxx_std_17)
    add_test(NAME PrivacyCoverageHeals COMMAND AuroraPrivacyCoverageTests heal)
    add_test(NAME PrivacyCoverageTimesOut COMMAND AuroraPrivacyCoverageTests timeout)
    add_test(NAME PrivacyCoverageAffinityLoss COMMAND AuroraPrivacyCoverageTests affinity)
endif()
