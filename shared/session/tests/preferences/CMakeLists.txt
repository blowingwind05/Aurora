# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.16)
project(AuroraSharedPreferenceTests LANGUAGES C CXX)

include("${CMAKE_CURRENT_SOURCE_DIR}/../../../AuroraShared.cmake")
add_executable(AuroraSharedPreferenceTests preferences_test.c)
target_compile_features(AuroraSharedPreferenceTests PRIVATE c_std_11)
target_link_libraries(AuroraSharedPreferenceTests PRIVATE Aurora::Shared)

enable_testing()
add_test(NAME preferences-shared COMMAND AuroraSharedPreferenceTests)
