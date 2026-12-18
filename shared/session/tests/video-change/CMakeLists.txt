# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.16)
project(AuroraVideoChangeTests LANGUAGES C CXX)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../../AuroraShared.cmake")
enable_testing()
add_executable(AuroraVideoChangeTests VideoChangeTests.c)
target_link_libraries(AuroraVideoChangeTests PRIVATE Aurora::Shared)
target_compile_features(AuroraVideoChangeTests PRIVATE c_std_11)
add_test(NAME AuroraVideoChangeTests COMMAND AuroraVideoChangeTests)
