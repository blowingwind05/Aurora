# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.16)
project(AuroraUnlockTests LANGUAGES C CXX)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../../AuroraShared.cmake")
add_executable(AuroraUnlockTests unlock_test.c)
target_compile_features(AuroraUnlockTests PRIVATE c_std_11)
target_link_libraries(AuroraUnlockTests PRIVATE Aurora::Shared)
enable_testing()
add_test(NAME unlock-shared COMMAND AuroraUnlockTests)
