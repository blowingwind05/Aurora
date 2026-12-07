# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.16)
project(AuroraNativeStreamTests LANGUAGES CXX)

if(NOT TARGET aurora_native_stream)
    add_subdirectory(.. stream)
endif()
enable_testing()

set(stream_entry "${CMAKE_CURRENT_LIST_DIR}/../../../../../runtime/stream")
add_executable(AuroraFakeMoonlight FakeMoonlight.cpp "${stream_entry}/AuroraStreamInvocation.cpp")
target_compile_features(AuroraFakeMoonlight PRIVATE cxx_std_17)
target_include_directories(AuroraFakeMoonlight PRIVATE "${stream_entry}")
target_link_libraries(AuroraFakeMoonlight PRIVATE aurora_native_stream)

add_executable(AuroraNativeStreamTests StreamTests.cpp)
target_link_libraries(AuroraNativeStreamTests PRIVATE aurora_native_stream)
add_test(NAME AuroraNativeStreamTests COMMAND AuroraNativeStreamTests $<TARGET_FILE:AuroraFakeMoonlight>)
set_tests_properties(AuroraNativeStreamTests PROPERTIES TIMEOUT 30)
