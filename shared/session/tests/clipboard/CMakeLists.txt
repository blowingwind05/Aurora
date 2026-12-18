# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.16)
project(AuroraClipboardTests LANGUAGES C CXX)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../../AuroraShared.cmake")
add_executable(AuroraClipboardTests clipboard_test.c)
target_compile_features(AuroraClipboardTests PRIVATE c_std_11)
target_link_libraries(AuroraClipboardTests PRIVATE Aurora::Shared)
enable_testing()
add_test(NAME clipboard-shared COMMAND AuroraClipboardTests)
